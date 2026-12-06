#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <compressapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <winhttp.h>
#include <algorithm>
#include <cstdio>
#include <cwctype>
#include <functional>
#include <map>
#include <thread>
#include <vector>
#include "../stfs/stfs.h"
#include "core.h"
#include "resource.h"

#ifndef BL_VERSION
#define BL_VERSION "0.0.0"
#endif
#ifndef BL_EXPECTED_IMAGE
#error BL_EXPECTED_IMAGE (config/expected_image.txt) must be defined by build.bat
#endif
#define BL_W2(x) L##x
#define BL_W(x) BL_W2(x)

namespace core {

void (*Emit)(const std::string& json) = [](const std::string&) {};
std::atomic<bool> g_cancel;
bool g_portable;

namespace {

constexpr uint32_t SECTOR = 2048;
constexpr uint64_t kXgdBases[] = { 0, 0x18300000, 0xFD90000, 0x2080000 }; // xiso, XGD3, XGD2, XGD1
constexpr uint32_t kTitleId = 0x555308B6, kTitleUpdate = 0xB0000, kMarketplaceContent = 2;
const wchar_t kRegKey[] = L"Software\\BlacklistRecomp";
const wchar_t kShortcut[] = L"Splinter Cell Blacklist (Recomp).lnk";
const wchar_t kHdPackDir[] = L"content\\0000000000000000\\555308b6\\00000002\\"; // lower-case key
const char kForgeApi[] = "https://git.8gramlabs.com/api/v1/repos/8gramlabs/Project-Blacklist-360/releases/latest";
const char kAssetPrefix[] = "BlacklistRecomp-Setup";

void Log(const std::string& text, const char* tone = "info")
{
    Emit("{\"ev\":\"log\",\"text\":\"" + JsonEscape(text) + "\",\"tone\":\"" + tone + "\"}");
}
void Status(const std::string& text, const char* tone = "info")
{
    Emit("{\"ev\":\"status\",\"text\":\"" + JsonEscape(text) + "\",\"tone\":\"" + tone + "\"}");
}
int g_lastPermille = -1;
void Progress(double pct)
{
    const int pm = int(pct * 10);
    if (pm == g_lastPermille)
        return;
    g_lastPermille = pm;
    char b[64];
    snprintf(b, sizeof b, "{\"ev\":\"progress\",\"pct\":%.1f}", pct);
    Emit(b);
}
bool Done(const char* op, bool ok, const std::string& text)
{
    Emit(std::string("{\"ev\":\"done\",\"op\":\"") + op + "\",\"ok\":" + (ok ? "true" : "false") + ",\"text\":\"" + JsonEscape(text) +
         "\"}");
    return ok;
}

std::wstring Lower(std::wstring s)
{
    for (auto& c : s)
        c = wchar_t(towlower(c));
    return s;
}

bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

std::wstring KnownDir(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p)
        out = p;
    CoTaskMemFree(p);
    return out;
}

std::wstring ThisExe()
{
    wchar_t b[MAX_PATH];
    GetModuleFileNameW(nullptr, b, MAX_PATH);
    return b;
}

std::wstring TempDir()
{
    wchar_t t[MAX_PATH];
    GetTempPathW(MAX_PATH, t);
    return t;
}

std::string Sha256File(const std::wstring& path, const std::atomic<bool>* cancel = nullptr)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return {};
    BCRYPT_ALG_HANDLE alg;
    BCRYPT_HASH_HANDLE hash;
    BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0);
    std::vector<uint8_t> buf(1 << 20);
    DWORD got;
    while (ReadFile(f, buf.data(), DWORD(buf.size()), &got, nullptr) && got && !(cancel && *cancel))
        BCryptHashData(hash, buf.data(), got, 0);
    uint8_t digest[32];
    BCryptFinishHash(hash, digest, 32, 0);
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    std::string hex;
    char tmp[3];
    for (uint8_t b : digest)
    {
        snprintf(tmp, 3, "%02x", b);
        hex += tmp;
    }
    return hex;
}

bool WriteResource(int id, const std::wstring& path)
{
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!r)
        return false;
    HGLOBAL g = LoadResource(nullptr, r);
    const DWORD packed = SizeofResource(nullptr, r);
    // LZMS-packed at build time (pack.cpp) to keep the setup under the forge's and GitLab's 100 MB upload limit.
    DECOMPRESSOR_HANDLE d;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &d))
        return false;
    SIZE_T size = 0;
    Decompress(d, LockResource(g), packed, nullptr, 0, &size);
    std::vector<char> data(size);
    const bool unpacked = size && Decompress(d, LockResource(g), packed, data.data(), data.size(), &size);
    CloseDecompressor(d);
    if (!unpacked)
        return false;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD wrote;
    const bool ok = WriteFile(f, data.data(), DWORD(size), &wrote, nullptr) && wrote == DWORD(size);
    CloseHandle(f);
    if (!ok)
        DeleteFileW(path.c_str());
    return ok;
}

void MakeDirs(const std::wstring& d, std::vector<std::wstring>* made)
{
    if (d.size() <= 3 || Exists(d))
        return;
    const size_t slash = d.find_last_of(L'\\');
    if (slash != std::wstring::npos)
        MakeDirs(d.substr(0, slash), made);
    if (CreateDirectoryW(d.c_str(), nullptr) && made)
        made->push_back(d);
}

