#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <vector>
#include <string>
#include <atomic>
#include <mutex>
#include <settings.h>
#include <runtime.h>

extern std::string g_gameDir; // fs.cpp

static std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(tolower(c)); });
    return s;
}

// Calls f(key, value) for every key=value line of [section] (all lowercased).
template <typename F>
static void ForEachSetting(const std::filesystem::path& ini, const char* wanted, F f)
{
    std::ifstream in(ini);
    std::string line, section;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.size() > 2 && line.front() == '[')
        {
            section = Lower(line.substr(1, line.find(']') - 1));
            continue;
        }
        size_t eq = line.find('=');
        if (section != wanted || eq == std::string::npos)
            continue;
        f(Lower(line.substr(0, eq)), Lower(line.substr(eq + 1)));
    }
}

static bool Truthy(const std::string& value) { return value != "0" && value != "false"; }

static std::atomic<uint32_t> g_inputGeneration{ 1 };
void InputSettingsChanged() { g_inputGeneration++; }
uint32_t InputSettingsGeneration() { return g_inputGeneration.load(); }

InputSettings CurrentInputSettings()
{
    static std::mutex m;
    static InputSettings cached;
    static uint32_t loaded = 0;
    std::lock_guard l(m);
    if (const uint32_t g = g_inputGeneration.load(); g != loaded)
        cached = LoadInputSettings(SettingsPath()), loaded = g;
    return cached;
}

InputSettings LoadInputSettings(const std::filesystem::path& ini)
{
    InputSettings s;
    ForEachSetting(ini, "input", [&](const std::string& key, const std::string& value)
    {
        if (key == "mouselook")
            s.mouseLook = Truthy(value);
        else if (key == "mouseinverty")
            s.mouseInvertY = Truthy(value);
        else if (key == "mouselinear")
            s.mouseLinear = Truthy(value);
        else if (key == "mousedirect")
            s.mouseDirect = Truthy(value);
        else if (key == "sticklinear")
            s.stickLinear = Truthy(value);
        else if (key == "playstationnative")
            s.sdlGamepads = Truthy(value);
        else if (key == "splitkeyboards")
            s.splitKeyboards = Truthy(value);
        else if (key == "buttonprompts")
            s.buttonPrompts = value;
        else if (key == "mousedpi")
        {
            const int v = atoi(value.c_str());
            if (v >= 100 && v <= 32000)
                s.mouseDpi = uint32_t(v);
        }
        else if (key == "mousesensitivity")
        {
            float v = float(atof(value.c_str()));
            if (v >= 0.1f && v <= 10.0f)
                s.mouseSensitivity = v;
        }
    });
    return s;
}

DisplaySettings LoadDisplaySettings(const std::filesystem::path& ini)
{
    DisplaySettings s;
    ForEachSetting(ini, "display", [&](const std::string& key, const std::string& value)
    {
        if (key == "scale")
        {
            const double v = atof(value.c_str());
            if (std::abs(NearestScale(v) - v) < 0.01)
                s.scale = NearestScale(v);
        }
        else if (key == "mode")
        {
            if (value == "windowed") s.mode = DisplaySettings::Windowed;
            else if (value == "borderless") s.mode = DisplaySettings::Borderless;
            else if (value == "fullscreen") s.mode = DisplaySettings::Fullscreen;
        }
        else if (key == "vsync")
            s.vsync = Truthy(value);
        else if (key == "texturesharpness")
        {
            int v = atoi(value.c_str());
            if (v >= 0 && v <= 2)
                s.textureSharpness = uint32_t(v);
        }
        else if (key == "anisotropy")
        {
            int v = atoi(value.c_str());
            if (v >= 1 && v <= 16)
                s.anisotropy = uint32_t(v);
        }
        else if (key == "framerate")
        {
            const int v = atoi(value.c_str());
            if (v == 30 || v == 60 || v == 120 || v == 144 || v == 240 || v == 0)
                s.frameRate = uint32_t(v);
        }
        else if (key == "ultrawide")
            s.ultrawide = Truthy(value);
        else if (key == "gpu")
            s.gpu = value == "auto" ? "" : value;
        else if (key == "monitor")
            s.monitor = value == "auto" || value == "primary" ? "" : value;
        else if (key == "fov")
        {
            int v = atoi(value.c_str());
            if (v >= 60 && v <= 110)
                s.fov = uint32_t(v);
        }
        else if (key == "antialiasing")
        {
            if (value == "off") s.antiAliasing = DisplaySettings::AaOff;
            else if (value == "fxaa") s.antiAliasing = DisplaySettings::AaFxaa;
            else if (value == "smaa") s.antiAliasing = DisplaySettings::AaSmaa;
        }
        else if (key == "sharpening")
        {
            int v = atoi(value.c_str());
            if (v >= 0 && v <= 100)
                s.sharpening = uint32_t(v);
        }
        else if (key == "gamma")
        {
            int v = atoi(value.c_str());
            if (v >= 50 && v <= 200)
                s.gamma = uint32_t(v);
        }
        else if (key == "hdr")
            s.hdr = Truthy(value);
        else if (key == "bloom")
        {
            int v = atoi(value.c_str());
            if (v >= 0 && v <= 200)
                s.bloom = uint32_t(v);
        }
        else if (key == "depthoffield")
            s.depthOfField = Truthy(value);
        else if (key == "haze")
            s.haze = Truthy(value);
        else if (key == "shadowquality")
            s.shadowQuality = value == "low" ? DisplaySettings::ShadowLow : value == "medium" ? DisplaySettings::ShadowMedium
                                                                                       : DisplaySettings::ShadowHigh;
        else if (key == "hdrpeak")
        {
            int v = atoi(value.c_str());
            if (v >= 100 && v <= 10000)
                s.hdrPeakNits = uint32_t(v);
        }
        else if (key == "hdrpaperwhite")
        {
            int v = atoi(value.c_str());
            if (v >= 80 && v <= 500)
                s.hdrPaperWhiteNits = uint32_t(v);
        }
        else if (key == "upscaler")
            s.upscaler = value == "nis" ? DisplaySettings::UpscalerNis : DisplaySettings::UpscalerLanczos;
        else if (key == "upscaling")
        {
            for (int m = DisplaySettings::UpOff; m <= DisplaySettings::UpUltraPerformance; m++)
                if (value == Lower(UpscalingName(DisplaySettings::Upscaling(m))))
                    s.upscaling = DisplaySettings::Upscaling(m);
        }
    });
    return s;
}

