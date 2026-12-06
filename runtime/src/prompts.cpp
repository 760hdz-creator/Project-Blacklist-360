// In-game button prompts for the device in use (prompts.h). PlayStation icons are the game's own PS3
// set, read at run time from the player's Default\dynamicflash.umd (nothing is shipped); Back/Start
// (SHARE/CREATE, OPTIONS) and the keyboard/mouse icons are drawn with GDI+ at 4x and box-filtered down.
#include <windows.h>
#include <objidl.h> // GDI+ needs IStream/PROPID (WIN32_LEAN_AND_MEAN drops them)
#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
namespace Gdiplus
{
using std::max;
using std::min;
}
#include <gdiplus.h>
#include <keybinds.h>
#include <prompts.h>
#include <runtime.h>
#include <settings.h>
#include <cstdio>
#include <thread>
#include <unordered_map>

namespace {

struct Icon
{
    const char* name;
    uint32_t width, height;
    uint64_t hash;
    uint64_t psHash; // the game's PS3 icon that replaces it; 0: drawn here
};
const Icon kIcons[] = {
#include "prompts_table.inc"
};

} // namespace

PromptSetting ParsePromptSetting(const char* value)
{
    std::string v = value ? value : "";
    for (auto& c : v)
        c = char(tolower((unsigned char)c));
    return v == "xbox" ? PromptSetting::Xbox : v == "playstation" ? PromptSetting::PlayStation
         : v == "keyboard" ? PromptSetting::Keyboard : PromptSetting::Auto;
}

static PromptStyle PadStyle(PadKind k)
{
    return k == PadKind::PS4 ? PromptStyle::PS4 : k == PadKind::PS5 ? PromptStyle::PS5 : PromptStyle::Xbox;
}

void PromptTracker::Note(PadKind pad, bool padActive, bool keyboardActive)
{
    if (pad == PadKind::PS4 || pad == PadKind::PS5)
        lastPs = pad;
    if (keyboardActive)
        last = int(PromptStyle::Keyboard);
    else if (padActive && pad != PadKind::None)
        last = int(PadStyle(pad));
}

PromptStyle PromptTracker::Style(PromptSetting setting, PadKind connected) const
{
    switch (setting)
    {
    case PromptSetting::Xbox: return PromptStyle::Xbox;
    case PromptSetting::PlayStation: return lastPs == PadKind::PS4 ? PromptStyle::PS4 : PromptStyle::PS5;
    case PromptSetting::Keyboard: return PromptStyle::Keyboard;
    default: break;
    }
    if (last >= 0)
        return PromptStyle(last);
    return PadStyle(connected); // before any input: the pad's icons (Xbox with none), never keys
}

static std::mutex g_trackerMutex;
static PromptTracker g_tracker;
static PadKind g_connected = PadKind::None;
static std::atomic<int> g_style{ -1 }; // -1: no input polled yet

void PromptNoteInput(PadKind pad, bool padActive, bool keyboardActive)
{
    const PromptSetting setting = ParsePromptSetting(CurrentInputSettings().buttonPrompts.c_str()); // F1 changes apply at once
    std::lock_guard lock(g_trackerMutex);
    g_connected = pad;
    g_tracker.Note(pad, padActive, keyboardActive);
    const int style = int(g_tracker.Style(setting, g_connected));
    if (g_style.exchange(style) != style)
        RuntimeLog("[prompts] style %s\n", style == 0 ? "xbox" : style == 1 ? "ps4" : style == 2 ? "ps5" : "keyboard");
}

bool LastInputKeyboard()
{
    std::lock_guard lock(g_trackerMutex);
    return g_tracker.last == int(PromptStyle::Keyboard);
}

PromptStyle CurrentPromptStyle()
{
    const int style = g_style.load();
    if (style >= 0)
        return PromptStyle(style);
    // Before the first poll: the setting alone (Auto: Xbox until a device is used).
    return PromptTracker{}.Style(ParsePromptSetting(CurrentInputSettings().buttonPrompts.c_str()), PadKind::None);
}

int PromptIconIndex(uint64_t blockHash, uint32_t width, uint32_t height)
{
    for (int i = 0; i < int(std::size(kIcons)); i++)
        if (kIcons[i].hash == blockHash && kIcons[i].width == width && kIcons[i].height == height)
            return i;
    return -1;
}

const char* PromptIconName(int index) { return index >= 0 && index < int(std::size(kIcons)) ? kIcons[index].name : "?"; }
uint32_t PromptIconWidth(int index) { return index >= 0 && index < int(std::size(kIcons)) ? kIcons[index].width : 0; }

// ---- the game's PlayStation icons -----------------------------------------------------------