// Waits up to `ms` for `path` to be writable (a running exe is not). True when it is (or is absent).
bool WaitUnlocked(const std::wstring& path, DWORD ms)
{
    for (DWORD t = 0;; t += 250)
    {
        if (!Exists(path))
            return true;
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE)
        {
            CloseHandle(h);
            return true;
        }
        if (t >= ms)
            return false;
        Sleep(250);
    }
}

int RunHidden(std::wstring cmd)
{
    STARTUPINFOW si{ sizeof si };
    PROCESS_INFORMATION pi;
    DWORD code = 1;
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return int(code);
}

// ---- A disc: an XDVDFS image or an extracted folder ----

struct Entry
{
    std::wstring path; // '\' separated, as on the disc
    uint64_t size;
    uint32_t sector;
};

struct Disc
{
    std::wstring src;
    bool iso = false;
    HANDLE f = INVALID_HANDLE_VALUE;
    uint64_t base = 0;
    std::vector<Entry> files;
    std::map<std::wstring, size_t> byLower;

    ~Disc()
    {
        if (f != INVALID_HANDLE_VALUE)
            CloseHandle(f);
    }

    bool ReadAt(uint64_t off, void* buf, DWORD size) const
    {
        LARGE_INTEGER li;
        li.QuadPart = LONGLONG(off);
        DWORD got = 0;
        return SetFilePointerEx(f, li, nullptr, FILE_BEGIN) && ReadFile(f, buf, size, &got, nullptr) && got == size;
    }

    void Walk(uint32_t sector, uint32_t size, const std::wstring& prefix, int depth)
    {
        if (depth > 32 || size == 0 || size > 64 * 1024 * 1024)
            return;
        std::vector<uint8_t> data(size);
        if (!ReadAt(base + uint64_t(sector) * SECTOR, data.data(), size))
            return;
        std::vector<uint32_t> stack{ 0 };
        std::vector<bool> seen(size / 4 + 1);
        while (!stack.empty())
        {
            const uint32_t off = stack.back();
            stack.pop_back();
            if (off * 4 + 14 > size || seen[off])
                continue;
            seen[off] = true;
            const uint8_t* e = data.data() + off * 4;
            uint16_t left, right;
            uint32_t esec, esize;
            memcpy(&left, e, 2);
            memcpy(&right, e + 2, 2);
            memcpy(&esec, e + 4, 4);
            memcpy(&esize, e + 8, 4);
            const uint8_t attr = e[12], nlen = e[13];
            if (left == 0xFFFF && right == 0xFFFF && esec == 0xFFFFFFFF)
                continue;
            if (off * 4 + 14 + nlen > size)
                continue;
            std::wstring name;
            for (int i = 0; i < nlen; i++)
                name += wchar_t(e[14 + i]);
            if (name.empty() || name == L"." || name == L".." || name.find_first_of(L"\\/:") != std::wstring::npos)
                continue; // never a path that leaves the install folder
            const std::wstring path = prefix + name;
            if (attr & 0x10)
                Walk(esec, esize, path + L"\\", depth + 1);
            else
                files.push_back({ path, esize, esec });
            for (uint16_t next : { left, right })
                if (next != 0 && next != 0xFFFF)
                    stack.push_back(next);
        }
    }