const char* UpscalingName(DisplaySettings::Upscaling mode)
{
    static const char* const names[] = { "Off", "Native", "Quality", "Balanced", "Performance", "UltraPerformance" };
    return names[std::clamp(int(mode), 0, 5)];
}

const char* AntiAliasingName(DisplaySettings::AntiAliasing aa)
{
    return aa == DisplaySettings::AaFxaa ? "FXAA" : aa == DisplaySettings::AaSmaa ? "SMAA" : "Off";
}

float NearestScale(double v)
{
    float best = kScales[0];
    for (float s : kScales)
        if (std::abs(s - v) < std::abs(best - v))
            best = s;
    return best;
}

float UpscalingScale(DisplaySettings::Upscaling mode, uint32_t windowHeight, float manualScale)
{
    static const double ratios[] = { 1.0, 1.0, 1.5, 1.7, 2.0, 3.0 };
    if (mode == DisplaySettings::UpOff || !windowHeight)
        return NearestScale(manualScale);
    const double rows = double(windowHeight) / ratios[std::clamp(int(mode), 0, 5)];
    return NearestScale(rows / 720.0);
}

UpdateSettings LoadUpdateSettings(const std::filesystem::path& ini)
{
    UpdateSettings s;
    ForEachSetting(ini, "update", [&](const std::string& key, const std::string& value)
    {
        if (key == "checkonstart")
            s.checkOnStart = Truthy(value);
        else if (key == "repo" && value.find('/') != std::string::npos)
            s.repo = value;
    });
    return s;
}

// X_LANGUAGE ids the title maps to a text file Default\loc-<code>.umd (sub_82727C98: console language -> code).
// The discs carry a few of them, per region. Danish, Czech and Hungarian have a text file but no console language.
static const struct { uint32_t id; const char* name; const char* code; } kLanguages[] = {
    { 1, "English", "int" }, { 3, "German", "deu" }, { 4, "French", "fra" }, { 5, "Spanish", "esp" }, { 6, "Italian", "ita" },
    { 9, "Portuguese", "por" }, { 11, "Polish", "pol" }, { 12, "Russian", "rus" }, { 13, "Swedish", "swe" },
    { 15, "Norwegian", "nor" }, { 16, "Dutch", "nl" },
};

std::vector<uint32_t> GameLanguagesOnDisc(const std::filesystem::path& gameDir)
{
    std::vector<uint32_t> ids;
    std::error_code ec;
    for (auto& l : kLanguages)
        if (l.id == 1 || std::filesystem::is_regular_file(gameDir / "Default" / (std::string("loc-") + l.code + ".umd"), ec))
            ids.push_back(l.id);
    return ids;
}

const char* GameLanguageName(uint32_t id)
{
    for (auto& l : kLanguages)
        if (l.id == id)
            return l.name;
    return nullptr;
}

static uint32_t ParseLanguage(std::string value)
{
    for (auto& c : value)
        c = char(tolower(uint8_t(c)));
    for (auto& l : kLanguages)
    {
        std::string n = l.name;
        for (auto& c : n)
            c = char(tolower(uint8_t(c)));
        if (value == n)
            return l.id;
    }
    const uint32_t n = uint32_t(strtoul(value.c_str(), nullptr, 10));
    return GameLanguageName(n) ? n : 0;
}