namespace {

// zlib stream (RFC 1950/1951) inflate. False on a broken stream; `used` = bytes of `in` consumed.
class Inflater
{
public:
    bool Run(const uint8_t* in, size_t n, std::vector<uint8_t>& out, size_t& used)
    {
        m_in = in, m_n = n, m_pos = 2, m_bit = 0, m_bits = 0, m_fail = false;
        if (n < 2 || (in[0] & 0x0F) != 8 || ((in[0] << 8) | in[1]) % 31 != 0 || (in[1] & 0x20))
            return false;
        out.clear();
        bool last = false;
        while (!last)
        {
            last = Bits(1);
            const uint32_t type = Bits(2);
            if (m_fail)
                return false;
            if (type == 0)
            {
                m_bits = 0, m_bit = 0; // to a byte boundary
                if (m_pos + 4 > m_n)
                    return false;
                const uint32_t len = m_in[m_pos] | (m_in[m_pos + 1] << 8), nlen = m_in[m_pos + 2] | (m_in[m_pos + 3] << 8);
                m_pos += 4;
                if ((len ^ 0xFFFF) != nlen || m_pos + len > m_n)
                    return false;
                out.insert(out.end(), m_in + m_pos, m_in + m_pos + len);
                m_pos += len;
            }
            else if (type == 1 || type == 2)
            {
                if (!(type == 1 ? FixedTables() : DynamicTables()) || !Block(out))
                    return false;
            }
            else
                return false;
            if (out.size() > (64u << 20))
                return false;
        }
        used = m_pos + 4; // adler32
        return used <= m_n;
    }

private:
    struct Huff
    {
        uint16_t count[16], symbol[320];
    };
    const uint8_t* m_in = nullptr;
    size_t m_n = 0, m_pos = 0;
    uint32_t m_bit = 0, m_bits = 0;
    bool m_fail = false;
    Huff m_lit{}, m_dist{};

    uint32_t Bits(uint32_t need)
    {
        while (m_bits < need)
        {
            if (m_pos >= m_n)
                return m_fail = true, 0;
            m_bit |= uint32_t(m_in[m_pos++]) << m_bits;
            m_bits += 8;
        }
        const uint32_t v = m_bit & ((1u << need) - 1);
        m_bit >>= need, m_bits -= need;
        return v;
    }
    static bool Build(Huff& h, const uint8_t* lengths, uint32_t n)
    {
        uint16_t offs[16];
        memset(h.count, 0, sizeof h.count);
        for (uint32_t i = 0; i < n; i++)
            h.count[lengths[i]]++;
        h.count[0] = 0;
        int left = 1;
        for (int len = 1; len < 16; len++)
            if ((left = left * 2 - h.count[len]) < 0)
                return false;
        offs[1] = 0;
        for (int len = 1; len < 15; len++)
            offs[len + 1] = offs[len] + h.count[len];
        for (uint32_t i = 0; i < n; i++)
            if (lengths[i])
                h.symbol[offs[lengths[i]]++] = uint16_t(i);
        return true;
    }
    int Decode(const Huff& h)
    {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; len++)
        {
            code |= int(Bits(1));
            if (m_fail)
                return -1;
            const int count = h.count[len];
            if (code - count < first)
                return h.symbol[index + (code - first)];
            index += count, first += count, first <<= 1, code <<= 1;
        }
        return -1;
    }
    bool FixedTables()
    {
        uint8_t l[320];
        for (int i = 0; i < 288; i++)
            l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
        Build(m_lit, l, 288);
        for (int i = 0; i < 30; i++)
            l[i] = 5;
        Build(m_dist, l, 30);
        return true;
    }
    bool DynamicTables()
    {
        static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
        const uint32_t nlen = Bits(5) + 257, ndist = Bits(5) + 1, ncode = Bits(4) + 4;
        if (m_fail || nlen > 286 || ndist > 30)
            return false;
        uint8_t l[320] = {};
        for (uint32_t i = 0; i < ncode; i++)
            l[order[i]] = uint8_t(Bits(3));
        Huff code{};
        if (m_fail || !Build(code, l, 19))
            return false;
        memset(l, 0, sizeof l);
        for (uint32_t i = 0; i < nlen + ndist;)
        {
            int sym = Decode(code);
            if (sym < 0)
                return false;
            if (sym < 16)
            {
                l[i++] = uint8_t(sym);
                continue;
            }
            uint8_t v = 0;
            uint32_t rep;
            if (sym == 16)
            {
                if (i == 0)
                    return false;
                v = l[i - 1], rep = 3 + Bits(2);
            }
            else
                rep = sym == 17 ? 3 + Bits(3) : 11 + Bits(7);
            if (m_fail || i + rep > nlen + ndist)
                return false;
            while (rep--)
                l[i++] = v;
        }
        return !m_fail && Build(m_lit, l, nlen) && Build(m_dist, l + nlen, ndist);
    }
    bool Block(std::vector<uint8_t>& out)
    {
        static const uint16_t lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
        static const uint8_t lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
        static const uint16_t dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
        static const uint8_t dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
        for (;;)
        {
            int sym = Decode(m_lit);
            if (sym < 0)
                return false;
            if (sym < 256)
                out.push_back(uint8_t(sym));
            else if (sym == 256)
                return true;
            else
            {
                sym -= 257;
                if (sym >= 29)
                    return false;
                const uint32_t len = lbase[sym] + Bits(lext[sym]);
                const int ds = Decode(m_dist);
                if (ds < 0 || ds >= 30)
                    return false;
                const uint32_t dist = dbase[ds] + Bits(dext[ds]);
                if (m_fail || dist > out.size())
                    return false;
                const size_t from = out.size() - dist;
                for (uint32_t i = 0; i < len; i++)
                    out.push_back(out[from + i]);
            }
        }
    }
};

uint64_t Fnv64(const uint8_t* p, size_t n)
{
    uint64_t h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < n; i++)
        h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