    void WalkFolder(const std::wstring& dir, const std::wstring& prefix)
    {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE)
            return;
        do
        {
            const std::wstring n = fd.cFileName;
            if (n == L"." || n == L"..")
                continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                WalkFolder(dir + L"\\" + n, prefix + n + L"\\");
            else
                files.push_back({ prefix + n, (uint64_t(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow, 0 });
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    bool Open(const std::wstring& path, std::string& error)
    {
        src = path;
        const DWORD attr = GetFileAttributesW(path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES)
        {
            error = "not found: " + Utf8(path);
            return false;
        }
        if (attr & FILE_ATTRIBUTE_DIRECTORY)
            WalkFolder(path, L"");
        else
        {
            iso = true;
            f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (f == INVALID_HANDLE_VALUE)
            {
                error = "cannot open " + Utf8(path);
                return false;
            }
            bool found = false;
            for (uint64_t b : kXgdBases)
            {
                uint8_t vd[28];
                if (ReadAt(b + 32ull * SECTOR, vd, sizeof vd) && !memcmp(vd, "MICROSOFT*XBOX*MEDIA", 20))
                {
                    uint32_t rs, rz;
                    memcpy(&rs, vd + 20, 4);
                    memcpy(&rz, vd + 24, 4);
                    base = b;
                    Walk(rs, rz, L"", 0);
                    found = true;
                    break;
                }
            }
            if (!found)
            {
                error = Utf8(path) + " is not an Xbox 360 disc image";
                return false;
            }
        }
        for (size_t i = 0; i < files.size(); i++)
            byLower[Lower(files[i].path)] = i;
        return true;
    }

    const Entry* Find(const std::wstring& path) const
    {
        auto it = byLower.find(Lower(path));
        return it == byLower.end() ? nullptr : &files[it->second];
    }

    bool HasHdPack() const
    {
        for (auto& [k, i] : byLower)
            if (!k.compare(0, wcslen(kHdPackDir), kHdPackDir))
                return true;
        return false;
    }

    // Copies `e` to `dst`; `done` grows by the bytes copied (progress).
    bool Copy(const Entry& e, const std::wstring& dst, uint64_t& done, const std::function<void()>& tick) const
    {
        HANDLE o = CreateFileW(dst.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (o == INVALID_HANDLE_VALUE)
            return false;
        HANDLE in = f;
        if (!iso)
        {
            in = CreateFileW((src + L"\\" + e.path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (in == INVALID_HANDLE_VALUE)
            {
                CloseHandle(o);
                return false;
            }
        }
        static thread_local std::vector<uint8_t> buf(4 << 20);
        uint64_t left = e.size, off = base + uint64_t(e.sector) * SECTOR;
        bool ok = true;
        while (left && ok)
        {
            const DWORD n = DWORD(std::min<uint64_t>(left, buf.size()));
            DWORD got = 0, wrote = 0;
            if (iso)
                ok = ReadAt(off, buf.data(), n);
            else
                ok = ReadFile(in, buf.data(), n, &got, nullptr) && got == n;
            ok = ok && !g_cancel && WriteFile(o, buf.data(), n, &wrote, nullptr) && wrote == n;
            off += n;
            left -= n;
            done += n;
            tick();
        }
        if (!iso)
            CloseHandle(in);
        CloseHandle(o);
        if (!ok)
            DeleteFileW(dst.c_str());
        return ok;
    }

    bool ReadAll(const Entry& e, std::string& out) const
    {
        const std::wstring tmp = TempDir() + L"bl_read.tmp";
        uint64_t d = 0;
        if (!Copy(e, tmp, d, [] {}))
            return false;
        FILE* fp = _wfopen(tmp.c_str(), L"rb");
        out.assign(size_t(e.size), '\0');
        const bool ok = fp && fread(out.data(), 1, out.size(), fp) == out.size();
        if (fp)
            fclose(fp);
        DeleteFileW(tmp.c_str());
        return ok;
    }
};

// tools/layout_merge.py: disc 1's entries, then disc 2's entries disc 1 lacks; header recomputed.
bool MergeLayouts(const std::string& l1, const std::string& l2, std::string& out)
{
    auto split = [](const std::string& s, std::string& head, std::vector<std::string>& entries)
    {
        size_t p = 0;
        bool first = true;
        while (p <= s.size())
        {
            size_t e = s.find("\r\n", p);
            if (e == std::string::npos)
                e = s.size();
            std::string line = s.substr(p, e - p);
            p = e + 2;
            if (first)
            {
                head = line;
                first = false;
                continue;
            }
            std::string low = line;
            for (auto& c : low)
                c = char(tolower((unsigned char)c));
            if (!line.empty() && low != "_dvd.layout,0")
                entries.push_back(line);
        }
    };
    std::string h1, h2;
    std::vector<std::string> e1, e2;
    split(l1, h1, e1);
    split(l2, h2, e2);
    const std::string sku1 = h1.substr(0, h1.find('|')), sku2 = h2.substr(0, h2.find('|'));
    if (sku1.compare(0, 4, "sku:") || sku1 != sku2)
        return false;
    auto key = [](const std::string& e)
    {
        std::string k = e.substr(0, e.rfind(','));
        for (auto& c : k)
            c = char(tolower((unsigned char)c));
        return k;
    };
    std::map<std::string, bool> seen;
    for (auto& e : e1)
        seen[key(e)] = true;
    std::vector<std::string> all = e1;
    for (auto& e : e2)
        if (!seen.count(key(e)))
            all.push_back(e);
    unsigned long long total = 0;
    for (auto& e : all)
        total += strtoull(e.c_str() + e.rfind(',') + 1, nullptr, 10);
    out = sku1 + "|count:" + std::to_string(all.size()) + "," + std::to_string(total) + "\r\n";
    for (auto& e : all)
        out += e + "\r\n";
    out += "_dvd.layout,0\r\n";
    return true;
}

bool WriteText(const std::wstring& path, const std::string& s)
{
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f)
        return false;
    const bool ok = fwrite(s.data(), 1, s.size(), f) == s.size();
    return fclose(f) == 0 && ok;
}

// XCONTENT_DATA the runtime's content enumerator lists (tools/stfs/tu_extract.cpp).
bool WriteContentHeader(const StfsPackage& p, const std::wstring& out, const std::string& name)
{
    if (name.empty() || name.size() > 42)
        return false;
    uint8_t record[0x134] = {};
    const uint32_t t = p.ContentType();
    const uint8_t be[8] = { 0, 0, 0, 1, uint8_t(t >> 24), uint8_t(t >> 16), uint8_t(t >> 8), uint8_t(t) };
    memcpy(record, be, 8);
    memcpy(record + 8, p.DisplayName().data(), 0x100);
    memcpy(record + 0x108, name.data(), name.size());
    return WriteText(out + L".header", std::string((const char*)record, sizeof record));
}

// Every file of `p` under `out` (entry names are checked by StfsPackage::Open).
bool ExtractStfs(const StfsPackage& p, const std::wstring& out, std::vector<std::wstring>& wrote, std::string& error)
{
    std::vector<uint8_t> data;
    for (auto& e : p.Entries())
    {
        if (g_cancel)
        {
            error = "cancelled";
            return false;
        }
        const std::wstring target = out + L"\\" + Wide(e.path);
        if (e.isDir)
        {
            MakeDirs(target, nullptr);
            continue;
        }
        if (!p.Read(e, data, &error))
            return false;
        MakeDirs(target.substr(0, target.find_last_of(L'\\')), nullptr);
        wrote.push_back(target);
        if (!WriteText(target, std::string((const char*)data.data(), data.size())))
        {
            error = "cannot write " + Utf8(target);
            return false;
        }
    }
    return true;
}

void MakeShortcut(const std::wstring& lnk, const std::wstring& target, const std::wstring& workDir)
{
    IShellLinkW* link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))))
        return;
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(workDir.c_str());
    link->SetIconLocation(target.c_str(), 0);
    link->SetDescription(L"Splinter Cell: Blacklist (Blacklist Recomp)");
    IPersistFile* file;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file))))
    {
        file->Save(lnk.c_str(), TRUE);
        file->Release();
    }
    link->Release();
}

