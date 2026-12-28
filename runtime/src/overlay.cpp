#include <display_devices.h>
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>
#include <xinput.h>
#include <imgui.h>
#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>
#include <gpu/d3d11_renderer.h>
#include <gpu/frame_queue.h>
#include <input.h>
#include <keybinds.h>
#include <settings.h>
#include <filesystem>
#include <pad.h>
#include <prompts.h>
#include "interrupts.h"
#include <fov.h>
#include <runtime.h>
#include "overlay.h"
#include "updater.h"
#include <achievements.h>
#include <map>
#include <steam_shortcut.h>
#include <thread>

extern std::string g_gameDir; // fs.cpp
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

namespace {

struct Message
{
    HWND hwnd;
    UINT msg;
    WPARAM wp;
    LPARAM lp;
};

std::atomic<bool> g_open;
std::mutex g_queueMutex;
std::vector<Message> g_queue; // window thread -> render thread (ImGui is single-threaded)

D3D11Renderer* g_renderer;
HWND g_hwnd;
DisplaySettings g_settings; // as shown in the menu and saved to settings.ini
ID3D11Device* g_device;      // the ImGui DX11 backend's (a lost device makes a new one)
bool g_imgui;
int g_openTab = -1; // SCDA_MENU=<0-5>: the menu starts open on that tab (unattended checks)
constexpr int kTabs = 6;
int g_tabStep = 0;  // L1/R1 (LB/RB) pressed in the menu: -1 previous tab, +1 next

// Update notification: shown once, when the check has answered and the player has signed in at the
// main menu (ProfileSignedIn), for kToastSeconds (an available update 3x longer).
constexpr double kToastSeconds = 8.0;
bool g_toastStarted;
std::chrono::steady_clock::time_point g_toastSince;
bool g_padCombo;   // L3+R3 held at the last poll
WORD g_padButtons;  // pad 0 buttons at the last poll
bool g_padConnected;        // pad 0 present at the last poll
XINPUT_GAMEPAD g_padState;  // pad 0 at the last poll: the menu's gamepad navigation
bool g_padArmed;    // the menu may read the pad: every button was released since it opened
bool g_wasOpen;     // the menu was open at the last poll (render thread)

const char* const kModeNames[] = { "Windowed", "Borderless", "Fullscreen" };
const char* const kModeIni[] = { "windowed", "borderless", "fullscreen" };
const char* const kUpscalingLabels[] = { "Off (use Internal resolution)", "Native", "Quality (1.5x)", "Balanced (1.7x)", "Performance (2x)",
                                         "Ultra Performance (3x)" };

float EffectiveScale(const DisplaySettings& s) { return UpscalingScale(s.upscaling, g_renderer->Height(), s.scale); }
int ScaleIndex(float scale) { return int(std::find(std::begin(kScales), std::end(kScales), NearestScale(scale)) - std::begin(kScales)); }
std::string ScaleText(float scale) { char b[16]; snprintf(b, sizeof(b), "%g", scale); return b; }

// Pushes the menu's settings to the renderer (every frame: the window height can change the scale).
void Apply(const DisplaySettings& s)
{
    D3D11Renderer::PostFx fx;
    fx.fxaa = s.antiAliasing == DisplaySettings::AaFxaa;
    fx.smaa = s.antiAliasing == DisplaySettings::AaSmaa;
    fx.upscale = s.upscaling != DisplaySettings::UpOff;
    fx.nis = s.upscaler == DisplaySettings::UpscalerNis;
    fx.sharpness = float(s.sharpening) / 100.0f;
    g_renderer->SetPostFx(fx);
    if (const float scale = EffectiveScale(s); scale != g_renderer->Scale())
        g_renderer->SetScale(scale);
    g_renderer->SetVsync(s.vsync);
    g_renderer->SetAnisotropy(s.anisotropy);
    g_renderer->SetLodBias(s.textureSharpness * -0.5f);
    g_renderer->SetGamma(float(s.gamma) / 100.0f);
    g_renderer->SetUltrawide(s.ultrawide);
    InterruptsSetVblankRate(s.frameRate == 0 ? 1000 : s.frameRate * 2); // the game flips every 2nd vblank
    g_renderer->SetHdr({ s.hdr, float(s.hdrPeakNits), float(s.hdrPaperWhiteNits) });
    SetFovOverride(float(s.fov));
    // Shadow quality sizes render targets: taken once, at start (the menu says so).
    static const DisplaySettings::ShadowQuality shadowAtStart = s.shadowQuality;
    D3D11Renderer::GameFx gfx;
    gfx.bloom = s.bloom;
    gfx.depthOfField = s.depthOfField;
    gfx.haze = s.haze;
    gfx.shadowScaleCap = shadowAtStart == DisplaySettings::ShadowLow ? 1.0f : shadowAtStart == DisplaySettings::ShadowMedium ? 2.0f : 0.0f;
    D3D11Renderer::SetGameFx(gfx);
}

// Writes the keys that changed.
void Save(const DisplaySettings& before, const DisplaySettings& after)
{
    const auto path = SettingsPath();
    auto save = [&](const char* key, const std::string& value) { SaveSetting(path, "Display", key, value); };
    if (before.scale != after.scale)
        save("Scale", ScaleText(after.scale));
    if (before.mode != after.mode)
        save("Mode", kModeIni[after.mode]);
    if (before.vsync != after.vsync)
        save("VSync", after.vsync ? "1" : "0");
    if (before.textureSharpness != after.textureSharpness)
        save("TextureSharpness", std::to_string(after.textureSharpness));
    if (before.anisotropy != after.anisotropy)
        save("Anisotropy", std::to_string(after.anisotropy));
    if (before.fov != after.fov)
        save("FOV", std::to_string(after.fov));
    if (before.frameRate != after.frameRate)
        save("FrameRate", std::to_string(after.frameRate));
    if (before.ultrawide != after.ultrawide)
        save("Ultrawide", after.ultrawide ? "1" : "0");
    if (before.antiAliasing != after.antiAliasing)
        save("AntiAliasing", AntiAliasingName(after.antiAliasing));
    if (before.sharpening != after.sharpening)
        save("Sharpening", std::to_string(after.sharpening));
    if (before.gamma != after.gamma)
        save("Gamma", std::to_string(after.gamma));
    if (before.upscaling != after.upscaling)
        save("Upscaling", UpscalingName(after.upscaling));
    if (before.upscaler != after.upscaler)
        save("Upscaler", after.upscaler == DisplaySettings::UpscalerNis ? "NIS" : "Lanczos");
    if (before.hdr != after.hdr)
        save("HDR", after.hdr ? "1" : "0");
    if (before.hdrPeakNits != after.hdrPeakNits)
        save("HDRPeak", std::to_string(after.hdrPeakNits));
    if (before.hdrPaperWhiteNits != after.hdrPaperWhiteNits)
        save("HDRPaperWhite", std::to_string(after.hdrPaperWhiteNits));
    if (before.bloom != after.bloom)
        save("Bloom", std::to_string(after.bloom));
    if (before.depthOfField != after.depthOfField)
        save("DepthOfField", after.depthOfField ? "1" : "0");
    if (before.haze != after.haze)
        save("Haze", after.haze ? "1" : "0");
    if (before.shadowQuality != after.shadowQuality)
        save("ShadowQuality", after.shadowQuality == DisplaySettings::ShadowLow ? "Low" : after.shadowQuality == DisplaySettings::ShadowMedium ? "Medium" : "High");
    if (before.gpu != after.gpu)
        save("GPU", after.gpu.empty() ? "Auto" : after.gpu);
    if (before.monitor != after.monitor)
        save("Monitor", after.monitor.empty() ? "Primary" : after.monitor);
}

std::string Resolution(float scale) { return std::to_string(uint32_t(1280 * scale)) + "x" + std::to_string(uint32_t(720 * scale)); }

void Hint(const char* text)
{
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip())
    {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void DisplayTab(DisplaySettings& s)
{
    int mode = s.mode;
    if (ImGui::Combo("Window mode", &mode, kModeNames, 3))
        s.mode = DisplaySettings::Mode(mode);
    Hint("Applies the next time the game starts.");
    // GPU and monitor: listed once (devices rarely change while playing); both apply on the next start.
    static const std::vector<GpuInfo> gpus = ListGpus();
    static const std::vector<MonitorEntry> monitors = ListMonitors();
    {
        std::string current = "Auto (fastest)";
        for (const GpuInfo& g : gpus)
            if (SameDeviceName(g.name, s.gpu))
                current = g.name;
        if (ImGui::BeginCombo("Graphics card", current.c_str()))
        {
            if (ImGui::Selectable("Auto (fastest)", s.gpu.empty()))
                s.gpu.clear();
            for (const GpuInfo& g : gpus)
            {
                const std::string label = g.name + " (" + std::to_string(g.videoMB / 1024) + " GB)";
                if (ImGui::Selectable(label.c_str(), SameDeviceName(g.name, s.gpu)))
                    s.gpu = g.name;
            }
            ImGui::EndCombo();
        }
        Hint("The graphics card that renders the game. Auto picks the fastest one. Applies the next time the game starts.");
    }
    {
        std::string current = "Primary";
        for (const MonitorEntry& m : monitors)
            if (SameDeviceName(m.device, s.monitor))
                current = MonitorLabel(m);
        if (ImGui::BeginCombo("Monitor", current.c_str()))
        {
            if (ImGui::Selectable("Primary", s.monitor.empty()))
                s.monitor.clear();
            for (const MonitorEntry& m : monitors)
                if (ImGui::Selectable(MonitorLabel(m).c_str(), SameDeviceName(m.device, s.monitor)))
                    s.monitor = m.device;
            ImGui::EndCombo();
        }
        Hint("Where the game opens: windowed is centred on it, borderless and fullscreen cover it. Best on a monitor "
             "plugged into the graphics card above. Applies the next time the game starts.");
    }
    ImGui::Checkbox("VSync", &s.vsync);
    ImGui::BeginDisabled(s.upscaling != DisplaySettings::UpOff);
    int scale = ScaleIndex(s.scale);
    const std::string label = "x" + ScaleText(s.scale) + "  " + Resolution(s.scale);
    if (ImGui::SliderInt("Internal resolution", &scale, 0, int(std::size(kScales)) - 1, label.c_str()))
        s.scale = kScales[scale];
    ImGui::EndDisabled();
    Hint("Renders at 1280x720 times this and filters down to the window (supersampling). "
         "Scale 2 holds 30 fps on the heaviest map. Graphics > Upscaling picks it from the window size instead.");
    static const int levels[] = { 1, 2, 4, 8, 16 };
    int level = 0;
    while (level < 4 && levels[level] < int(s.anisotropy))
        level++;
    const char* const names[] = { "Off", "2x", "4x", "8x", "16x" };
    if (ImGui::Combo("Anisotropic filtering", &level, names, 5))
        s.anisotropy = uint32_t(levels[level]);
    int sharp = int(s.textureSharpness);
    const char* const sharpNames[] = { "Default", "Sharp (-0.5)", "Sharper (-1.0)" };
    if (ImGui::Combo("Texture sharpness", &sharp, sharpNames, 3))
        s.textureSharpness = uint32_t(sharp);
    Hint("Picks more detailed texture mip levels at a distance (mip LOD bias). Sharper can shimmer on fine patterns; "
         "higher internal resolutions already sharpen textures.");
    int fov = int(s.fov);
    if (ImGui::SliderInt("Field of view", &fov, 60, 110, fov == 75 ? "%d (default)" : "%d"))
        s.fov = uint32_t(fov);
    Hint("Horizontal field of view of the player camera in degrees; 75 is the game's own. Aiming and zoomed views keep their own value.");
    ImGui::Checkbox("Ultrawide", &s.ultrawide);
    Hint("In a window wider than 16:9, shows more of the scene at the sides instead of black bars. "
         "The HUD and menus are stretched to the window.");
    static const uint32_t rateValues[] = { 30, 60, 120, 144, 240, 0 };
    const char* const rates[] = { "30 (console)", "60", "120 (experimental)", "144 (experimental)", "240 (experimental)", "Unlimited (experimental)" };
    int rate = 0;
    for (int i = 0; i < 6; i++)
        if (rateValues[i] == s.frameRate)
            rate = i;
    if (ImGui::Combo("Frame rate cap", &rate, rates, 6))
        s.frameRate = rateValues[rate];
    Hint("Raises the game's 30 fps cap. Game speed is unchanged (the game runs on wall time). Needs a fast CPU and GPU; "
         "heavy scenes run below the cap. Above 60 is EXPERIMENTAL: the PC version's physics and game logic misbehave "
         "above 60; go back to 60 if something acts strange.");
    const bool hdrDisplay = g_renderer->HdrDisplay();
    ImGui::BeginDisabled(!hdrDisplay && !s.hdr);
    ImGui::Checkbox("HDR output", &s.hdr);
    ImGui::EndDisabled();
    Hint(hdrDisplay ? "Sends an HDR image to this display. The game's picture sits at the paper white level and its bright "
                      "highlights are stretched toward the peak level. Set the peak to your display's maximum brightness."
                    : "Your display is not in HDR mode. Turn on \"Use HDR\" in Windows display settings, then restart the game.");
    if (s.hdr)
    {
        int peak = int(s.hdrPeakNits), white = int(s.hdrPaperWhiteNits);
        if (ImGui::SliderInt("HDR peak brightness", &peak, 100, 10000, "%d nits", ImGuiSliderFlags_Logarithmic))
            s.hdrPeakNits = uint32_t(std::clamp(peak, 100, 10000));
        Hint("Brightest highlight the game may reach. Set it to your display's peak; set it equal to paper white for no highlight boost.");
        if (ImGui::SliderInt("HDR paper white", &white, 80, 500, "%d nits"))
            s.hdrPaperWhiteNits = uint32_t(std::clamp(white, 80, 500));
        Hint("Brightness of the game's normal white, menus and HUD. 200 is a good start; raise it in a bright room.");
    }
    // [General] Language (X_LANGUAGE id), saved at once, read at startup (GameLanguage).
    static const std::vector<uint32_t> languages = GameLanguagesOnDisc(g_gameDir);
    static uint32_t language = ChosenGameLanguage();
    if (ImGui::BeginCombo("Language", language ? GameLanguageName(language) : "Set in the game"))
    {
        if (ImGui::Selectable("Set in the game", !language))
            language = 0, SaveSetting(SettingsPath(), "General", "Language", "Auto");
        for (uint32_t id : languages)
            if (ImGui::Selectable(GameLanguageName(id), id == language))
                SaveSetting(SettingsPath(), "General", "Language", GameLanguageName(language = id));
        ImGui::EndCombo();
    }
    Hint("Menu, subtitle and voice language. Applies the next time the game starts. "
         "Lists the languages on your discs; voices stay English where the disc has none. "
         "A language picked here wins over the game's own language menu.");
    // Profile name ([Profile] Name), saved when the field is left; the game reads it at sign-in.
    static char profileName[16] = {};
    static bool profileLoaded = false;
    if (!profileLoaded)
    {
        profileLoaded = true;
        snprintf(profileName, sizeof(profileName), "%s", ProfileNameSetting().c_str());
    }
    ImGui::InputTextWithHint("Profile name", "Player", profileName, sizeof(profileName));
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        const std::string n = SanitizeProfileName(profileName);
        snprintf(profileName, sizeof(profileName), "%s", n.empty() ? "Player" : n.c_str());
        SaveSetting(SettingsPath(), "Profile", "Name", n);
    }
    Hint("Your profile name (up to 15 letters, numbers and symbols). Empty: \"Player\". Applies the next time the game starts.");
}

void Preset(DisplaySettings& s, int level)
{
    // Low..High pick the internal resolution from the window; Ultra supersamples one step above Native.
    static const DisplaySettings::Upscaling up[] = { DisplaySettings::UpPerformance, DisplaySettings::UpQuality, DisplaySettings::UpNative,
                                                     DisplaySettings::UpOff };
    static const uint32_t aniso[] = { 1, 4, 16, 16 }, sharpen[] = { 0, 20, 20, 30 };
    s.upscaling = up[level];
    s.antiAliasing = level == 0 ? DisplaySettings::AaOff : DisplaySettings::AaFxaa;
    s.anisotropy = aniso[level];
    s.sharpening = sharpen[level];
    // Effects: Low drops the costly ones (shadow map resolution, haze); the rest keep the console look.
    s.shadowQuality = level == 0 ? DisplaySettings::ShadowLow : level == 1 ? DisplaySettings::ShadowMedium : DisplaySettings::ShadowHigh;
    s.haze = level > 0;
    if (level == 3)
        s.scale = kScales[std::min<int>(int(std::size(kScales)) - 1, ScaleIndex(UpscalingScale(DisplaySettings::UpNative, g_renderer->Height(), 1)) + 1)];
}

void GraphicsTab(DisplaySettings& s)
{
    ImGui::TextUnformatted("Presets");
    const char* const presets[] = { "Low", "Medium", "High", "Ultra" };
    for (int i = 0; i < 4; i++)
    {
        if (i)
            ImGui::SameLine();
        if (ImGui::Button(presets[i], ImVec2(ImGui::GetFontSize() * 6.0f, 0)))
            Preset(s, i);
    }
    Hint("Ultra supersamples above the window resolution: the heaviest setting, not measured on every map.");
    ImGui::Separator();
    int aa = s.antiAliasing;
    const char* const aaNames[] = { "Off", "FXAA", "SMAA" };
    if (ImGui::Combo("Anti-aliasing", &aa, aaNames, 3))
        s.antiAliasing = DisplaySettings::AntiAliasing(aa);
    Hint("FXAA and SMAA smooth edges after the frame is drawn, at the internal resolution; SMAA keeps text and "
         "fine detail sharper. The game's own 4x MSAA "
         "is always on; higher internal resolutions add supersampling.");
    ImGui::TextDisabled("MSAA: 4x (the game's own, always on)");
    int sharpen = int(s.sharpening);
    if (ImGui::SliderInt("Image sharpening", &sharpen, 0, 100, "%d%%"))
        s.sharpening = uint32_t(sharpen);
    Hint("Contrast-adaptive sharpening (AMD CAS) on the final image.");
    int gamma = int(s.gamma);
    if (ImGui::SliderInt("Brightness (gamma)", &gamma, 50, 150, "%d%%"))
        s.gamma = uint32_t(gamma);
    Hint("Display gamma on top of the game's own brightness setting. 100% = unchanged; higher lifts dark areas, black stays black.");
    int up = s.upscaling;
    if (ImGui::Combo("Upscaling", &up, kUpscalingLabels, 6))
        s.upscaling = DisplaySettings::Upscaling(up);
    Hint("FSR 1-style: picks the internal resolution from the window height divided by the mode's ratio "
         "(nearest of 720, 1080, 1440, 2160, 2880 rows), then upscales with a Lanczos filter, or filters down when it is larger. The menu stays sharp.");
    int filter = int(s.upscaler);
    const char* const filters[] = { "Lanczos", "NVIDIA Image Scaling (NIS)" };
    if (ImGui::Combo("Upscaler", &filter, filters, 2))
        s.upscaler = DisplaySettings::Upscaler(filter);
    Hint("The filter that scales the picture up to the window when Upscaling is on. NIS (NVIDIA Image Scaling, works on "
         "any GPU) sharpens while it scales (strength: Sharpening, else a light default); it covers up to 2x, larger "
         "steps use Lanczos.");
    ImGui::SeparatorText("Effects");
    int shadows = int(s.shadowQuality);
    const char* const shadowNames[] = { "Low (console)", "Medium (up to 2x)", "High (internal resolution)" };
    if (ImGui::Combo("Shadow quality", &shadows, shadowNames, 3))
        s.shadowQuality = DisplaySettings::ShadowQuality(shadows);
    Hint("Resolution of the sun and spotlight shadow map. Low is the console's 880x880 and the fastest; High follows the "
         "internal resolution (sharpest shadow edges, the most GPU memory). Applies the next time the game starts.");
    int bloom = int(s.bloom);
    if (ImGui::SliderInt("Bloom", &bloom, 0, 200, bloom == 100 ? "%d%% (console)" : "%d%%"))
        s.bloom = uint32_t(bloom);
    Hint("The soft glow around lights and bright areas. 0% turns it off (a crisper picture), 100% is the console.");
    ImGui::Checkbox("Depth of field", &s.depthOfField);
    Hint("The background blur in cutscenes and close-ups. Off keeps everything sharp.");
    ImGui::Checkbox("Atmospheric haze", &s.haze);
    Hint("The fog and haze layer over distant scenery. Off gives clearer, darker distances and saves a full-screen pass.");
    ImGui::TextDisabled("Level of detail and motion blur: decided by the game itself, not adjustable here.");
    const float scale = EffectiveScale(s);
    const uint32_t w = g_renderer->Width(), h = g_renderer->Height();
    const char* how = 720 * scale > h ? "filtered down" : 720 * scale < h ? (s.upscaling != DisplaySettings::UpOff ? "Lanczos upscale" : "bilinear") : "1:1";
    ImGui::Text("Internal %s  ->  Output %ux%u  (%s)", Resolution(scale).c_str(), w, h, how);
}

// Controls tab: button prompts, mouse, keyboard bindings and controller remapping ([Input], [Keyboard],
// [Controller]; applied live).
std::atomic<int> g_capture{ -1 }; // control waiting for a key (Esc then binds, it does not close the menu)

// Pad controls with what they do in Blacklist's default single-player layout.
struct ControlRow
{
    Control c;
    const char* label;
};
const ControlRow kPadRows[] = {
    { Control::A, "A: use / sprint (hold)" }, { Control::B, "B: cover" }, { Control::X, "X: hand to hand" },
    { Control::Y, "Y: execute" }, { Control::LT, "LT: aim" }, { Control::RT, "RT: shoot" },
    { Control::LB, "LB: use gadget" }, { Control::RB, "RB: mark / unmark" }, { Control::LS, "L3: crouch" },
    { Control::RS, "R3: reload" }, { Control::DpadUp, "D-pad up: goggles" }, { Control::DpadDown, "D-pad down: alternate weapon" },
    { Control::DpadLeft, "D-pad left: special weapon" }, { Control::DpadRight, "D-pad right: pistol" },
    { Control::Back, "Back: attract" }, { Control::Start, "Start: pause" },
};

const char* PadLabel(Control c)
{
    for (const auto& r : kPadRows)
        if (r.c == c)
            return r.label;
    return "None";
}

void ControlsTab()
{
    const std::filesystem::path ini = SettingsPath();
    InputSettings in = CurrentInputSettings();
    const char* const prompts[] = { "Auto (last device used)", "Xbox", "PlayStation", "Keyboard and mouse" };
    const char* const promptValues[] = { "Auto", "Xbox", "PlayStation", "Keyboard" };
    int prompt = int(ParsePromptSetting(in.buttonPrompts.c_str()));
    if (ImGui::Combo("Button prompts", &prompt, prompts, 4))
        SaveSetting(ini, "Input", "ButtonPrompts", promptValues[prompt]), InputSettingsChanged();
    bool look = in.mouseLook;
    if (ImGui::Checkbox("Mouse look", &look))
        SaveSetting(ini, "Input", "MouseLook", look ? "1" : "0"), InputSettingsChanged();
    Hint("The mouse moves the camera (right stick).");
    float sens = in.mouseSensitivity;
    static float dragging = -1; // saved when the slider is released, not every drag frame
    if (dragging >= 0)
        sens = dragging;
    if (ImGui::SliderFloat("Mouse sensitivity", &sens, 0.1f, 5.0f, "%.2f"))
        dragging = sens;
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        dragging = -1;
        char v[16];
        snprintf(v, sizeof(v), "%.2f", sens);
        SaveSetting(ini, "Input", "MouseSensitivity", v), InputSettingsChanged();
    }
    static const int kDpis[] = { 400, 800, 1000, 1200, 1600, 2400, 3200, 6400 };
    char dpiLabel[32];
    snprintf(dpiLabel, sizeof(dpiLabel), "%u", in.mouseDpi);
    if (ImGui::BeginCombo("Mouse DPI", dpiLabel))
    {
        for (const int d : kDpis)
        {
            char v[16];
            snprintf(v, sizeof(v), "%d", d);
            if (ImGui::Selectable(v, uint32_t(d) == in.mouseDpi))
                SaveSetting(ini, "Input", "MouseDPI", v), InputSettingsChanged();
        }
        ImGui::EndCombo();
    }
    Hint("Your mouse's DPI (see its software). Sensitivity then feels the same on any mouse. Other values: [Input] MouseDPI in the settings file.");
    bool invert = in.mouseInvertY;
    if (ImGui::Checkbox("Invert mouse Y", &invert))
        SaveSetting(ini, "Input", "MouseInvertY", invert ? "1" : "0"), InputSettingsChanged();
    bool direct = in.mouseDirect;
    if (ImGui::Checkbox("Raw mouse aim", &direct))
        SaveSetting(ini, "Input", "MouseDirect", direct ? "1" : "0"), InputSettingsChanged();
    Hint("On: the mouse turns the camera directly, like a PC shooter: no top turn speed, fast flicks turn as far as "
         "you move. Off: the mouse acts as the right stick.");
    bool linear = in.mouseLinear;
    if (ImGui::Checkbox("Linear mouse aim", &linear))
        SaveSetting(ini, "Input", "MouseLinear", linear ? "1" : "0"), InputSettingsChanged();
    Hint("On: the camera turns in proportion to how far you move the mouse (no console response curve, so slow "
         "aiming is no longer sluggish). The game still limits the top turn speed.");
    bool stick = in.stickLinear;
    if (ImGui::Checkbox("Linear stick turning", &stick))
        SaveSetting(ini, "Input", "StickLinear", stick ? "1" : "0"), InputSettingsChanged();
    Hint("On: with a controller the camera turns in proportion to the right stick and without the console's slow "
         "start. Off: the console feel.");

