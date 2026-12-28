// User settings (%LOCALAPPDATA%\BlacklistRecomp\settings.ini).
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>

struct DisplaySettings
{
    float scale = 1; // internal resolution = 1280x720 * scale, one of kScales ([Display] Scale=1|1.5|2|3|4)
    enum Mode { Windowed, Borderless, Fullscreen } mode = Windowed;
    bool vsync = true;
    uint32_t anisotropy = 1; // minimum anisotropic filtering for linear-filtered textures (1 = off .. 16)
    // [Display] TextureSharpness=0|1|2: mip LOD bias 0 / -0.5 / -1.0 on the same textures (linear min/mag,
    // mipmapped). Default 0 = the console's mip choice.
    uint32_t textureSharpness = 0;
    // Field of view in degrees ([Display] FOV=60..110). 75 is the game's own (nothing is changed).
    uint32_t fov = 75;
    // [Display] Ultrawide=1 (off by default): in a window wider than 16:9 the view widens (Hor+) instead of
    // the 16:9 picture with bars at the sides. The HUD and menus are stretched to the window.
    bool ultrawide = false;
    // [Display] FrameRate=30|60|120|144|240|0 (0 = unlimited; default 30, the console's cap). The guest vblank
    // runs at 2x the cap (the game flips every second vblank; unlimited = 1000 Hz); the game runs on wall time,
    // so its speed is unchanged. Above 60 is experimental: the PC version's physics and logic misbehave there.
    uint32_t frameRate = 30;
    // Post-processing on the presented frame (F1 menu, Graphics). Defaults leave the image as the
    // console made it. The game's own 4x MSAA is always on.
    enum AntiAliasing { AaOff, AaFxaa, AaSmaa } antiAliasing = AaOff; // [Display] AntiAliasing=Off|FXAA|SMAA
    uint32_t sharpening = 0;                                    // [Display] Sharpening=0..100 (percent)
    // [Display] Gamma=50..200 (percent): display gamma on top of the game's own brightness (the title's
    // gamma ramp is remapped, gamma_ramp.h WithUserGamma). 100 = unchanged, higher = brighter midtones.
    uint32_t gamma = 100;
    // [Display] Upscaling=Off|Native|Quality|Balanced|Performance|UltraPerformance: Off uses Scale;
    // the others pick Scale from the window height (UpscalingScale) and upscale to the window.
    enum Upscaling { UpOff, UpNative, UpQuality, UpBalanced, UpPerformance, UpUltraPerformance } upscaling = UpOff;
    // [Display] Upscaler=Lanczos|NIS: the filter that scales up to the window (NIS: NVIDIA Image Scaling,
    // up to 2x per axis; larger ratios keep Lanczos).
    enum Upscaler { UpscalerLanczos, UpscalerNis } upscaler = UpscalerLanczos;
    // HDR output ([Display] HDR=1, off by default): scRGB swapchain on an HDR display; the game's SDR
    // image at HDRPaperWhite nits with highlights expanded up to HDRPeak nits (= paper white: none).
    bool hdr = false;
    uint32_t hdrPeakNits = 1000;      // [Display] HDRPeak=100..10000
    uint32_t hdrPaperWhiteNits = 200; // [Display] HDRPaperWhite=80..500
    // Game effects (F1 Graphics > Effects; defaults = the console's look). Bloom=0..200 (percent of the game's
    // glow, gpu: bright pass ba78c0c5), DepthOfField=0|1 (cutscene / close-up blur, ps c4f316a8), Haze=0|1 (the
    // atmospheric fog / haze layer, ps ed91b45d), ShadowQuality=Low|Medium|High: shadow map resolution (Low = console 880x880, Medium = up to 2x, High = the
    // internal resolution scale). Shadow quality applies on the next start; the rest at once.
    uint32_t bloom = 100;
    bool depthOfField = true;
    bool haze = true;
    enum ShadowQuality { ShadowLow, ShadowMedium, ShadowHigh } shadowQuality = ShadowHigh;
    // [Display] GPU=<adapter name> (display_devices.h ListGpus; empty = the fastest GPU). Applies on the next start.
    std::string gpu;
    // [Display] Monitor=<device name, e.g. \\.\DISPLAY2> (empty = the primary): where the window opens (centred when windowed;
    // borderless / fullscreen cover it). Applies on the next start.
    std::string monitor;
};

// Internal resolution scales: 1280x720, 1920x1080, 2560x1440, 3840x2160, 5120x2880.
inline constexpr float kScales[] = { 1.0f, 1.5f, 2.0f, 3.0f, 4.0f };
// Internal resolution scale for an upscaling mode: the window height divided by the mode's ratio
// (Native 1, Quality 1.5, Balanced 1.7, Performance 2, Ultra Performance 3) / 720, the nearest of
// kScales. UpOff returns manualScale.
float UpscalingScale(DisplaySettings::Upscaling mode, uint32_t windowHeight, float manualScale);
// The kScales entry nearest to v.
float NearestScale(double v);
const char* UpscalingName(DisplaySettings::Upscaling mode);     // ini value ("UltraPerformance")
const char* AntiAliasingName(DisplaySettings::AntiAliasing aa); // ini value ("FXAA")