void SaveRecord(const std::wstring& dir)
{
    WriteText(dir + L"\\version.txt", VersionUtf8() + "\n");
    if (g_portable)
        return;
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return;
    auto set = [&](const wchar_t* n, const std::wstring& v)
    { RegSetValueExW(k, n, 0, REG_SZ, (const BYTE*)v.c_str(), DWORD((v.size() + 1) * sizeof(wchar_t))); };
    set(L"InstallLocation", dir);
    set(L"Version", Version());
    RegCloseKey(k);
}

// Copies this program to <dir>\launcher.exe (retries: the launcher that started an update may be closing).
bool CopySelf(const std::wstring& dir)
{
    const std::wstring self = ThisExe(), dst = dir + L"\\launcher.exe";
    if (!_wcsicmp(self.c_str(), dst.c_str()))
        return true;
    for (int i = 0; i < 60; i++)
    {
        if (CopyFileW(self.c_str(), dst.c_str(), FALSE))
            return true;
        Sleep(250);
    }
    return false;
}

// ---- HTTPS (forge) ----

bool HttpGet(const std::string& url, bool allowHttp, DWORD& code, std::string* body, const std::wstring* to, std::string& error,
             const std::function<void(uint64_t, uint64_t)>& progress = nullptr)
{
    code = 0;
    const std::wstring wurl = Wide(url);
    URL_COMPONENTS uc{ sizeof uc };
    wchar_t host[256], path[2048], extra[2048];
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc))
    {
        error = "bad URL";
        return false;
    }
    const bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
    if (!secure && !allowHttp)
    {
        error = "refusing a plain http URL";
        return false;
    }
    const std::wstring full = std::wstring(path, uc.dwUrlPathLength) + std::wstring(extra, uc.dwExtraInfoLength);
    HINTERNET s = WinHttpOpen((L"BlacklistRecomp-Launcher/" + std::wstring(Version())).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HINTERNET c = s ? WinHttpConnect(s, std::wstring(host, uc.dwHostNameLength).c_str(), uc.nPort, 0) : nullptr;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", full.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         secure ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    bool ok = false;
    FILE* f = nullptr;
    if (r)
    {
        WinHttpSetTimeouts(r, 10000, 10000, 15000, 60000);
        DWORD sz = sizeof code;
        if (WinHttpSendRequest(r, L"Accept: application/json\r\n", DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(r, nullptr) &&
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz,
                                WINHTTP_NO_HEADER_INDEX))
        {
            ok = code == 200;
            if (!ok)
                error = "the forge answered " + std::to_string(code);
            uint64_t want = 0, total = 0;
            wchar_t len[32];
            DWORD lz = sizeof len;
            if (ok && WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, len, &lz, WINHTTP_NO_HEADER_INDEX))
                want = _wcstoui64(len, nullptr, 10);
            if (ok && to && !(f = _wfopen(to->c_str(), L"wb")))
            {
                ok = false;
                error = "cannot write the download";
            }
            std::vector<char> chunk(1 << 16);
            while (ok)
            {
                DWORD got = 0;
                if (!WinHttpReadData(r, chunk.data(), DWORD(chunk.size()), &got))
                {
                    ok = false;
                    error = "the connection broke";
                    break;
                }
                if (!got)
                    break;
                total += got;
                if (f)
                {
                    if (fwrite(chunk.data(), 1, got, f) != got)
                    {
                        ok = false;
                        error = "disk write failed";
                    }
                    if (progress)
                        progress(total, want);
                }
                else if (body && body->size() < (4u << 20))
                    body->append(chunk.data(), got);
            }
            if (ok && want && total != want)
            {
                ok = false;
                error = "the download stopped early";
            }
        }
        else
            error = "no connection to the forge";
    }
    else
        error = "no connection to the forge";
    if (f && fclose(f))
        ok = false;
    if (to && !ok)
        DeleteFileW(to->c_str()); // never run half a download
    if (r)
        WinHttpCloseHandle(r);
    if (c)
        WinHttpCloseHandle(c);
    if (s)
        WinHttpCloseHandle(s);
    return ok;
}

} // namespace