    ImGui::SeparatorText("Split screen");
    for (int seat = 0; seat < 2; seat++)
        ImGui::Text("Player %d: %s", seat + 1, SeatDescription(seat).c_str());
    bool split = in.splitKeyboards;
    if (ImGui::Checkbox("Each keyboard is its own player", &split))
    {
        SaveSetting(ini, "Input", "SplitKeyboards", split ? "1" : "0"), InputSettingsChanged();
        SeatsReset();
    }
    Hint("Off: the keyboard and mouse are player 1's, with the first controller used; a second controller is player 2. "
         "On: every keyboard is a player like a controller (two keyboards and two mice, or keyboard against "
         "controller). The first device used is player 1, the next player 2; a mouse joins the keyboard that was "
         "pressed last.");
    if (ImGui::Button("Reset players"))
        SeatsReset();
    ImGui::SameLine();
    if (ImGui::Button("Swap players 1 and 2"))
        SeatsSwap();
    Hint("Reset: close this menu, then player 1 presses a key or button first.");

    ImGui::SeparatorText("Keyboard and mouse");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Click a key, then press the new key or mouse button (6 s). Right-click: clear.");
    ImGui::PopStyleColor();
    static const ControlRow kKeyRows[] = {
        { Control::MoveUp, "Move forward" }, { Control::MoveDown, "Move back" }, { Control::MoveLeft, "Move left" },
        { Control::MoveRight, "Move right" }, { Control::Walk, "Walk (toggle)" },
        { Control::LookUp, "Look up" }, { Control::LookDown, "Look down" }, { Control::LookLeft, "Look left" },
        { Control::LookRight, "Look right" },
    };
    const KeyBindings keys = CurrentKeyBindings();
    static ULONGLONG captureAt = 0;
    static bool armed = false; // the click that started the capture is released
    const int capture = g_capture.load();
    if (capture >= 0)
    {
        bool anyDown = false;
        for (int vk = 1; vk < 0xFF; vk++)
            anyDown |= (GetAsyncKeyState(vk) & 0x8000) != 0;
        if (!armed)
            armed = !anyDown;
        else
            for (int vk = 1; vk < 0xFF; vk++)
            {
                // The generic Shift/Ctrl/Alt codes also report the left/right ones: bind the specific key.
                if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_F1 || !(GetAsyncKeyState(vk) & 0x8000))
                    continue;
                SaveKeyBinding(Control(capture), { vk });
                g_capture = -1;
                break;
            }
        if (g_capture.load() >= 0 && GetTickCount64() - captureAt > 6000)
            g_capture = -1; // nothing pressed: unchanged
    }
    auto keyRow = [&](Control c, const char* label)
    {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(label);
        ImGui::TableNextColumn();
        std::string text;
        for (const int k : keys[c])
            text += (text.empty() ? "" : ", ") + KeyName(k);
        if (g_capture.load() == int(c))
            text = "press a key...";
        else if (text.empty())
            text = "(none)";
        ImGui::PushID(int(c));
        // Mouse click only: Enter/Space (nav activate) are bindable keys and would restart the capture.
        ImGui::Button(text.c_str(), ImVec2(-FLT_MIN, 0));
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && g_capture.load() < 0)
            g_capture = int(c), captureAt = GetTickCount64(), armed = false;
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
            SaveKeyBinding(c, {});
        ImGui::PopID();
    };
    if (ImGui::BeginTable("keys", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
    {
        for (const auto& r : kKeyRows)
            keyRow(r.c, r.label);
        for (const auto& r : kPadRows)
        {
            char label[64];
            snprintf(label, sizeof(label), "%s", r.label);
            keyRow(r.c, label);
        }
        ImGui::EndTable();
    }
    if (ImGui::Button("Reset keys to defaults"))
    {
        const KeyBindings d = DefaultKeyBindings();
        for (size_t c = 0; c < size_t(Control::Count); c++)
            SaveKeyBinding(Control(c), d.keys[c]);
    }
    Hint("The mouse wheel (WheelUp / WheelDown) can be bound in settings.ini, [Keyboard] section.");

    ImGui::SeparatorText("Controller");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("Each button of your controller can press another one, or none.");
    ImGui::PopStyleColor();
    const PadRemap remap = CurrentPadRemap();
    bool swap = remap.swapSticks;
    if (ImGui::Checkbox("Swap sticks", &swap))
        SaveSwapSticks(swap);
    if (ImGui::BeginTable("pad", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
    {
        for (const auto& r : kPadRows)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(r.label);
            ImGui::TableNextColumn();
            ImGui::PushID(100 + int(r.c));
            ImGui::SetNextItemWidth(-FLT_MIN);
            const Control to = remap.to[size_t(r.c)];
            if (ImGui::BeginCombo("##to", PadLabel(to)))
            {
                for (const auto& t : kPadRows)
                    if (ImGui::Selectable(t.label, t.c == to))
                        SavePadRemap(r.c, t.c);
                if (ImGui::Selectable("None", size_t(to) >= kPadButtons))
                    SavePadRemap(r.c, Control::Count);
                ImGui::EndCombo();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (ImGui::Button("Reset controller to defaults"))
    {
        for (const auto& r : kPadRows)
            SavePadRemap(r.c, r.c);
        SaveSwapSticks(false);
    }
}

void AudioTab()
{
    static int volume = -1; // percent; read once, then follows the slider
    if (volume < 0)
        volume = int(AudioVolumeSetting());
    if (ImGui::SliderInt("Master volume", &volume, 0, 100, "%d%%"))
        AudioSetVolume(volume / 100.0f);
    if (ImGui::IsItemDeactivatedAfterEdit())
        SaveSetting(SettingsPath(), "Audio", "Volume", std::to_string(volume));
    Hint("The whole game's sound, on top of the game's own Music / Effects / Voice sliders.");
}

// "Add to Steam" (steam_shortcut.h): a non-Steam shortcut to this install. Runs on its own thread: Steam is closed
// first (up to 30 s) and started again.
void SteamSection()
{
    static std::atomic<bool> adding{ false };
    static std::mutex lock;
    static std::string result;
    ImGui::SeparatorText("Steam");
    ImGui::TextWrapped("Adds the game to your Steam library (Big Picture, Steam Input, launching from Steam). "
                       "Steam closes and reopens if it is running.");
    ImGui::BeginDisabled(adding);
    if (ImGui::Button(adding ? "Adding..." : "Add to Steam"))
    {
        adding = true;
        std::thread([]
        {
            wchar_t self[MAX_PATH];
            GetModuleFileNameW(nullptr, self, MAX_PATH);
            const std::string msg = steamsc::AddBlacklist(std::filesystem::path(self).parent_path());
            RuntimeLog("[steam] %s\n", msg.c_str());
            std::lock_guard g(lock);
            result = msg;
            adding = false;
        }).detach();
    }
    ImGui::EndDisabled();
    std::lock_guard g(lock);
    if (!result.empty())
        ImGui::TextDisabled("%s", result.c_str());
}

void UpdateTab()
{
    const updater::Status st = updater::Get();
    ImGui::Text("Installed version: %s", updater::CurrentVersion());
    if (updater::ManagedByRecompLauncher())
    {
        ImGui::TextWrapped("Installed through RecompLauncher: it keeps the game up to date.");
        return;
    }
    using S = updater::State;
    switch (st.state)
    {
    case S::Idle: ImGui::TextUnformatted("Latest release: not checked"); break;
    case S::Checking: ImGui::TextUnformatted("Latest release: checking..."); break;
    case S::UpToDate: ImGui::Text("Latest release: %s. You are up to date.", st.latest.c_str()); break;
    case S::Available:
        ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "Update available: %s%s%s", st.latest.c_str(), st.title.empty() ? "" : " - ",
                           st.title.c_str());
        break;
    case S::NoReleases: ImGui::TextUnformatted("Latest release: none published yet."); break;
    case S::Failed: ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "Update failed: %s", st.error.c_str()); break;
    case S::Downloading:
        if (st.total)
            ImGui::Text("Downloading %s: %.1f of %.1f MB", st.latest.c_str(), st.done / 1048576.0, st.total / 1048576.0);
        else
            ImGui::Text("Downloading %s: %.1f MB", st.latest.c_str(), st.done / 1048576.0);
        break;
    case S::Installing: ImGui::TextUnformatted("Installing: the game closes and starts again."); break;
    }
    if (st.state == S::Available && !st.notes.empty())
    {
        ImGui::Spacing();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
        ImGui::TextUnformatted(st.notes.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::Spacing();
    const bool busy = st.state == S::Checking || st.state == S::Downloading || st.state == S::Installing;
    ImGui::BeginDisabled(busy);
    if (st.state == S::Available && !st.assetUrl.empty())
    {
        if (ImGui::Button("Download and install"))
            updater::Install();
        ImGui::SameLine();
    }
    if (ImGui::Button("Check for updates"))
        updater::Check();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Open the releases page"))
        updater::OpenReleasePage();
    ImGui::Spacing();
    if (st.state == S::Available && !st.assetUrl.empty())
        ImGui::TextDisabled("Installing closes the game: save first. Game data, settings and saves stay.");
    ImGui::TextDisabled("Releases: %s", updater::ReleasePageUrl().c_str());
    ImGui::Spacing();
    ImGui::Separator();
    // [Launcher] SkipLauncher in settings.ini: the launcher reads it at start (tools/launcher/main.cpp).
    static int skip = -1;
    if (skip < 0)
        skip = GetPrivateProfileIntW(L"Launcher", L"SkipLauncher", 0, SettingsPath().c_str()) ? 1 : 0;
    bool on = skip != 0;
    if (ImGui::Checkbox("Skip the launcher (start the game directly)", &on))
    {
        skip = on ? 1 : 0;
        SaveSetting(SettingsPath(), "Launcher", "SkipLauncher", on ? "1" : "0");
    }
    Hint("The launcher opens the game at once. Hold Shift while starting it to see the launcher anyway.");
}

// Achievement icons (XDBF PNGs) as ImGui textures, per device (a new device drops them).
std::map<uint32_t, ID3D11ShaderResourceView*> g_icons;

void DropIcons()
{
    for (auto& [id, srv] : g_icons)
        if (srv)
            srv->Release();
    g_icons.clear();
}

ImTextureID Icon(uint32_t imageId)
{
    auto [it, added] = g_icons.try_emplace(imageId, nullptr);
    if (added && g_device)
    {
        uint32_t w = 0, h = 0;
        const std::vector<uint32_t> rgba = DecodePngRgba(AchievementImage(imageId), w, h);
        if (!rgba.empty())
        {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = w, desc.Height = h, desc.MipLevels = 1, desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{ rgba.data(), w * 4, 0 };
            ID3D11Texture2D* tex = nullptr;
            if (SUCCEEDED(g_device->CreateTexture2D(&desc, &init, &tex)))
            {
                g_device->CreateShaderResourceView(tex, nullptr, &it->second);
                tex->Release();
            }
        }
    }
    return (ImTextureID)it->second;
}

// Unlock toast: top centre (the game draws its prompts along the bottom), one at a time, kAchievementSeconds each.
constexpr double kAchievementSeconds = 6.0;
Achievement g_achToast;
bool g_achShowing;
std::chrono::steady_clock::time_point g_achSince;

bool AchievementToastActive()
{
    if (g_achShowing &&
        std::chrono::duration<double>(std::chrono::steady_clock::now() - g_achSince).count() > kAchievementSeconds)
        g_achShowing = false;
    if (!g_achShowing && AchievementsPopToast(g_achToast))
    {
        g_achShowing = true;
        g_achSince = std::chrono::steady_clock::now();
    }
    return g_achShowing;
}

void AchievementToast()
{
    if (!AchievementToastActive())
        return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + em * 1.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.85f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##achievement toast", nullptr, flags))
    {
        if (ImTextureID icon = Icon(g_achToast.imageId))
        {
            ImGui::Image(icon, ImVec2(em * 2.6f, em * 2.6f));
            ImGui::SameLine();
        }
        ImGui::BeginGroup();
        ImGui::TextColored(ImVec4(0.55f, 0.95f, 0.55f, 1.0f), "Achievement unlocked");
        ImGui::Text("%uG - %s", g_achToast.gamerscore, g_achToast.name.c_str());
        ImGui::EndGroup();
    }
    ImGui::End();
}

void AchievementsTab()
{
    std::vector<Achievement> list = AchievementsList();
    std::stable_partition(list.begin(), list.end(), [](const Achievement& a) { return a.unlockedAt != 0; }); // unlocked first
    if (list.empty())
    {
        ImGui::TextDisabled("No achievement data (the game has not started yet).");
        return;
    }
    // Multiplayer-only ones last (never reachable here).
    std::stable_partition(list.begin(), list.end(), [](const Achievement& a) { return !a.multiplayer; });
    uint32_t got = 0, count = 0, score = 0, total = 0;
    for (const Achievement& a : list)
    {
        if (a.multiplayer)
            continue;
        count++, total += a.gamerscore;
        if (a.unlockedAt)
            got++, score += a.gamerscore;
    }
    ImGui::Text("%u / %u unlocked, %u / %u G", got, count, score, total);
    ImGui::TextDisabled("Kept on this PC only.");
    const float em = ImGui::GetFontSize();
    if (ImGui::BeginChild("achievements", ImVec2(0.0f, 0.0f), ImGuiChildFlags_NavFlattened))
    {
        bool mpHeader = false;
        for (const Achievement& a : list)
        {
            if (a.multiplayer && !mpHeader)
            {
                mpHeader = true;
                ImGui::Separator();
                ImGui::TextDisabled("Multiplayer (not in this recomp)");
            }
            ImGui::PushID(a.id);
            const ImVec4 tint = a.unlockedAt ? ImVec4(1, 1, 1, 1) : ImVec4(0.35f, 0.35f, 0.35f, 1);
            if (ImTextureID icon = Icon(a.imageId))
                ImGui::ImageWithBg(icon, ImVec2(em * 2.2f, em * 2.2f), ImVec2(0, 0), ImVec2(1, 1), ImVec4(0, 0, 0, 0), tint);
            else
                ImGui::Dummy(ImVec2(em * 2.2f, em * 2.2f));
            ImGui::SameLine();
            ImGui::BeginGroup();
            // Secret ones (no "how to" text) stay hidden until unlocked.
            const bool secret = a.howTo.empty() && !a.unlockedAt;
            if (a.unlockedAt)
                ImGui::Text("%s  (%uG)", a.name.c_str(), a.gamerscore);
            else
                ImGui::TextDisabled("%s  (%uG)", secret ? "Secret achievement" : a.name.c_str(), a.gamerscore);
            ImGui::TextDisabled("%s", a.unlockedAt ? a.description.c_str() : secret ? "Keep playing to unlock." : a.howTo.c_str());
            ImGui::EndGroup();
            // A focusable row so the pad can scroll the list.
            ImGui::Selectable("##row", false, ImGuiSelectableFlags_None, ImVec2(0.0f, 1.0f));
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

void Menu()
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(em * 56.0f, vp->WorkSize.x * 0.95f), std::min(em * 40.0f, vp->WorkSize.y * 0.92f)), ImGuiCond_Always);
    if (ImGui::Begin("Extra Settings - Splinter Cell: Blacklist Recomp", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse))
    {
        const DisplaySettings before = g_settings;
        // Previous/next tab: L1/R1 (LB/RB) on a pad, Q/E on the keyboard.
        static int current = 0;
        if (g_capture.load() < 0 && ImGui::IsKeyPressed(ImGuiKey_Q, false))
            g_tabStep = -1;
        if (g_capture.load() < 0 && ImGui::IsKeyPressed(ImGuiKey_E, false))
            g_tabStep = 1;
        if (g_tabStep && g_openTab < 0)
            g_openTab = (current + g_tabStep + kTabs) % kTabs;
        g_tabStep = 0;
        // Widgets leave room for the longest label and its (?) on the right.
        ImGui::PushItemWidth(-em * 19.0f);
        if (ImGui::BeginTabBar("tabs"))
        {
            auto tab = [](int i) { return g_openTab == i ? ImGuiTabItemFlags_SetSelected : 0; };
            // Each tab scrolls in the space above the footer, text wrapped at its edge: nothing runs under the
            // footer or off the window (the Update tab's long lines did, 2026-12-03 test play).
            auto body = [&](const char* name, int i, auto&& draw)
            {
                if (!ImGui::BeginTabItem(name, nullptr, tab(i)))
                    return false;
                current = i;
                ImGui::BeginChild("body", ImVec2(0, -ImGui::GetTextLineHeightWithSpacing() * 2.6f), ImGuiChildFlags_NavFlattened);
                ImGui::PushTextWrapPos(0.0f);
                draw();
                ImGui::PopTextWrapPos();
                ImGui::EndChild();
                ImGui::EndTabItem();
                return true;
            };
            body("Display", 0, [] { DisplayTab(g_settings); });
            body("Graphics", 1, [] { GraphicsTab(g_settings); });
            if (!body("Controls", 2, [] { ControlsTab(); }) && current == 2)
                g_capture = -1; // left the Controls tab
            body("Audio", 3, [] { AudioTab(); });
            body("Achievements", 4, [] { AchievementsTab(); });
            body("Update", 5, [] { UpdateTab(); SteamSection(); });
            ImGui::EndTabBar();
            g_openTab = -1;
        }
        ImGui::PopItemWidth();
        Save(before, g_settings);
        // Footer: the controls of the device in use (prompts.h), two short lines.
        const PromptStyle style = CurrentPromptStyle();
        const bool ps = style == PromptStyle::PS4 || style == PromptStyle::PS5;
        const char* tabs = style == PromptStyle::Keyboard ? "Q / E" : ps ? "L1 / R1" : "LB / RB";
        const char* close = style == PromptStyle::Keyboard ? "F1 / Esc" : ps ? "OPTIONS / L3+R3" : "Start / L3+R3";
        ImGui::SetCursorPosY(ImGui::GetWindowHeight() - ImGui::GetStyle().WindowPadding.y - ImGui::GetTextLineHeightWithSpacing() * 2.0f -
                             ImGui::GetStyle().ItemSpacing.y * 2.0f);
        ImGui::Separator();
        ImGui::TextDisabled("Switch tabs: %s    Close: %s", tabs, close);
        ImGui::TextDisabled("Changes save at once.");
    }
    ImGui::End();
}

// Full-screen page (OverlayRequestOpen(true): the pause menu's RECOMP SETTINGS), drawn like the game's own pause
// screens: dark grid backdrop, big mint title, category rows on the left (selected: teal bar, mint text), the
// settings panel on the right, button prompts at the bottom. Colors sampled from the pause screen (2026-12-04).
std::atomic<bool> g_page;
ImFont* g_pageTitle; // Bahnschrift (Windows 10+), the closest system font to the game's; null: default font
ImFont* g_pageBody;
float g_fontScale = 1.0f; // io.FontGlobalScale for the default font (the page fonts are loaded at full size)

ImU32 Rgb(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }

void LoadPageFonts(float scale)
{
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->AddFontDefault();
    char windir[MAX_PATH];
    if (!GetWindowsDirectoryA(windir, MAX_PATH))
        return;
    const std::string path = std::string(windir) + "\\Fonts\\bahnschrift.ttf";
    if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES)
        return;
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    g_pageBody = io.Fonts->AddFontFromFileTTF(path.c_str(), 17.0f * scale, &cfg);
    g_pageTitle = io.Fonts->AddFontFromFileTTF(path.c_str(), 34.0f * scale, &cfg);
}

void PageMenu()
{
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 o = vp->WorkPos, size = vp->WorkSize;
    const float w = size.x, h = size.y;
    if (g_pageBody)
        io.FontGlobalScale = 1.0f;
    ImGui::SetNextWindowPos(o);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##recomp settings page", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    if (g_pageBody)
        ImGui::PushFont(g_pageBody);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // Backdrop: near black, the Shadownet grid (square cells, 12 rows), a darker band behind the header.
    dl->AddRectFilled(o, ImVec2(o.x + w, o.y + h), Rgb(2, 6, 8, 242));
    const float cell = h / 12.0f;
    for (float x = o.x + fmodf(w * 0.5f, cell); x < o.x + w; x += cell)
        dl->AddLine(ImVec2(x, o.y), ImVec2(x, o.y + h), Rgb(31, 40, 42, 160));
    for (float y = o.y; y < o.y + h; y += cell)
        dl->AddLine(ImVec2(o.x, y), ImVec2(o.x + w, y), Rgb(31, 40, 42, 160));
    dl->AddRectFilled(o, ImVec2(o.x + w, o.y + h * 0.085f), Rgb(6, 14, 16, 230));
    dl->AddLine(ImVec2(o.x, o.y + h * 0.085f), ImVec2(o.x + w, o.y + h * 0.085f), Rgb(60, 110, 100, 200));
    dl->AddRectFilled(ImVec2(o.x, o.y + h * 0.9f), ImVec2(o.x + w, o.y + h), Rgb(6, 14, 16, 230));
    dl->AddLine(ImVec2(o.x, o.y + h * 0.9f), ImVec2(o.x + w, o.y + h * 0.9f), Rgb(60, 110, 100, 200));
    const ImU32 mint = Rgb(111, 220, 185), dim = Rgb(120, 140, 136), white = Rgb(240, 245, 245);
    // Header strip: the recomp's name, like SHADOWNET on the game's screens.
    const float left = o.x + w * 0.055f;
    dl->AddText(ImVec2(left, o.y + h * 0.085f * 0.5f - ImGui::GetFontSize() * 0.5f), mint, "SPLINTER CELL BLACKLIST RECOMP");
    // Title block.
    float y = o.y + h * 0.2f;
    if (g_pageTitle)
    {
        dl->AddText(g_pageTitle, g_pageTitle->FontSize, ImVec2(left, y), mint, "RECOMP SETTINGS");
        y += g_pageTitle->FontSize * 1.02f;
    }
    else
    {
        ImGui::SetWindowFontScale(2.4f);
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(left, y), mint, "RECOMP SETTINGS");
        y += ImGui::GetFontSize() * 1.05f;
        ImGui::SetWindowFontScale(1.0f);
    }
    dl->AddText(ImVec2(left, y), white, "GAME PAUSED");
    y += ImGui::GetFontSize() * 1.9f;
    // Category rows, the game's pause list look. Two levels like the game's menus: in the list, up/down (d-pad,
    // left stick, arrows, W/S) picks a category and A / Enter / right opens it; in the settings panel the
    // d-pad moves between settings and B / Backspace goes back to the list. Mouse: click a row or a setting.
    // LB/RB and Q/E still switch categories directly.
    static const char* const kNames[kTabs] = { "DISPLAY", "GRAPHICS", "CONTROLS", "AUDIO", "ACHIEVEMENTS", "UPDATE" };
    static int current = 0;
    static bool inPanel = false;
    if (ImGui::IsWindowAppearing())
        inPanel = false;
    const bool idle = g_capture.load() < 0 && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    auto pressed = [](std::initializer_list<ImGuiKey> keys, bool repeat)
    {
        for (ImGuiKey k : keys)
            if (ImGui::IsKeyPressed(k, repeat))
                return true;
        return false;
    };
    bool enterPanel = false;
    if (!inPanel && idle)
    {
        if (pressed({ ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadLStickUp, ImGuiKey_UpArrow, ImGuiKey_W }, true))
            g_tabStep = -1;
        else if (pressed({ ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadLStickDown, ImGuiKey_DownArrow, ImGuiKey_S }, true))
            g_tabStep = 1;
        else if ((g_padArmed && pressed({ ImGuiKey_GamepadFaceDown, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight }, false)) ||
                 pressed({ ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_RightArrow, ImGuiKey_D }, false))
            enterPanel = true;
    }
    if (g_capture.load() < 0 && ImGui::IsKeyPressed(ImGuiKey_Q, false))
        g_tabStep = -1;
    if (g_capture.load() < 0 && ImGui::IsKeyPressed(ImGuiKey_E, false))
        g_tabStep = 1;
    int next = current;
    if (g_openTab >= 0)
        next = g_openTab;
    else if (g_tabStep)
        next = (current + g_tabStep + kTabs) % kTabs;
    g_tabStep = 0;
    g_openTab = -1;
    const float rowW = w * 0.27f, rowH = ImGui::GetFontSize() * 2.1f;
    for (int i = 0; i < kTabs; i++)
    {
        const ImVec2 a(left - w * 0.004f, y), b(left + rowW, y + rowH - 2.0f);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("row", ImVec2(b.x - a.x, b.y - a.y)))
            next = i, inPanel = false;
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        ImGui::PopItemFlag();
        if (i == current)
        {
            dl->AddRectFilled(a, b, inPanel ? Rgb(30, 48, 56, 220) : Rgb(46, 72, 82, 220));
            dl->AddRectFilled(a, ImVec2(a.x + 3.0f, b.y), mint);
        }
        else
            dl->AddRectFilled(a, b, hovered ? Rgb(28, 44, 50, 200) : Rgb(10, 20, 24, 150));
        dl->AddText(ImVec2(left + w * 0.006f, y + (rowH - 2.0f - ImGui::GetFontSize()) * 0.5f), i == current ? mint : dim, kNames[i]);
        y += rowH;
    }
    if (next != current && current == 2)
        g_capture = -1; // left the Controls tab
    const bool switched = next != current;
    current = next;
    // Settings panel.
    const ImVec2 pa(o.x + w * 0.38f, o.y + h * 0.2f), pb(o.x + w * 0.945f, o.y + h * 0.86f);
    dl->AddRectFilled(pa, pb, Rgb(4, 12, 15, 225));
    dl->AddRect(pa, pb, Rgb(60, 110, 100, 200));
    dl->AddRectFilled(pa, ImVec2(pb.x, pa.y + 3.0f), mint);
    const float em = ImGui::GetFontSize();
    ImGui::SetCursorScreenPos(ImVec2(pa.x + em, pa.y + em * 0.9f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(111 / 255.0f, 220 / 255.0f, 185 / 255.0f, 1.0f));
    ImGui::TextUnformatted(kNames[current]);
    ImGui::PopStyleColor();
    ImGui::SetCursorScreenPos(ImVec2(pa.x + em, ImGui::GetCursorScreenPos().y + em * 0.3f));
    if (enterPanel)
        inPanel = true;
    if (enterPanel || switched || ImGui::IsWindowAppearing())
        ImGui::SetNextWindowFocus();
    // In the list the panel takes no pad/keyboard navigation (the d-pad moves the list); the mouse still works,
    // and a click inside the panel moves the focus there.
    ImGui::BeginChild("page body", ImVec2(pb.x - pa.x - 2 * em, pb.y - ImGui::GetCursorScreenPos().y - em * 0.8f),
                      inPanel ? ImGuiChildFlags_NavFlattened : ImGuiChildFlags_None, inPanel ? 0 : ImGuiWindowFlags_NoNavInputs);
    if (!inPanel && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        inPanel = true;
    const DisplaySettings before = g_settings;
    ImGui::PushItemWidth(-em * 15.0f);
    ImGui::PushTextWrapPos(0.0f);
    switch (current)
    {
    case 0: DisplayTab(g_settings); break;
    case 1: GraphicsTab(g_settings); break;
    case 2: ControlsTab(); break;
    case 3: AudioTab(); break;
    case 4: AchievementsTab(); break;
    default: UpdateTab(); SteamSection(); break;
    }
    ImGui::PopTextWrapPos();
    ImGui::PopItemWidth();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    Save(before, g_settings);
    // Prompts, like the game's footer: category switch and back.
    const PromptStyle style = CurrentPromptStyle();
    const bool kb = style == PromptStyle::Keyboard, ps = style == PromptStyle::PS4 || style == PromptStyle::PS5;
    char prompts[160];
    if (inPanel)
        snprintf(prompts, sizeof(prompts), "%s  CATEGORIES        CHANGES SAVE AT ONCE", kb ? "BACKSPACE" : ps ? "CIRCLE" : "B");
    else
        snprintf(prompts, sizeof(prompts), "%s  CATEGORY        %s  OPEN        %s  BACK", kb ? "UP / DOWN" : "D-PAD",
                 kb ? "ENTER" : ps ? "CROSS" : "A", kb ? "ESC" : ps ? "CIRCLE" : "B");
    const float tw = ImGui::CalcTextSize(prompts).x;
    dl->AddText(ImVec2(o.x + (w - tw) * 0.5f, o.y + h * 0.95f - em * 0.5f), white, prompts);
    // B / Circle / Backspace: from the panel back to the list; from the list back to the pause menu. Not while
    // a popup closes, an edit ends or a key is being captured.
    const bool back = (g_padArmed && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false);
    if (back && idle && !enterPanel)
    {
        if (inPanel)
        {
            inPanel = false;
            ImGui::SetWindowFocus(nullptr);
        }
        else if (!ImGui::IsKeyPressed(ImGuiKey_Backspace, false))
            PostMessageW(g_hwnd, kOverlayToggleMessage, 0, 0);
    }
    if (g_pageBody)
        ImGui::PopFont();
    ImGui::End();
    io.FontGlobalScale = g_fontScale;
}

bool ToastVisible()
{
    const updater::State st = updater::Get().state;
    if (st == updater::State::Idle || st == updater::State::Checking || st == updater::State::NoReleases || !ProfileSignedIn())
        return false;
    if (!g_toastStarted)
    {
        g_toastStarted = true;
        g_toastSince = std::chrono::steady_clock::now();
    }
    const double age = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_toastSince).count();
    return age <= kToastSeconds * (st == updater::State::Available ? 3.0 : 1.0);
}

void Toast()
{
    if (!ToastVisible())
        return;
    const updater::Status st = updater::Get();
    using S = updater::State;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float pad = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - pad, vp->WorkPos.y + pad), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.8f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##update toast", nullptr, flags))
    {
        ImGui::Text("Blacklist Recomp %s", updater::CurrentVersion());
        switch (st.state)
        {
        case S::UpToDate: ImGui::TextUnformatted("You are on the latest release."); break;
        case S::Available: ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "Update available: %s", st.latest.c_str()); break;
        case S::NoReleases: ImGui::TextUnformatted("No release published yet."); break;
        case S::Failed: ImGui::TextUnformatted("Could not check for updates."); break;
        default: break;
        }
        ImGui::TextDisabled("F1 or L3+R3: Extra Settings%s", st.state == S::Available ? " > Update" : "");
    }
    ImGui::End();
}

// L3+R3 on pad 0 (pressed together, on the press) asks the window thread to toggle the menu, like F1.
// While open, Start or Back closes it. The buttons that opened it (A on the game's OPTIONS page,
// L3+R3) must be released before the menu reads the pad (g_padArmed), so they do not act in it.
void PollPadCombo()
{
    static const bool scripted = getenv("SCDA_AUTOPRESS") != nullptr;
    const bool open = g_open;
    if (open && !g_wasOpen)
        g_padArmed = false;
    g_wasOpen = open;
    XINPUT_GAMEPAD pad{};
    g_padConnected = !scripted && PadGetState(pad);
    g_padState = pad;
    if (!g_padConnected)
    {
        g_padCombo = false;
        g_padButtons = 0;
        g_padArmed = true;
        return;
    }
    const WORD buttons = pad.wButtons, pressed = buttons & ~g_padButtons;
    g_padButtons = buttons;
    constexpr WORD combo = XINPUT_GAMEPAD_LEFT_THUMB | XINPUT_GAMEPAD_RIGHT_THUMB;
    const bool held = (buttons & combo) == combo;
    if (held && !g_padCombo)
        PostMessageW(g_hwnd, kOverlayToggleMessage, 0, 0);
    else if (open && g_padArmed && (pressed & (XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_BACK)))
        PostMessageW(g_hwnd, kOverlayToggleMessage, 0, 0);
    else if (open && g_padArmed && (pressed & (XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER)))
        g_tabStep = (pressed & XINPUT_GAMEPAD_LEFT_SHOULDER) ? -1 : 1;
    g_padCombo = held;
    if (!buttons)
        g_padArmed = true;
}

// Pad 0 -> ImGui gamepad keys (the Win32 backend's XInput-only feed is compiled out:
// IMGUI_IMPL_WIN32_DISABLE_GAMEPAD), so PlayStation pads navigate the menu too.
void FeedImGuiGamepad(ImGuiIO& io)
{
    io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
    if (!g_padConnected)
        return;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    const XINPUT_GAMEPAD& g = g_padState;
    static const struct { ImGuiKey key; WORD button; } kButtons[] = {
        { ImGuiKey_GamepadStart, XINPUT_GAMEPAD_START }, { ImGuiKey_GamepadBack, XINPUT_GAMEPAD_BACK },
        { ImGuiKey_GamepadFaceLeft, XINPUT_GAMEPAD_X }, { ImGuiKey_GamepadFaceRight, XINPUT_GAMEPAD_B },
        { ImGuiKey_GamepadFaceUp, XINPUT_GAMEPAD_Y }, { ImGuiKey_GamepadFaceDown, XINPUT_GAMEPAD_A },
        { ImGuiKey_GamepadDpadLeft, XINPUT_GAMEPAD_DPAD_LEFT }, { ImGuiKey_GamepadDpadRight, XINPUT_GAMEPAD_DPAD_RIGHT },
        { ImGuiKey_GamepadDpadUp, XINPUT_GAMEPAD_DPAD_UP }, { ImGuiKey_GamepadDpadDown, XINPUT_GAMEPAD_DPAD_DOWN },
        { ImGuiKey_GamepadL1, XINPUT_GAMEPAD_LEFT_SHOULDER }, { ImGuiKey_GamepadR1, XINPUT_GAMEPAD_RIGHT_SHOULDER },
        { ImGuiKey_GamepadL3, XINPUT_GAMEPAD_LEFT_THUMB }, { ImGuiKey_GamepadR3, XINPUT_GAMEPAD_RIGHT_THUMB },
    };
    for (auto& b : kButtons)
        io.AddKeyEvent(b.key, (g.wButtons & b.button) != 0);
    // As the backend: analog value past the deadzone/threshold, scaled to 0..1, pressed above 0.1.
    auto analog = [&](ImGuiKey key, float v, float v0, float v1)
    {
        const float n = std::clamp((v - v0) / (v1 - v0), 0.0f, 1.0f);
        io.AddKeyAnalogEvent(key, n > 0.10f, n);
    };
    const float dz = XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE, th = XINPUT_GAMEPAD_TRIGGER_THRESHOLD;
    analog(ImGuiKey_GamepadL2, g.bLeftTrigger, th, 255);
    analog(ImGuiKey_GamepadR2, g.bRightTrigger, th, 255);
    analog(ImGuiKey_GamepadLStickLeft, g.sThumbLX, -dz, -32768);
    analog(ImGuiKey_GamepadLStickRight, g.sThumbLX, dz, 32767);
    analog(ImGuiKey_GamepadLStickUp, g.sThumbLY, dz, 32767);
    analog(ImGuiKey_GamepadLStickDown, g.sThumbLY, -dz, -32768);
    analog(ImGuiKey_GamepadRStickLeft, g.sThumbRX, -dz, -32768);
    analog(ImGuiKey_GamepadRStickRight, g.sThumbRX, dz, 32767);
    analog(ImGuiKey_GamepadRStickUp, g.sThumbRY, dz, 32767);
    analog(ImGuiKey_GamepadRStickDown, g.sThumbRY, -dz, -32768);
}

void InitImGui()
{
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad | ImGuiConfigFlags_NoMouseCursorChange;
    ImGui::StyleColorsDark();
    // The game's own menu look: square black panels, a thin grey-green border, green highlights, green nav cursor.
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = style.FrameRounding = style.TabRounding = style.GrabRounding = style.PopupRounding = 0.0f;
    style.WindowBorderSize = 1.0f;
    style.WindowPadding = ImVec2(14.0f, 12.0f);
    style.ItemSpacing = ImVec2(10.0f, 7.0f);
    const ImVec4 black(0.01f, 0.02f, 0.02f, 0.93f), panel(0.05f, 0.07f, 0.06f, 1.0f), green(0.53f, 0.78f, 0.60f, 1.0f),
        greenDim(0.28f, 0.42f, 0.32f, 1.0f), title(0.55f, 0.95f, 0.55f, 1.0f), text(0.86f, 0.90f, 0.86f, 1.0f);
    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = text;
    c[ImGuiCol_TextDisabled] = ImVec4(0.50f, 0.58f, 0.52f, 1.0f);
    c[ImGuiCol_WindowBg] = c[ImGuiCol_PopupBg] = black;
    c[ImGuiCol_Border] = ImVec4(0.32f, 0.40f, 0.35f, 1.0f);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_TitleBgCollapsed] = black;
    c[ImGuiCol_FrameBg] = panel;
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_FrameBgActive] = ImVec4(0.12f, 0.18f, 0.14f, 1.0f);
    c[ImGuiCol_Button] = panel;
    c[ImGuiCol_ButtonHovered] = c[ImGuiCol_Header] = c[ImGuiCol_HeaderHovered] = greenDim;
    c[ImGuiCol_ButtonActive] = c[ImGuiCol_HeaderActive] = ImVec4(0.36f, 0.56f, 0.42f, 1.0f);
    c[ImGuiCol_Tab] = panel;
    c[ImGuiCol_TabHovered] = greenDim;
    c[ImGuiCol_TabSelected] = ImVec4(0.36f, 0.56f, 0.42f, 1.0f);
    c[ImGuiCol_TabSelectedOverline] = green;
    c[ImGuiCol_TabDimmedSelected] = greenDim;
    c[ImGuiCol_SliderGrab] = c[ImGuiCol_SliderGrabActive] = c[ImGuiCol_CheckMark] = green;
    c[ImGuiCol_Separator] = c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SeparatorActive] = ImVec4(0.32f, 0.45f, 0.36f, 1.0f);
    c[ImGuiCol_NavCursor] = title;
    // The default font is 13 px: scale with the window (720 rows = 1.25x).
    const float scale = std::clamp(float(g_renderer->Height()) / 576.0f, 1.0f, 3.5f);
    style.ScaleAllSizes(scale);
    io.FontGlobalScale = g_fontScale = scale;
    LoadPageFonts(scale);
    ImGui_ImplWin32_Init(g_hwnd);
    g_imgui = true;
}