uint32_t AudioVolumeSetting()
{
    uint32_t v = 100;
    ForEachSetting(SettingsPath(), "audio", [&](const std::string& key, const std::string& value)
    {
        if (key == "volume")
            v = uint32_t(std::clamp(atoi(value.c_str()), 0, 100));
    });
    return v;
}

uint32_t ChosenGameLanguage()
{
    static const uint32_t id = []
    {
        uint32_t v = 0;
        if (const char* env = getenv("SCDA_LANGUAGE"))
            v = ParseLanguage(env);
        else
            ForEachSetting(SettingsPath(), "general", [&](const std::string& key, const std::string& value)
            {
                if (key == "language")
                    v = ParseLanguage(value);
            });
        if (v > 1)
        {
            // The disc must carry the text (Default\loc-<code>.umd); else English, as a console would.
            const auto onDisc = GameLanguagesOnDisc(g_gameDir);
            const bool found = std::find(onDisc.begin(), onDisc.end(), v) != onDisc.end();
            RuntimeLog("[settings] Language %s%s\n", GameLanguageName(v), found ? "" : ": no text on this disc, using English");
            if (!found)
                v = 0;
        }
        return v;
    }();
    return id;
}

uint32_t GameLanguage()
{
    return std::max(ChosenGameLanguage(), 1u);
}

bool SaveSetting(const std::filesystem::path& ini, const std::string& section, const std::string& key, const std::string& value)
{
    std::vector<std::string> lines;
    {
        std::ifstream in(ini);
        std::string line;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            lines.push_back(line);
        }
    }
    const std::string wantSection = Lower(section), wantKey = Lower(key);
    std::string current;
    size_t sectionEnd = std::string::npos; // index after the wanted section's last line
    bool done = false;
    for (size_t i = 0; i < lines.size() && !done; i++)
    {
        const std::string& line = lines[i];
        if (line.size() > 2 && line.front() == '[')
        {
            current = Lower(line.substr(1, line.find(']') - 1));
            continue;
        }
        if (current != wantSection)
            continue;
        sectionEnd = i + 1;
        const size_t eq = line.find('=');
        if (eq != std::string::npos && Lower(line.substr(0, eq)) == wantKey)
        {
            lines[i] = key + "=" + value;
            done = true;
        }
    }
    if (!done)
    {
        if (sectionEnd == std::string::npos)
        {
            // Section header without keys: insert right after it; no section: append one.
            for (size_t i = 0; i < lines.size(); i++)
                if (lines[i].size() > 2 && lines[i].front() == '[' && Lower(lines[i].substr(1, lines[i].find(']') - 1)) == wantSection)
                    sectionEnd = i + 1;
        }
        if (sectionEnd == std::string::npos)
        {
            if (!lines.empty() && !lines.back().empty())
                lines.push_back("");
            lines.push_back("[" + section + "]");
            lines.push_back(key + "=" + value);
        }
        else
        {
            // After the section's last key, before blank lines that separate it from the next.
            while (sectionEnd > 0 && lines[sectionEnd - 1].empty())
                sectionEnd--;
            lines.insert(lines.begin() + sectionEnd, key + "=" + value);
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(ini.parent_path(), ec);
    std::filesystem::path tmp = ini;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        for (const std::string& line : lines)
            out << line << "\r\n";
        if (!out)
            return false;
    }
    return MoveFileExW(tmp.c_str(), ini.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

std::filesystem::path SettingsPath()
{
    // SCDA_SETTINGS=<file>: another settings.ini (unattended test runs never touch the user's).
    if (const char* file = getenv("SCDA_SETTINGS"); file && *file)
        return file;
    PWSTR local = nullptr;
    std::filesystem::path p;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
        p = std::filesystem::path(local) / "BlacklistRecomp" / "settings.ini";
    CoTaskMemFree(local);
    return p;
}

std::string SanitizeProfileName(const std::string& name)
{
    std::string out;
    for (char c : name)
        if (c >= 0x20 && c < 0x7F && out.size() < 15)
            out += c;
    while (!out.empty() && out.front() == ' ')
        out.erase(out.begin());
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

std::string ProfileNameSetting()
{
    // Own reader: ForEachSetting lowercases values, the name keeps its case.
    std::ifstream in(SettingsPath());
    std::string line, section, name;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.size() > 2 && line.front() == '[')
        {
            section = Lower(line.substr(1, line.find(']') - 1));
            continue;
        }
        const size_t eq = line.find('=');
        if (section == "profile" && eq != std::string::npos && Lower(line.substr(0, eq)) == "name")
            name = SanitizeProfileName(line.substr(eq + 1));
    }
    return name.empty() ? "Player" : name;
}