// DXT5 (BC3, little-endian DDS order) to RGBA8 (R low byte).
std::vector<uint32_t> DecodeDxt5(const uint8_t* src, uint32_t w, uint32_t h)
{
    std::vector<uint32_t> out(size_t(w) * h);
    for (uint32_t by = 0; by < h / 4; by++)
        for (uint32_t bx = 0; bx < w / 4; bx++, src += 16)
        {
            uint32_t a[8] = { src[0], src[1] };
            if (a[0] > a[1])
                for (int i = 1; i < 7; i++)
                    a[i + 1] = ((7 - i) * a[0] + i * a[1]) / 7;
            else
            {
                for (int i = 1; i < 5; i++)
                    a[i + 1] = ((5 - i) * a[0] + i * a[1]) / 5;
                a[6] = 0, a[7] = 255;
            }
            uint64_t ai = 0;
            for (int i = 0; i < 6; i++)
                ai |= uint64_t(src[2 + i]) << (8 * i);
            const uint16_t c0 = uint16_t(src[8] | (src[9] << 8)), c1 = uint16_t(src[10] | (src[11] << 8));
            uint32_t c[4][3];
            auto rgb = [](uint16_t v, uint32_t* o) { o[0] = ((v >> 11) & 31) * 255 / 31, o[1] = ((v >> 5) & 63) * 255 / 63, o[2] = (v & 31) * 255 / 31; };
            rgb(c0, c[0]), rgb(c1, c[1]);
            for (int k = 0; k < 3; k++)
                c[2][k] = (2 * c[0][k] + c[1][k]) / 3, c[3][k] = (c[0][k] + 2 * c[1][k]) / 3;
            const uint32_t ci = src[12] | (src[13] << 8) | (src[14] << 16) | (uint32_t(src[15]) << 24);
            for (int i = 0; i < 16; i++)
            {
                const uint32_t* col = c[(ci >> (2 * i)) & 3];
                const uint32_t alpha = a[(ai >> (3 * i)) & 7];
                out[size_t(by * 4 + i / 4) * w + bx * 4 + i % 4] = col[0] | (col[1] << 8) | (col[2] << 16) | (alpha << 24);
            }
        }
    return out;
}

std::mutex g_psMutex;
std::unordered_map<uint64_t, std::vector<uint32_t>> g_psIcons; // PS3 icon hash -> 64x64 RGBA8
std::atomic<bool> g_psReady{ false };

void LoadPsIcons(std::string path)
{
    std::unordered_map<uint64_t, bool> wanted;
    for (const Icon& i : kIcons)
        if (i.psHash)
            wanted[i.psHash] = true;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return;
    std::vector<uint8_t> file;
    fseek(f, 0, SEEK_END);
    file.resize(size_t(ftell(f)));
    fseek(f, 0, SEEK_SET);
    const bool read = fread(file.data(), 1, file.size(), f) == file.size();
    fclose(f);
    if (!read)
        return;
    // A sequence of zlib streams (found by their header, as tools/prompts/icon_table.py does); the
    // icons are embedded DDS files in the inflated data, possibly across two streams (kept tail).
    std::unordered_map<uint64_t, std::vector<uint32_t>> found;
    std::vector<uint8_t> chunk, data;
    Inflater inflater;
    for (size_t pos = 0; pos + 2 < file.size() && found.size() < wanted.size();)
    {
        const uint8_t* hit = static_cast<const uint8_t*>(memchr(file.data() + pos, 0x78, file.size() - pos - 1));
        if (!hit)
            break;
        const size_t at = size_t(hit - file.data());
        size_t used = 0;
        if (hit[1] != 0xDA || !inflater.Run(hit, file.size() - at, chunk, used))
        {
            pos = at + 1;
            continue;
        }
        pos = at + used;
        const size_t keep = std::min<size_t>(data.size(), 8192);
        data.erase(data.begin(), data.end() - keep);
        data.insert(data.end(), chunk.begin(), chunk.end());
        constexpr size_t kIcon = 128 + 64 * 64;
        for (size_t i = 0; i + kIcon <= data.size(); i++)
        {
            if (data[i] != 'D' || memcmp(&data[i], "DDS |", 5) != 0)
                continue;
            uint32_t hgt, wid;
            memcpy(&hgt, &data[i + 12], 4), memcpy(&wid, &data[i + 16], 4);
            if (wid != 64 || hgt != 64 || memcmp(&data[i + 84], "DXT5", 4) != 0)
                continue;
            const uint64_t h = Fnv64(&data[i + 128], 64 * 64);
            if (wanted.count(h) && !found.count(h))
                found[h] = DecodeDxt5(&data[i + 128], 64, 64);
        }
    }
    {
        std::lock_guard l(g_psMutex);
        g_psIcons = std::move(found);
    }
    g_psReady = !g_psIcons.empty();
}

// The game's icon for `psHash` at width x width (64 as is, smaller box-filtered); false if not loaded.
bool GamePsIcon(uint64_t psHash, std::vector<uint32_t>& texels, uint32_t width)
{
    if (!psHash || !g_psReady || 64 % width)
        return false;
    std::lock_guard l(g_psMutex);
    const auto it = g_psIcons.find(psHash);
    if (it == g_psIcons.end())
        return false;
    const uint32_t k = 64 / width;
    for (uint32_t y = 0; y < width; y++)
        for (uint32_t x = 0; x < width; x++)
        {
            uint32_t r = 0, g = 0, b = 0, a = 0;
            for (uint32_t sy = 0; sy < k; sy++)
                for (uint32_t sx = 0; sx < k; sx++)
                {
                    const uint32_t p = it->second[(y * k + sy) * 64 + x * k + sx], pa = p >> 24;
                    a += pa, r += (p & 0xFF) * pa, g += ((p >> 8) & 0xFF) * pa, b += ((p >> 16) & 0xFF) * pa;
                }
            texels[size_t(y) * width + x] = a ? (r / a) | ((g / a) << 8) | ((b / a) << 16) | ((a / (k * k)) << 24) : 0;
        }
    return true;
}

} // namespace