void Draw()
{
    if (g_renderer->Device() != g_device)
    {
        if (g_device)
            ImGui_ImplDX11_Shutdown();
        DropIcons();
        g_device = g_renderer->Device();
        ImGui_ImplDX11_Init(g_device, g_renderer->Context());
    }
    std::vector<Message> queue;
    {
        std::lock_guard lock(g_queueMutex);
        queue.swap(g_queue);
    }
    for (const Message& m : queue)
        ImGui_ImplWin32_WndProcHandler(m.hwnd, m.msg, m.wp, m.lp);
    const bool open = g_open;
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags = open ? io.ConfigFlags & ~ImGuiConfigFlags_NoMouse : io.ConfigFlags | ImGuiConfigFlags_NoMouse;
    io.ConfigFlags = open && g_padArmed ? io.ConfigFlags | ImGuiConfigFlags_NavEnableGamepad : io.ConfigFlags & ~ImGuiConfigFlags_NavEnableGamepad;
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    FeedImGuiGamepad(io);
    ImGui::NewFrame();
    if (open && g_page)
        PageMenu();
    else if (open)
        Menu();
    else
        Toast();
    AchievementToast();
    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
}

} // namespace

void OverlayAttach(D3D11Renderer& renderer, HWND hwnd, const DisplaySettings& settings)
{
    g_renderer = &renderer;
    g_hwnd = hwnd;
    g_settings = settings;
    Apply(g_settings);
    if (const char* menu = getenv("SCDA_MENU"))
    {
        g_openTab = std::clamp(atoi(menu), 0, kTabs - 1);
        g_page = getenv("SCDA_MENU_PAGE") != nullptr;
        g_open = true;
        SetInputBlocked(true);
    }
    // Release builds only; scripted runs skip it (no forge calls from soak tests) unless SCDA_UPDATE_CHECK is set.
    if (updater::CheckAtStartup())
        updater::Check();
    renderer.SetOverlay([]
    {
        // SCDA_TEST_SCALE=<frame>:<scale>: the internal resolution changes there, as from the menu.
        static const char* testScale = getenv("SCDA_TEST_SCALE");
        static uint64_t testFrame = testScale ? strtoull(testScale, nullptr, 10) : 0;
        if (testScale && testFrame && Frames().FramesEnded() >= testFrame)
        {
            g_settings.scale = NearestScale(atof(strchr(testScale, ':') ? strchr(testScale, ':') + 1 : "1"));
            testFrame = 0;
        }
        Apply(g_settings);
        PollPadCombo();
        // Nothing to draw: no ImGui frame at all (the plain game image, no cost).
        if (!g_open && !ToastVisible() && !AchievementToastActive())
            return;
        if (!g_imgui)
            InitImGui();
        Draw();
    });
}

bool OverlayToggle()
{
    const bool open = !g_open;
    g_open = open;
    if (!open)
        g_page = false;
    SetInputBlocked(open);
    RuntimeLog("[menu] %s\n", open ? "open" : "closed");
    return open;
}

bool OverlayOpen() { return g_open; }

void OverlayRequestOpen(bool page)
{
    if (g_hwnd && !g_open)
        g_page = page;
    if (g_hwnd && !g_open)
        PostMessageW(g_hwnd, kOverlayOpenMessage, 0, 0);
}

bool OverlayWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (!g_open)
        return false;
    switch (msg)
    {
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
    case WM_CHAR:
    case WM_MOUSELEAVE:
    {
        std::lock_guard lock(g_queueMutex);
        g_queue.push_back({ hwnd, msg, wp, lp });
        // Alt+F4 still closes the window.
        return !(msg == WM_SYSKEYDOWN && wp == VK_F4);
    }
    case WM_INPUT: // raw mouse motion: not for the game while the menu is open
        DefWindowProcW(hwnd, msg, wp, lp);
        return true;
    }
    return false;
}

bool OverlayCapturingKey() { return g_capture.load() >= 0; }
