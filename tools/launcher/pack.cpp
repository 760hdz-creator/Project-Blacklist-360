// pack <in> <out>: LZMS-compresses a file with the Windows Compression API (cabinet.dll). The setup embeds the game
// and xex_dump this way (core.cpp WriteResource decompresses): 122 MB -> about 30 MB, under the forge's and
// GitLab's 100 MB upload limit.
#include <windows.h>
#include <compressapi.h>
#include <cstdio>
#include <vector>

static bool ReadAll(const wchar_t* path, std::vector<char>& data)
{
    FILE* f = _wfopen(path, L"rb");
    if (!f)
        return false;
    _fseeki64(f, 0, SEEK_END);
    data.resize(size_t(_ftelli64(f)));
    _fseeki64(f, 0, SEEK_SET);
    const bool ok = fread(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    return ok;
}

int wmain(int argc, wchar_t** argv)
{
    std::vector<char> in;
    if (argc != 3 || !ReadAll(argv[1], in))
        return fwprintf(stderr, L"pack <in> <out>: cannot read input\n"), 1;
    COMPRESSOR_HANDLE c;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &c))
        return 1;
    SIZE_T need = 0;
    Compress(c, in.data(), in.size(), nullptr, 0, &need);
    std::vector<char> out(need);
    SIZE_T size = 0;
    const bool ok = Compress(c, in.data(), in.size(), out.data(), out.size(), &size);
    CloseCompressor(c);
    FILE* f = ok ? _wfopen(argv[2], L"wb") : nullptr;
    if (!f || fwrite(out.data(), 1, size, f) != size)
        return fwprintf(stderr, L"pack: compress/write failed\n"), 1;
    fclose(f);
    wprintf(L"packed %s: %zu -> %zu bytes\n", argv[1], in.size(), size_t(size));
    return 0;
}