void PromptLoadGameIcons(const std::string& gameDir)
{
    if (ParsePromptSetting(CurrentInputSettings().buttonPrompts.c_str()) == PromptSetting::Xbox)
        return;
    std::thread(LoadPsIcons, gameDir + "\\Default\\dynamicflash.umd").detach();
}

uint32_t PromptArtVersion() { return InputSettingsGeneration() * 2 + (g_psReady ? 1 : 0); }

// ---- drawing ---------------------------------------------------------------------------------

namespace {
using namespace Gdiplus;

constexpr int kSuper = 4; // drawn at 4x, box-filtered down
enum Dir { Up = 1, Down = 2, Left = 4, Right = 8 };

// What an icon shows, from its name.
struct Shape
{
    enum Kind { Face, Back, Start, Bumper, Trigger, Bumpers, Triggers, Stick, Dpad, Opsat } kind;
    char which = 0;      // face/opsat: a b x y; bumper/trigger/stick: l r
    int dirs = 0;        // stick/dpad arrows
    bool press = false;  // stick click
};

Shape ParseShape(const std::string& n)
{
    Shape s{ Shape::Face };
    auto dirsOf = [](const std::string& rest)
    {
        int d = 0;
        for (size_t i = 0; i < rest.size(); i++)
            if (rest[i] == 'u' && rest.compare(i, 2, "up") == 0) { d |= Up; i++; }
            else if (rest[i] == 'u') d |= Up;
            else if (rest[i] == 'd') d |= Down;
            else if (rest[i] == 'l') d |= Left;
            else if (rest[i] == 'r') d |= Right;
        return d;
    };
    if (n.rfind("btn_opsat_", 0) == 0)
        return { Shape::Opsat, n.back() };
    const std::string b = n.substr(7); // after "button_"
    if (b.size() == 1 && strchr("abxy", b[0]))
        return { Shape::Face, b[0] };
    if (b == "back") return { Shape::Back };
    if (b == "start") return { Shape::Start };
    if (b == "lb" || b == "rb") return { Shape::Bumper, b[0] };
    if (b == "lt" || b == "rt") return { Shape::Trigger, b[0] };
    if (b == "rb_lb") return { Shape::Bumpers };
    if (b == "rt_lt") return { Shape::Triggers };
    if (b[0] == 'd')
    {
        s = { Shape::Dpad };
        s.dirs = dirsOf(b.substr(1));
        return s;
    }
    // ls*/rs*, and al*/ar* (the same sticks: al = up/down, al_up, al_clic = click)
    s = { Shape::Stick, b[1] == 's' ? b[0] : b[1] };
    std::string rest = b.substr(2);
    s.press = rest.find("press") != std::string::npos || rest.find("clic") != std::string::npos;
    if (!s.press)
        s.dirs = b[1] == 's' ? dirsOf(rest) : rest.empty() ? (Up | Down) : dirsOf(rest);
    return s;
}

Color Rgb(uint32_t rgb, int a = 255) { return Color(BYTE(a), BYTE(rgb >> 16), BYTE(rgb >> 8), BYTE(rgb)); }

void RoundRect(GraphicsPath& p, REAL x, REAL y, REAL w, REAL h, REAL r)
{
    r = std::min({ r, w / 2, h / 2 });
    p.AddArc(x, y, 2 * r, 2 * r, 180, 90);
    p.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
    p.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
    p.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
    p.CloseFigure();
}

class Canvas
{
public:
    explicit Canvas(int size) : m_size(size), m_bmp(size, size, PixelFormat32bppARGB), m_g(&m_bmp)
    {
        m_g.SetSmoothingMode(SmoothingModeAntiAlias);
        m_g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        m_g.Clear(Color(0, 0, 0, 0));
    }
    Graphics& G() { return m_g; }
    REAL U() const { return REAL(m_size) / 64; } // one icon unit (64 units across)
    Bitmap& Bmp() { return m_bmp; }