// ---- small helpers ----

const wchar_t* Version() { return BL_W(BL_VERSION); }
std::string VersionUtf8() { return BL_VERSION; }

std::string Utf8(const std::wstring& s)
{
    std::string u(WideCharToMultiByte(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), int(s.size()), u.data(), int(u.size()), nullptr, nullptr);
    return u;
}

std::wstring Wide(const std::string& s)
{
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), w.data(), int(w.size()));
    return w;
}

std::string JsonEscape(const std::string& s)
{
    std::string o;
    for (unsigned char c : s)
    {
        if (c == '"' || c == '\\')
            o += '\\', o += char(c);
        else if (c == '\n')
            o += "\\n";
        else if (c == '\r')
            o += "\\r";
        else if (c == '\t')
            o += "\\t";
        else if (c < 0x20)
        {
            char b[8];
            snprintf(b, sizeof b, "\\u%04x", c);
            o += b;
        }
        else
            o += char(c);
    }
    return o;
}

std::string JsonString(const std::string& json, const std::string& key, size_t from)
{
    const std::string quoted = "\"" + key + "\"";
    size_t p = json.find(quoted, from);
    if (p == std::string::npos)
        return {};
    p = json.find_first_not_of(" \t\r\n", p + quoted.size());
    if (p == std::string::npos || json[p] != ':')
        return {};
    p = json.find_first_not_of(" \t\r\n", p + 1);
    if (p == std::string::npos || json[p] != '"')
        return {};
    std::string out;
    for (p++; p < json.size() && json[p] != '"'; p++)
    {
        if (json[p] == '\\' && p + 1 < json.size())
        {
            const char e = json[++p];
            if (e == 'u' && p + 4 < json.size())
            {
                const unsigned cp = unsigned(strtoul(json.substr(p + 1, 4).c_str(), nullptr, 16));
                p += 4;
                if (cp < 0x80)
                    out += char(cp);
                else if (cp < 0x800)
                    out += char(0xC0 | (cp >> 6)), out += char(0x80 | (cp & 0x3F));
                else
                    out += char(0xE0 | (cp >> 12)), out += char(0x80 | ((cp >> 6) & 0x3F)), out += char(0x80 | (cp & 0x3F));
            }
            else
                out += e == 'n' ? '\n' : e == 't' ? '\t' : e == 'r' ? '\r' : e;
        }
        else
            out += json[p];
    }
    return out;
}

int CompareVersions(const std::string& a, const std::string& b)
{
    size_t i = !a.empty() && (a[0] == 'v' || a[0] == 'V'), j = !b.empty() && (b[0] == 'v' || b[0] == 'V');
    while (i < a.size() || j < b.size())
    {
        unsigned long x = 0, y = 0;
        while (i < a.size() && isdigit((unsigned char)a[i]))
            x = x * 10 + unsigned(a[i++] - '0');
        while (j < b.size() && isdigit((unsigned char)b[j]))
            y = y * 10 + unsigned(b[j++] - '0');
        if (x != y)
            return x < y ? -1 : 1;
        i = i < a.size() && a[i] == '.' ? i + 1 : a.size();
        j = j < b.size() && b[j] == '.' ? j + 1 : b.size();
    }
    return 0;
}

// ---- install record ----

bool IsInstallDir(const std::wstring& dir)
{
    return !dir.empty() && Exists(dir + L"\\blacklist.exe") && Exists(dir + L"\\game\\default.img");
}

std::wstring FindInstall()
{
    std::wstring self = ThisExe();
    self.resize(self.find_last_of(L'\\'));
    if (IsInstallDir(self))
        return self;
    wchar_t buf[MAX_PATH * 2];
    DWORD size = sizeof buf;
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"InstallLocation", RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS && IsInstallDir(buf))
        return buf;
    return {};
}

std::wstring DefaultInstallDir()
{
    const std::wstring home = KnownDir(FOLDERID_Profile);
    return (home.empty() ? std::wstring(L"C:") : home) + L"\\Games\\BlacklistRecomp";
}

std::wstring InstalledVersion(const std::wstring& dir)
{
    std::wstring v;
    if (FILE* f = _wfopen((dir + L"\\version.txt").c_str(), L"r"))
    {
        char b[64] = "";
        if (fgets(b, sizeof b, f))
            for (char* c = b; *c && *c != '\r' && *c != '\n'; c++)
                v += wchar_t(*c);
        fclose(f);
    }
    return v;
}

std::wstring SavesDir() { return KnownDir(FOLDERID_LocalAppData) + L"\\BlacklistRecomp"; }
std::wstring SettingsIni() { return SavesDir() + L"\\settings.ini"; }

// ---- install ----