struct InputSettings
{
    bool mouseLook = true;         // raw mouse motion drives the right stick while the window has focus
    float mouseSensitivity = 1.0f; // full stick deflection at 50 / sensitivity counts per 1/30 s (0.1..10)
    // [Input] MouseDPI=100..32000: the mouse's DPI (counts per inch). Sensitivity is tuned at 800; other DPIs scale
    // the counts by 800 / DPI so the same hand movement turns the same amount on any mouse.
    uint32_t mouseDpi = 800;
    float EffectiveSensitivity() const { return mouseSensitivity * 800.0f / float(mouseDpi ? mouseDpi : 800); }
    bool mouseInvertY = false;
    // Linear mouse aim: while the keyboard/mouse is in use the camera's turn-speed curves are made linear (the
    // console curves give a half-deflected stick ~5% of the turn speed, so slow mouse moves barely turned).
    bool mouseLinear = true;
    // [Input] MouseDirect: raw mouse aim. The mouse turns the camera directly (1:1, no stick emulation, no top
    // turn speed, no smoothing window), like a PC shooter. Off: the mouse drives the right stick (MouseLinear applies).
    bool mouseDirect = true;
    // Linear stick turning: the same linear curves while a controller is in use (no slow start at small
    // deflections, no turn build-up from the console accel curves). Off = console feel.
    bool stickLinear = false;
    bool sdlGamepads = true;       // [Input] PlayStationNative: SDL3 gamepads (PlayStation, Switch) when no XInput pad
    // [Input] SplitKeyboards: split screen with keyboards. Off: every keyboard and mouse is player 1's. On: each
    // keyboard (with a mouse) is a player of its own, like a controller (players.h).
    bool splitKeyboards = false;
    std::string buttonPrompts = "Auto"; // [Input] ButtonPrompts: Auto|Xbox|PlayStation|Keyboard (prompts.h)
};

struct UpdateSettings
{
    bool checkOnStart = true; // [Update] CheckOnStart: ask the forge for the latest release at startup (release builds)
    std::string repo;         // [Update] Repo=owner/name: overrides the build's repository (testing)
};

DisplaySettings LoadDisplaySettings(const std::filesystem::path& ini); // defaults if missing/invalid
InputSettings LoadInputSettings(const std::filesystem::path& ini);     // [Input] MouseLook, MouseSensitivity, MouseDPI, MouseInvertY, MouseLinear, StickLinear, PlayStationNative, SplitKeyboards, ButtonPrompts
UpdateSettings LoadUpdateSettings(const std::filesystem::path& ini);
// [Audio] Volume=0..100 (percent, default 100): host master volume over the game's own mix (F1 Audio tab).
uint32_t AudioVolumeSetting();
// Applies a master volume (0..1) to the host output now (audio.cpp).
void AudioSetVolume(float volume);
// [General] Language=English|French|Spanish|Dutch|... (settings.cpp kLanguages, or the X_LANGUAGE number):
// the console language the title is told (XGetLanguage, XCONFIG_USER_LANGUAGE). Default English (1).
// Applies on the next start. Env SCDA_LANGUAGE overrides (tests).
uint32_t GameLanguage();
uint32_t ChosenGameLanguage(); // the setting alone: 0 = not set (or not on the disc), the save's language stays (language.cpp)
const char* GameLanguageName(uint32_t id); // "English" .. ; nullptr if not one the title knows
std::vector<uint32_t> GameLanguagesOnDisc(const std::filesystem::path& gameDir); // X_LANGUAGE ids with text there; English always
// Writes key=value into [section], replacing the key's line (any case) or adding it (and the
// section). Other lines are kept as they are. Written to a temporary file, then renamed over.
bool SaveSetting(const std::filesystem::path& ini, const std::string& section, const std::string& key, const std::string& value);
std::filesystem::path SettingsPath();
// The F1 Controls tab saved [Input], [Keyboard] or [Controller]: readers that cache them (input.cpp, prompts.cpp,
// keybinds.cpp) reload when the generation changes.
void InputSettingsChanged();
uint32_t InputSettingsGeneration();
// The user's [Input] settings, reloaded after InputSettingsChanged().
InputSettings CurrentInputSettings();

// [Profile] Name=<text>: the local profile name the game shows (XamUserGetName). Printable ASCII, at most
// 15 characters, trimmed; empty or missing: "Player".
std::string SanitizeProfileName(const std::string& name);
std::string ProfileNameSetting();