    // Text centred in a box, shrunk until it fits.
    void Text(const wchar_t* text, REAL cx, REAL cy, REAL maxW, REAL maxH, Color color, bool bold = true)
    {
        FontFamily family(L"Arial");
        for (REAL size = maxH; size > 2; size *= 0.92f)
        {
            Font font(&family, size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
            RectF box;
            m_g.MeasureString(text, -1, &font, PointF(0, 0), StringFormat::GenericTypographic(), &box);
            if (box.Width <= maxW && box.Height <= maxH * 1.05f)
            {
                SolidBrush brush(color);
                m_g.DrawString(text, -1, &font, PointF(cx - box.Width / 2, cy - box.Height / 2), StringFormat::GenericTypographic(), &brush);
                return;
            }
        }
    }

private:
    int m_size;
    Bitmap m_bmp;
    Graphics m_g;
};

// Small filled triangle pointing in `dir`, tip at (x, y).
void Arrow(Canvas& c, REAL x, REAL y, int dir, REAL size, Color color)
{
    PointF p[3];
    const REAL s = size, h = size * 0.9f;
    switch (dir)
    {
    case Up: p[0] = { x, y }, p[1] = { x - s, y + h }, p[2] = { x + s, y + h }; break;
    case Down: p[0] = { x, y }, p[1] = { x - s, y - h }, p[2] = { x + s, y - h }; break;
    case Left: p[0] = { x, y }, p[1] = { x + h, y - s }, p[2] = { x + h, y + s }; break;
    default: p[0] = { x, y }, p[1] = { x - h, y - s }, p[2] = { x - h, y + s }; break;
    }
    SolidBrush b(color);
    c.G().FillPolygon(&b, p, 3);
}

const Color kGreen = Rgb(0x63E39A), kKeyText = Rgb(0x1E1E1E);

// A dark round button (PS face buttons, sticks).
void Disk(Canvas& c, REAL r, uint32_t top = 0x4A4A4A, uint32_t bottom = 0x161616)
{
    const REAL u = c.U(), cx = 32 * u, cy = 32 * u;
    GraphicsPath path;
    path.AddEllipse(cx - r * u, cy - r * u, 2 * r * u, 2 * r * u);
    LinearGradientBrush fill(PointF(0, cy - r * u), PointF(0, cy + r * u), Rgb(top), Rgb(bottom));
    c.G().FillPath(&fill, &path);
    Pen ring(Rgb(0x9A9A9A), 1.6f * u);
    c.G().DrawPath(&ring, &path);
}

void PsSymbol(Canvas& c, char which, REAL cx, REAL cy, REAL r)
{
    const REAL u = c.U();
    cx *= u, cy *= u, r *= u;
    switch (which)
    {
    case 'a': { Pen p(Rgb(0x8AB4FF), 4.2f * u); p.SetStartCap(LineCapRound), p.SetEndCap(LineCapRound);
        c.G().DrawLine(&p, cx - r, cy - r, cx + r, cy + r); c.G().DrawLine(&p, cx - r, cy + r, cx + r, cy - r); break; }
    case 'b': { Pen p(Rgb(0xFF6B6B), 4.2f * u); c.G().DrawEllipse(&p, cx - r * 1.08f, cy - r * 1.08f, r * 2.16f, r * 2.16f); break; }
    case 'x': { Pen p(Rgb(0xF59BD8), 4.2f * u); p.SetLineJoin(LineJoinRound); c.G().DrawRectangle(&p, cx - r, cy - r, 2 * r, 2 * r); break; }
    default: { Pen p(Rgb(0x48D9B0), 4.2f * u); p.SetLineJoin(LineJoinRound);
        PointF t[3] = { { cx, cy - r * 1.15f }, { cx - r * 1.15f, cy + r * 0.85f }, { cx + r * 1.15f, cy + r * 0.85f } };
        c.G().DrawPolygon(&p, t, 3); break; }
    }
}

// A light key cap (keyboard) or grey shoulder/pill (PS) with a centred label.
void Cap(Canvas& c, REAL x, REAL y, REAL w, REAL h, const wchar_t* label, REAL radius = 7, bool light = true)
{
    const REAL u = c.U();
    GraphicsPath path;
    RoundRect(path, x * u, y * u, w * u, h * u, radius * u);
    LinearGradientBrush fill(PointF(0, y * u), PointF(0, (y + h) * u), light ? Rgb(0xF2F2F2) : Rgb(0x5A5A5A), light ? Rgb(0xB4B4B4) : Rgb(0x262626));
    c.G().FillPath(&fill, &path);
    Pen border(light ? Rgb(0x2E2E2E) : Rgb(0xA0A0A0), 2.0f * u);
    c.G().DrawPath(&border, &path);
    if (label)
        c.Text(label, (x + w / 2) * u, (y + h / 2) * u, (w - 8) * u, (h - 10) * u, light ? kKeyText : Rgb(0xF0F0F0));
}

// Arrow key cap: one arrow, or all four for the plain d-pad.
void ArrowCap(Canvas& c, REAL x, REAL y, REAL w, REAL h, int dirs)
{
    Cap(c, x, y, w, h, nullptr);
    const REAL u = c.U(), cx = (x + w / 2) * u, cy = (y + h / 2) * u, s = std::min(w, h) * u;
    const Color dark = kKeyText;
    if (dirs == 0)
    {
        Arrow(c, cx, cy - s * 0.32f, Up, s * 0.11f, dark);
        Arrow(c, cx, cy + s * 0.32f, Down, s * 0.11f, dark);
        Arrow(c, cx - s * 0.32f, cy, Left, s * 0.11f, dark);
        Arrow(c, cx + s * 0.32f, cy, Right, s * 0.11f, dark);
        return;
    }
    const REAL a = s * 0.2f;
    if (dirs == Up) Arrow(c, cx, cy - a, Up, a, dark);
    if (dirs == Down) Arrow(c, cx, cy + a, Down, a, dark);
    if (dirs == Left) Arrow(c, cx - a, cy, Left, a, dark);
    if (dirs == Right) Arrow(c, cx + a, cy, Right, a, dark);
}

// Two caps side by side (pairs: L1 R1, W S, ...).
template <typename F>
void Pair(F&& draw)
{
    draw(2.0f, 30.0f);
    draw(34.0f, 30.0f);
}

// A mouse: buttons lit per mask (1 left, 2 right, 4 middle), optional move arrows around it.
void Mouse(Canvas& c, int lit, int dirs)
{
    const REAL u = c.U(), x = dirs ? 20 : 16, y = dirs ? 14 : 6, w = dirs ? 24 : 32, h = dirs ? 36 : 52;
    GraphicsPath body;
    RoundRect(body, x * u, y * u, w * u, h * u, (w / 2) * u);
    LinearGradientBrush fill(PointF(0, y * u), PointF(0, (y + h) * u), Rgb(0xF2F2F2), Rgb(0xB4B4B4));
    c.G().FillPath(&fill, &body);
    const REAL split = y + h * 0.42f;
    Region clip(&body);
    c.G().SetClip(&clip);
    SolidBrush on(kGreen);
    if (lit & 1) c.G().FillRectangle(&on, x * u, y * u, (w / 2) * u, (split - y) * u);
    if (lit & 2) c.G().FillRectangle(&on, (x + w / 2) * u, y * u, (w / 2) * u, (split - y) * u);
    c.G().ResetClip();
    Pen line(Rgb(0x2E2E2E), 1.8f * u);
    c.G().DrawLine(&line, x * u, split * u, (x + w) * u, split * u);
    c.G().DrawLine(&line, (x + w / 2) * u, y * u, (x + w / 2) * u, split * u);
    GraphicsPath wheel;
    RoundRect(wheel, (x + w / 2 - 3) * u, (y + h * 0.12f) * u, 6 * u, h * 0.2f * u, 3 * u);
    SolidBrush wheelFill(lit & 4 ? kGreen : Rgb(0x5A5A5A));
    c.G().FillPath(&wheelFill, &wheel);
    Pen border(Rgb(0x2E2E2E), 2.0f * u);
    c.G().DrawPath(&border, &body);
    const REAL cx = 32 * u, cy = (y + h / 2) * u, a = 5 * u;
    if (dirs & Up) Arrow(c, cx, (y - 2) * u, Up, a, kGreen);
    if (dirs & Down) Arrow(c, cx, (y + h + 2) * u, Down, a, kGreen);
    if (dirs & Left) Arrow(c, (x - 3) * u, cy, Left, a, kGreen);
    if (dirs & Right) Arrow(c, (x + w + 3) * u, cy, Right, a, kGreen);
}

void PsStick(Canvas& c, const Shape& s)
{
    Disk(c, 21, 0x6A6A6A, 0x2A2A2A);
    const REAL u = c.U();
    Pen inner(Rgb(0x8A8A8A), 1.2f * u);
    c.G().DrawEllipse(&inner, 17 * u, 17 * u, 30 * u, 30 * u);
    const wchar_t* label = s.which == 'l' ? (s.press ? L"L3" : L"L") : (s.press ? L"R3" : L"R");
    c.Text(label, 32 * u, 32.5f * u, 22 * u, 20 * u, Rgb(0xF0F0F0));
    const REAL a = 5.5f * u;
    if (s.press)
    {
        Arrow(c, 32 * u, 16 * u, Down, a, kGreen), Arrow(c, 32 * u, 48 * u, Up, a, kGreen);
        Arrow(c, 16 * u, 32 * u, Right, a, kGreen), Arrow(c, 48 * u, 32 * u, Left, a, kGreen);
        return;
    }
    if (s.dirs & Up) Arrow(c, 32 * u, 5 * u, Up, a, kGreen);
    if (s.dirs & Down) Arrow(c, 32 * u, 59 * u, Down, a, kGreen);
    if (s.dirs & Left) Arrow(c, 5 * u, 32 * u, Left, a, kGreen);
    if (s.dirs & Right) Arrow(c, 59 * u, 32 * u, Right, a, kGreen);
}

// PlayStation d-pad: four separate arrow-shaped keys, the named directions lit.
void PsDpad(Canvas& c, int dirs)
{
    const REAL u = c.U();
    auto key = [&](int dir)
    {
        // An arrow key pointing outward: a 14-wide stem from the centre with a pointed tip.
        PointF p[5] = { { -7, -9 }, { 7, -9 }, { 7, -24 }, { 0, -30 }, { -7, -24 } };
        for (auto& q : p)
        {
            REAL x = q.X, y = q.Y;
            if (dir == Down) y = -y;
            if (dir == Left) std::swap(x, y);
            if (dir == Right) std::swap(x, y), x = -x;
            q = { (32 + x) * u, (32 + y) * u };
        }
        LinearGradientBrush fill(PointF(0, 2 * u), PointF(0, 62 * u), (dirs & dir) ? kGreen : Rgb(0x6A6A6A), (dirs & dir) ? Rgb(0x2E9A5E) : Rgb(0x2A2A2A));
        c.G().FillPolygon(&fill, p, 5);
        Pen border(Rgb(0xA0A0A0), 1.6f * u);
        border.SetLineJoin(LineJoinRound);
        c.G().DrawPolygon(&border, p, 5);
    };
    key(Up), key(Down), key(Left), key(Right);
}

void DrawPs(Canvas& c, const Shape& s, bool ps4)
{
    switch (s.kind)
    {
    case Shape::Face: Disk(c, 23); PsSymbol(c, s.which, 32, 32, 9); break;
    case Shape::Back: Cap(c, 4, 19, 56, 26, ps4 ? L"SHARE" : L"CREATE", 13, false); break;
    case Shape::Start: Cap(c, 4, 19, 56, 26, L"OPTIONS", 13, false); break;
    case Shape::Bumper: Cap(c, 6, 17, 52, 30, s.which == 'l' ? L"L1" : L"R1", 10, false); break;
    case Shape::Trigger: Cap(c, 10, 6, 44, 52, s.which == 'l' ? L"L2" : L"R2", 14, false); break;
    case Shape::Bumpers: Pair([&](REAL x, REAL w) { Cap(c, x, 19, w - 2, 26, x < 10 ? L"L1" : L"R1", 9, false); }); break;
    case Shape::Triggers: Pair([&](REAL x, REAL w) { Cap(c, x, 12, w - 2, 40, x < 10 ? L"L2" : L"R2", 11, false); }); break;
    case Shape::Stick: PsStick(c, s); break;
    case Shape::Dpad: PsDpad(c, s.dirs); break;
    case Shape::Opsat:
    {
        // The OPSAT screen's own look: dark green disk, green ring and symbol.
        const REAL u = c.U();
        SolidBrush fill(Rgb(0x14261E));
        c.G().FillEllipse(&fill, 3 * u, 3 * u, 58 * u, 58 * u);
        Pen ring(Rgb(0x6CD39A), 4 * u);
        c.G().DrawEllipse(&ring, 4 * u, 4 * u, 56 * u, 56 * u);
        PsSymbol(c, s.which, 32, 32, 13);
        break;
    }
    }
}

// The first key bound to a control: a key cap with its label, or the mouse with that button lit.
void KeyIcon(Canvas& c, int code, REAL x = 2, REAL y = 16, REAL w = 60, REAL h = 32)
{
    if (code == VK_LBUTTON || code == VK_RBUTTON || code == VK_MBUTTON || code == kWheelUp || code == kWheelDown)
    {
        Mouse(c, code == VK_LBUTTON ? 1 : code == VK_RBUTTON ? 2 : 4, code == kWheelUp ? Up : code == kWheelDown ? Down : 0);
        return;
    }
    if (code == VK_UP || code == VK_DOWN || code == VK_LEFT || code == VK_RIGHT)
    {
        const REAL s = std::min(w, h + 12);
        ArrowCap(c, x + (w - s) / 2, y + (h - s) / 2, s, s, code == VK_UP ? Up : code == VK_DOWN ? Down : code == VK_LEFT ? Left : Right);
        return;
    }
    const std::string label = code ? (code == VK_XBUTTON1 ? "M4" : code == VK_XBUTTON2 ? "M5" : KeyLabel(code)) : "-";
    const std::wstring wide(label.begin(), label.end());
    if (wide.size() <= 2 && w > 44)
        Cap(c, 10, 10, 44, 44, wide.c_str()); // a square letter key
    else
        Cap(c, x, y, w, h, wide.c_str());
}

void DrawKeyboard(Canvas& c, const Shape& s)
{
    const KeyBindings keys = CurrentKeyBindings();
    auto first = [&](Control ctl) { return keys[ctl].empty() ? 0 : keys[ctl][0]; };
    auto pair = [&](int a, int b) { Pair([&](REAL x, REAL w) { KeyIcon(c, x < 10 ? a : b, x, 17, w - 2, 30); }); };
    auto dirs = [&](int d, Control u, Control dn, Control l, Control r, bool mouseFallback)
    {
        const int n = !!(d & Up) + !!(d & Down) + !!(d & Left) + !!(d & Right);
        if (n == 1)
            KeyIcon(c, first(d == Up ? u : d == Down ? dn : d == Left ? l : r));
        else if (n == 2)
            pair(first(d & Up ? u : l), first(d & Down ? dn : r));
        else if (mouseFallback)
            Mouse(c, 0, d ? d : Up | Down | Left | Right);
        else
        {
            // All four: their labels in one cap when they are single letters ("WASD"), else up/down.
            std::wstring all;
            for (Control ctl : { u, l, dn, r })
            {
                const std::string k = first(ctl) ? KeyLabel(first(ctl)) : "";
                if (k.size() != 1)
                    return pair(first(u), first(dn));
                all += wchar_t(k[0]);
            }
            Cap(c, 2, 16, 60, 32, all.c_str());
        }
    };
    switch (s.kind)
    {
    case Shape::Face:
        KeyIcon(c, first(s.which == 'a' ? Control::A : s.which == 'b' ? Control::B : s.which == 'x' ? Control::X : Control::Y));
        break;
    case Shape::Back: KeyIcon(c, first(Control::Back)); break;
    case Shape::Start: KeyIcon(c, first(Control::Start)); break;
    case Shape::Bumper: KeyIcon(c, first(s.which == 'l' ? Control::LB : Control::RB)); break;
    case Shape::Bumpers: pair(first(Control::LB), first(Control::RB)); break;
    case Shape::Trigger: KeyIcon(c, first(s.which == 'l' ? Control::LT : Control::RT)); break;
    case Shape::Triggers: pair(first(Control::LT), first(Control::RT)); break;
    case Shape::Stick:
        if (s.press)
            KeyIcon(c, first(s.which == 'l' ? Control::LS : Control::RS));
        else if (s.which == 'l')
            dirs(s.dirs, Control::MoveUp, Control::MoveDown, Control::MoveLeft, Control::MoveRight, false);
        else // looking: the mouse, unless keys are bound for one direction asked
            dirs(s.dirs, Control::LookUp, Control::LookDown, Control::LookLeft, Control::LookRight, true);
        break;
    case Shape::Dpad:
        if (s.dirs == 0)
            ArrowCap(c, 10, 10, 44, 44, 0);
        else
            dirs(s.dirs, Control::DpadUp, Control::DpadDown, Control::DpadLeft, Control::DpadRight, false);
        break;
    case Shape::Opsat:
    {
        const REAL u = c.U();
        SolidBrush fill(Rgb(0x14261E));
        c.G().FillEllipse(&fill, 3 * u, 3 * u, 58 * u, 58 * u);
        Pen ring(Rgb(0x6CD39A), 4 * u);
        c.G().DrawEllipse(&ring, 4 * u, 4 * u, 56 * u, 56 * u);
        const std::string k = KeyLabel(first(s.which == 'a' ? Control::A : Control::B));
        const std::wstring wide(k.begin(), k.end());
        c.Text(wide.c_str(), 32 * u, 32 * u, 46 * u, 24 * u, Rgb(0x8DE0B0));
        break;
    }
    }
}

void StartGdiplus()
{
    static std::once_flag once;
    std::call_once(once, []
    {
        GdiplusStartupInput input;
        ULONG_PTR token;
        GdiplusStartup(&token, &input, nullptr); // kept for the process
    });
}

} // namespace

bool PromptRedraw(int index, PromptStyle style, std::vector<uint32_t>& texels, uint32_t width, uint32_t height)
{
    if (style == PromptStyle::Xbox || index < 0 || index >= int(std::size(kIcons)) || width != height || width == 0 ||
        texels.size() != size_t(width) * height)
        return false;
    if (style != PromptStyle::Keyboard && GamePsIcon(kIcons[index].psHash, texels, width))
        return true;
    StartGdiplus();
    const Shape shape = ParseShape(kIcons[index].name);
    const int size = int(width) * kSuper;
    {
        Canvas canvas(size);
        if (style == PromptStyle::Keyboard)
            DrawKeyboard(canvas, shape);
        else
            DrawPs(canvas, shape, style == PromptStyle::PS4);
        canvas.G().Flush();
        BitmapData data{};
        Rect all(0, 0, size, size);
        if (canvas.Bmp().LockBits(&all, ImageLockModeRead, PixelFormat32bppARGB, &data) != Ok)
            return false;
        // Box filter kSuper x kSuper with alpha weighting (straight alpha out).
        for (uint32_t y = 0; y < height; y++)
            for (uint32_t x = 0; x < width; x++)
            {
                uint32_t r = 0, g = 0, b = 0, a = 0;
                for (int sy = 0; sy < kSuper; sy++)
                {
                    const uint32_t* row = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(data.Scan0) + (y * kSuper + sy) * data.Stride);
                    for (int sx = 0; sx < kSuper; sx++)
                    {
                        const uint32_t p = row[x * kSuper + sx], pa = p >> 24;
                        a += pa, r += ((p >> 16) & 0xFF) * pa, g += ((p >> 8) & 0xFF) * pa, b += (p & 0xFF) * pa;
                    }
                }
                const uint32_t n = kSuper * kSuper;
                uint32_t out = 0;
                if (a)
                    out = (r / a) | ((g / a) << 8) | ((b / a) << 16) | ((a / n) << 24);
                texels[size_t(y) * width + x] = out;
            }
        canvas.Bmp().UnlockBits(&data);
    }
    return true;
}