bool Install(const InstallArgs& a)
{
    g_cancel = false;
    g_lastPermille = -1;
    std::vector<std::wstring> wrote, made;
    const std::wstring dir = a.dir, game = dir + L"\\game";
    auto fail = [&](const std::string& msg)
    {
        Status("Install failed", "warn");
        Log(msg, "warn");
        for (auto it = wrote.rbegin(); it != wrote.rend(); ++it)
            DeleteFileW(it->c_str());
        for (auto it = made.rbegin(); it != made.rend(); ++it)
            RemoveDirectoryW(it->c_str()); // only empty folders this run made
        return Done("install", false, msg);
    };
    if (dir.size() < 4)
        return fail("Choose an install folder.");

    Status("Reading the discs");
    Log("Reading disc 1: " + Utf8(a.disc1));
    Disc discA, discB;
    std::string err;
    if (!discA.Open(a.disc1, err))
        return fail(err);
    Log("Reading disc 2: " + Utf8(a.disc2));
    if (!discB.Open(a.disc2, err))
        return fail(err);
    const bool swapped = discA.HasHdPack() && !discB.HasHdPack();
    if (swapped)
        Log("Disc 1 and disc 2 were picked the other way round: swapped.", "warn");
    Disc& d1 = swapped ? discB : discA;
    Disc& d2 = swapped ? discA : discB;
    if (!d1.Find(L"default.xex") || !d2.Find(L"default.xex"))
        return fail("default.xex is missing: these are not Splinter Cell: Blacklist discs for the Xbox 360.");
    if (!d2.HasHdPack())
        return fail("Disc 2 (Campaign Part 2 & HD Texture Pack) is needed: neither image has the HD Texture Pack, so both are disc 1 "
                    "or not Blacklist.");
    const Entry* lay1 = d1.Find(L"_dvd.layout");
    const Entry* lay2 = d2.Find(L"_dvd.layout");
    if (!lay1 || !lay2)
        return fail("_dvd.layout is missing on a disc: not Splinter Cell: Blacklist.");

    // What gets copied: disc 1, then disc 2's files disc 1 lacks; never $SystemUpdate (dashboard
    // updates), never the HD pack's raw package (extracted below instead).
    auto skip = [](const std::wstring& p)
    {
        const std::wstring l = Lower(p);
        return !l.compare(0, 14, L"$systemupdate\\") || !l.compare(0, wcslen(kHdPackDir), kHdPackDir) || l == L"_dvd.layout";
    };
    std::vector<std::pair<const Disc*, const Entry*>> plan;
    uint64_t total = 0, hdTotal = 0;
    for (auto& e : d1.files)
        if (!skip(e.path))
            plan.push_back({ &d1, &e }), total += e.size;
    for (auto& e : d2.files)
    {
        if (!Lower(e.path).compare(0, wcslen(kHdPackDir), kHdPackDir))
            hdTotal += e.size;
        else if (!skip(e.path) && !d1.Find(e.path))
            plan.push_back({ &d2, &e }), total += e.size;
    }
    MakeDirs(dir, &made);
    ULARGE_INTEGER freeBytes{};
    const uint64_t need = total + hdTotal * 2 + (512ull << 20);
    if (GetDiskFreeSpaceExW(dir.c_str(), &freeBytes, nullptr, nullptr) && freeBytes.QuadPart < need)
        return fail("Not enough free space: the game needs " + std::to_string(need >> 30) + " GB in " + Utf8(dir) + ", there are " +
                    std::to_string(freeBytes.QuadPart >> 30) + " GB.");
    MakeDirs(game, &made);

    // Title update first: a wrong file fails in seconds, not after the 14 GB copy.
    Status("Checking the title update");
    Log("Reading the title update: " + Utf8(a.tu));
    StfsPackage tu;
    if (!tu.Open(a.tu, &err))
        return fail("The title update could not be read (" + err + "). Pick Title Update 3: the file tu00000005_00000000 "
                    "(or tu00000003/4/7_00000000) from 555308B6\\000B0000.");
    if (tu.TitleId() != kTitleId || tu.ContentType() != kTitleUpdate)
        return fail("This file is not a Splinter Cell: Blacklist title update. Pick Title Update 3: tu00000005_00000000 (or "
                    "tu00000003/4/7_00000000).");
    const std::wstring tmp = TempDir() + L"BlacklistRecomp-install";
    MakeDirs(tmp, nullptr);
    std::vector<std::wstring> tmpFiles;
    if (!ExtractStfs(tu, tmp, tmpFiles, err))
        return fail("The title update could not be unpacked: " + err);
    auto cleanTmp = [&]
    {
        for (auto& f : tmpFiles)
            DeleteFileW(f.c_str());
    };

    Status("Building the game image");
    const std::wstring dump = TempDir() + L"bl_xex_dump.exe";
    if (!WriteResource(IDR_XEX_DUMP, dump))
    {
        cleanTmp();
        return fail("Cannot write the image tool to the temporary folder.");
    }
    const std::wstring img = game + L"\\default.img", hdr = game + L"\\default.xexhdr", xex = game + L"\\default.xex";
    wrote.push_back(img);
    wrote.push_back(hdr);
    wrote.push_back(xex);
    bool imageOk = false;
    uint64_t dummy = 0;
    // Disc 1's executable first (its XEX header is the tested one); it takes the TU3 files of media
    // 054F5A57 and 6C84B2D6. Disc 2's takes every TU3 file (tu00000003/4/5/7_00000000).
    for (const Disc* d : { &d1, &d2 })
    {
        if (!d->Copy(*d->Find(L"default.xex"), xex, dummy, [] {}))
            continue;
        for (const wchar_t* sub : { d == &d1 ? L"disc001" : L"disc002", d == &d1 ? L"disc002" : L"disc001" })
        {
            const std::wstring patch = tmp + L"\\" + sub + L"\\default.xexp";
            if (!Exists(patch))
                continue;
            const int rc = RunHidden(L"\"" + dump + L"\" \"" + xex + L"\" --patch \"" + patch + L"\" --out-img \"" + img +
                                     L"\" --out-header \"" + hdr + L"\"");
            if (rc == 0 && Sha256File(img) == BL_EXPECTED_IMAGE)
            {
                imageOk = true;
                Log(std::string("Game image built from ") + (d == &d2 ? "disc 2" : "disc 1") + " + " + Utf8(sub) + " patch: hash matches.",
                    "success");
                break;
            }
        }
        if (imageOk)
            break;
    }
    DeleteFileW(dump.c_str());
    if (!imageOk)
    {
        cleanTmp();
        return fail("The game image does not match this build. Use the USA/Europe discs and Title Update 3 "
                    "(tu00000005_00000000, or tu00000003/4/7_00000000).");
    }
    Progress(3);

    Status("Copying the game files");
    uint64_t done = 0;
    const uint64_t all = total + hdTotal;
    auto tick = [&] { Progress(3 + 92.0 * double(done) / double(all ? all : 1)); };
    size_t n = 0;
    for (auto& [disc, e] : plan)
    {
        if (g_cancel)
        {
            cleanTmp();
            return fail("Installation cancelled.");
        }
        if (!_wcsicmp(e->path.c_str(), L"default.xex"))
        {
            done += e->size;
            continue;
        }
        const std::wstring dst = game + L"\\" + e->path;
        MakeDirs(dst.substr(0, dst.find_last_of(L'\\')), &made);
        wrote.push_back(dst);
        if (!disc->Copy(*e, dst, done, tick))
        {
            cleanTmp();
            return fail(g_cancel ? "Installation cancelled." : "Copying " + Utf8(e->path) + " failed (disc read or disk full).");
        }
        if (++n % 100 == 0)
            Log("Copied " + std::to_string(n) + " of " + std::to_string(plan.size()) + " files");
    }
    std::string l1, l2, merged;
    if (!d1.ReadAll(*lay1, l1) || !d2.ReadAll(*lay2, l2) || !MergeLayouts(l1, l2, merged))
    {
        cleanTmp();
        return fail("The two discs' file tables (_dvd.layout) could not be merged: are both discs the same edition?");
    }
    wrote.push_back(game + L"\\_dvd.layout");
    WriteText(game + L"\\_dvd.layout", merged);
    Log("Copied " + std::to_string(plan.size()) + " files; file tables merged.", "success");

    Status("Unpacking the HD Texture Pack");
    for (auto& e : d2.files)
    {
        const std::wstring l = Lower(e.path);
        if (l.compare(0, wcslen(kHdPackDir), kHdPackDir) || l.find(L'\\', wcslen(kHdPackDir)) != std::wstring::npos)
            continue;
        const std::wstring name = e.path.substr(wcslen(kHdPackDir));
        const std::wstring raw = dir + L"\\hdpack.tmp";
        if (!d2.Copy(e, raw, done, tick))
        {
            DeleteFileW(raw.c_str());
            cleanTmp();
            return fail("Reading the HD Texture Pack from disc 2 failed.");
        }
        const std::wstring out = game + L"\\content_packages\\00000002\\" + name;
        bool ok;
        {
            StfsPackage pack; // closed before its raw copy is deleted
            ok = pack.Open(raw, &err) && pack.TitleId() == kTitleId && pack.ContentType() == kMarketplaceContent;
            if (ok)
            {
                MakeDirs(out, &made);
                wrote.push_back(out + L".header");
                ok = WriteContentHeader(pack, out, Utf8(name)) && ExtractStfs(pack, out, wrote, err);
            }
            else if (err.empty())
                err = "not the HD Texture Pack";
        }
        DeleteFileW(raw.c_str());
        if (!ok)
        {
            cleanTmp();
            return fail("Unpacking the HD Texture Pack failed: " + err);
        }
        Log("HD Texture Pack unpacked.", "success");
    }
    cleanTmp();

    Status("Installing the program");
    const std::wstring exe = dir + L"\\blacklist.exe";
    wrote.push_back(exe);
    if (!WriteResource(IDR_GAME_EXE, exe))
        return fail("Cannot write blacklist.exe.");
    if (!g_portable)
    {
        wrote.push_back(dir + L"\\launcher.exe");
        CopySelf(dir);
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const std::wstring launcher = dir + L"\\launcher.exe";
        if (a.desktop)
            if (auto d = KnownDir(FOLDERID_Desktop); !d.empty())
                MakeShortcut(d + L"\\" + kShortcut, launcher, dir);
        if (a.startMenu)
            if (auto s = KnownDir(FOLDERID_Programs); !s.empty())
                MakeShortcut(s + L"\\" + kShortcut, launcher, dir);
        CoUninitialize();
    }
    SaveRecord(dir);
    Progress(100);
    Status("Installed", "success");
    return Done("install", true, "Installed to " + Utf8(dir) + ".");
}