// Screens\<lang>\Continue.bmp (loading screen "A Continue" strip, 1280x95 24-bit bottom-up, the
// same in every language): the A button is baked in, a 35 px green disc centred at (101, 35)
// top-down. Erase the disc (each row's background from just left of it) and composite the
// redrawn button_a, sized so its disc matches.
bool PromptPatchContinueBmp(std::vector<uint8_t>& file, PromptStyle style)
{
    if (style == PromptStyle::Xbox || file.size() < 54 || file[0] != 'B' || file[1] != 'M')
        return false;
    auto u32 = [&](size_t o) { uint32_t v; memcpy(&v, &file[o], 4); return v; };
    const uint32_t offset = u32(10), width = u32(18);
    const int32_t height = int32_t(u32(22));
    const uint16_t bpp = uint16_t(file[28] | (file[29] << 8));
    if (width != 1280 || height != 95 || bpp != 24 || u32(30) != 0)
        return false;
    const size_t stride = (size_t(width) * 3 + 3) & ~size_t(3);
    if (offset + stride * height > file.size())
        return false;
    auto px = [&](int x, int y) { return &file[offset + stride * size_t(height - 1 - y) + size_t(x) * 3]; }; // BGR, y top-down
    constexpr int kCx = 101, kCy = 35, kErase = 21, kSize = 48; // disc ~52/64 of an icon
    const uint8_t* c = px(kCx + 8, kCy - 8); // on the disc, off the letter
    if (!(c[1] > c[2] + 40 && c[1] > 110))
        return false; // not the layout we know
    int index = -1;
    for (int i = 0; i < int(std::size(kIcons)); i++)
        if (!strcmp(kIcons[i].name, "button_a"))
            index = i;
    std::vector<uint32_t> icon(size_t(kSize) * kSize);
    if (!PromptRedraw(index, style, icon, kSize, kSize))
        return false;
    for (int y = kCy - kErase; y <= kCy + kErase; y++)
    {
        const uint8_t* bg = px(kCx - kErase - 1, y);
        for (int x = kCx - kErase; x <= kCx + kErase; x++)
            if ((x - kCx) * (x - kCx) + (y - kCy) * (y - kCy) <= kErase * kErase)
                memcpy(px(x, y), bg, 3);
    }
    const int x0 = kCx - kSize / 2, y0 = kCy - kSize / 2;
    for (int y = 0; y < kSize; y++)
        for (int x = 0; x < kSize; x++)
        {
            const uint32_t s = icon[size_t(y) * kSize + x], a = s >> 24;
            uint8_t* d = px(x0 + x, y0 + y);
            const uint32_t rgb[3] = { (s >> 16) & 0xFF, (s >> 8) & 0xFF, s & 0xFF }; // B G R
            for (int k = 0; k < 3; k++)
                d[k] = uint8_t((rgb[k] * a + d[k] * (255 - a) + 127) / 255);
        }
    return true;
}