bool Update(const std::wstring& dir)
{
    g_lastPermille = -1;
    auto fail = [&](const std::string& m)
    {
        Status("Update failed", "warn");
        Log(m, "warn");
        return Done("update", false, m);
    };
    if (!IsInstallDir(dir))
        return fail("No installed game in " + Utf8(dir) + ".");
    Status("Updating to " + VersionUtf8());
    const std::wstring exe = dir + L"\\blacklist.exe", staged = exe + L".new";
    if (!WaitUnlocked(exe, 15000))
        return fail("The game is still running. Close it and try again.");
    Progress(20);
    if (Sha256File(dir + L"\\game\\default.img") != BL_EXPECTED_IMAGE)
        return fail("The installed game image does not match this version: install again from the discs.");
    Progress(60);
    if (!WriteResource(IDR_GAME_EXE, staged))
        return fail("Cannot write the new blacklist.exe.");
    if (!MoveFileExW(staged.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(staged.c_str());
        return fail("Cannot replace blacklist.exe (is the game running?).");
    }
    if (!g_portable && !CopySelf(dir))
        Log("launcher.exe could not be replaced (still open?): it updates next time.", "warn");
    SaveRecord(dir);
    Progress(100);
    Status("Updated", "success");
    return Done("update", true, "Updated to version " + VersionUtf8() + ". Game data, settings and saves were kept.");
}

bool Verify(const std::wstring& dir)
{
    g_lastPermille = -1;
    Status("Verifying the install");
    if (!IsInstallDir(dir))
        return Done("verify", false, "No installed game in " + Utf8(dir) + ".");
    Progress(10);
    const std::string sha = Sha256File(dir + L"\\game\\default.img", &g_cancel);
    Progress(80);
    const bool img = sha == BL_EXPECTED_IMAGE;
    Log(std::string("default.img ") + (img ? "matches" : "DOES NOT match") + " the recompiled code (sha256 " + sha.substr(0, 16) + "...)",
        img ? "success" : "warn");
    const bool hd = Exists(dir + L"\\game\\content_packages\\00000002");
    Log(hd ? "HD Texture Pack present." : "HD Texture Pack missing: install again from the discs for the sharper textures.", hd ? "success" : "warn");
    const bool lay = Exists(dir + L"\\game\\_dvd.layout");
    Progress(100);
    Status(img && lay ? "Install verified" : "Install damaged", img && lay ? "success" : "warn");
    return Done("verify", img && lay, img && lay ? "The install is complete." : "The install is damaged: install again from the discs.");
}

bool Play(const std::wstring& dir)
{
    if (!IsInstallDir(dir))
        return false;
    const std::wstring exe = dir + L"\\blacklist.exe";
    std::wstring cmd = L"\"" + exe + L"\"";
    STARTUPINFOW si{ sizeof si };
    PROCESS_INFORMATION pi;
    // CREATE_NO_WINDOW: blacklist.exe is a console program; no console window behind the game (it logs to blacklist.log).
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// ---- releases ----

Release CheckRelease()
{
    Release r;
    const char* test = getenv("BL_UPDATE_API"); // test feed; plain http allowed only then
    const std::string api = test && *test ? test : kForgeApi;
    DWORD code = 0;
    std::string body;
    if (!HttpGet(api, test && *test, code, &body, nullptr, r.error))
    {
        r.none = code == 404; // nothing published yet
        r.ok = r.none;
        return r;
    }
    r.ok = true;
    r.tag = JsonString(body, "tag_name");
    if (!r.tag.empty() && (r.tag[0] == 'v' || r.tag[0] == 'V'))
        r.tag.erase(0, 1);
    r.title = JsonString(body, "name");
    r.notes = JsonString(body, "body");
    size_t p = body.find("\"assets\"");
    while (p != std::string::npos && (p = body.find("\"name\"", p)) != std::string::npos)
    {
        const std::string name = JsonString(body, "name", p);
        p += 6;
        if (!name.compare(0, strlen(kAssetPrefix), kAssetPrefix) && name.size() > 4 && !name.compare(name.size() - 4, 4, ".exe"))
        {
            r.assetUrl = JsonString(body, "browser_download_url", p);
            break;
        }
    }
    r.newer = !r.tag.empty() && CompareVersions(r.tag, VersionUtf8()) > 0;
    return r;
}

bool DownloadAndRunSetup(const Release& r, const std::wstring& dir, bool play, std::string& error)
{
    if (r.assetUrl.empty())
    {
        error = "the release has no setup for Windows";
        return false;
    }
    const char* test = getenv("BL_UPDATE_API");
    const std::wstring setup = TempDir() + L"BlacklistRecomp-Setup-" + Wide(r.tag) + L".exe";
    DWORD code = 0;
    g_lastPermille = -1;
    Status("Downloading " + r.tag);
    if (!HttpGet(r.assetUrl, test && *test, code, nullptr, &setup, error,
                 [](uint64_t d, uint64_t t) { if (t) Progress(100.0 * double(d) / double(t)); }))
        return false;
    // No install yet (the setup run from Downloads): start the new setup as it is.
    std::wstring cmd = dir.empty() ? L"\"" + setup + L"\"" : L"\"" + setup + L"\" --update --dir \"" + dir + L"\"" + (play ? L" --play" : L"");
    STARTUPINFOW si{ sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
    {
        error = "could not start the downloaded setup";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

} // namespace core
