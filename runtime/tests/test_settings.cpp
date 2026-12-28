#include "check.h"
#include <fstream>
#include <settings.h>

static std::filesystem::path Ini(const char* text)
{
    auto p = std::filesystem::temp_directory_path() / "scda settings (test).ini";
    std::ofstream(p) << text;
    return p;
}

TEST(settings_defaults_when_missing)
{
    DisplaySettings s = LoadDisplaySettings("C:/nonexistent/settings.ini");
    CHECK_EQ(s.scale, 1.0f);
    CHECK(s.mode == DisplaySettings::Windowed);
    CHECK(s.vsync);
    CHECK_EQ(s.fov, 75u);   // the game's own field of view
}

TEST(settings_parsed)
{
    DisplaySettings s = LoadDisplaySettings(Ini("[Display]\nScale=2\nMode=borderless\nVSync=0\nCleanGoggles=1\n"));
    CHECK(s.mode == DisplaySettings::Borderless && !s.vsync);
    CHECK_EQ(LoadDisplaySettings(Ini("[Display]\nFOV=95\n")).fov, 95u);
    CHECK_EQ(LoadDisplaySettings(Ini("[Display]\nFOV=300\n")).fov, 75u);
    CHECK_EQ(s.scale, 2.0f);
    CHECK_EQ(LoadDisplaySettings(Ini("[Display]\nScale=1.5\n")).scale, 1.5f); // 1920x1080
    CHECK_EQ(LoadDisplaySettings(Ini("[Display]\nScale=2.5\n")).scale, 1.0f); // not a choice
    CHECK(s.mode == DisplaySettings::Borderless);
    CHECK(!s.vsync);
}

TEST(settings_invalid_values_fall_back)
{
    DisplaySettings s = LoadDisplaySettings(Ini("[Display]\nScale=99\nMode=banana\n"));
    CHECK_EQ(s.scale, 1.0f);
    CHECK(s.mode == DisplaySettings::Windowed);
}

TEST(input_settings_parsed_and_defaulted)
{
    InputSettings d = LoadInputSettings("C:/nonexistent/settings.ini");
    CHECK(d.mouseLook && !d.mouseInvertY && d.mouseSensitivity == 1.0f);
    InputSettings s = LoadInputSettings(Ini("[Display]\nScale=2\n[Input]\nMouseLook=0\nMouseSensitivity=2.5\nMouseInvertY=true\n"));
    CHECK(!s.mouseLook && s.mouseInvertY && s.mouseSensitivity == 2.5f);
    InputSettings bad = LoadInputSettings(Ini("[Input]\nMouseSensitivity=50\n"));
    CHECK(bad.mouseSensitivity == 1.0f);
    CHECK(d.sdlGamepads && LoadInputSettings(Ini("[Input]\nPlayStationNative=1\n")).sdlGamepads);
    CHECK(!LoadInputSettings(Ini("[Input]\nPlayStationNative=0\n")).sdlGamepads);
    CHECK(!d.splitKeyboards && LoadInputSettings(Ini("[Input]\nSplitKeyboards=1\n")).splitKeyboards);
    // MouseDPI: sensitivity tuned at 800; 1600 DPI halves the counts' weight, junk keeps 800.
    CHECK(d.mouseDpi == 800 && d.EffectiveSensitivity() == 1.0f);
    InputSettings dpi = LoadInputSettings(Ini("[Input]\nMouseDPI=1600\nMouseSensitivity=2\n"));
    CHECK(dpi.mouseDpi == 1600 && dpi.EffectiveSensitivity() == 1.0f);
    CHECK(LoadInputSettings(Ini("[Input]\nMouseDPI=5\n")).mouseDpi == 800);
    CHECK(d.mouseLinear && !LoadInputSettings(Ini("[Input]\nMouseLinear=0\n")).mouseLinear);
}

TEST(settings_post_processing_parsed)
{
    DisplaySettings d = LoadDisplaySettings("C:/nonexistent/settings.ini");
    CHECK(d.antiAliasing == DisplaySettings::AaOff && d.sharpening == 0 && d.upscaling == DisplaySettings::UpOff);
    DisplaySettings s = LoadDisplaySettings(Ini("[Display]\nAntiAliasing=FXAA\nSharpening=40\nUpscaling=UltraPerformance\n"));
    CHECK(s.antiAliasing == DisplaySettings::AaFxaa);
    CHECK_EQ(s.sharpening, 40u);
    CHECK(s.upscaling == DisplaySettings::UpUltraPerformance);
    DisplaySettings bad = LoadDisplaySettings(Ini("[Display]\nAntiAliasing=TAA\nSharpening=101\nUpscaling=DLSS\n"));
    CHECK(bad.antiAliasing == DisplaySettings::AaOff && bad.sharpening == 0 && bad.upscaling == DisplaySettings::UpOff);
}

TEST(settings_gamma_parsed)
{
    CHECK_EQ(LoadDisplaySettings(Ini("[Display]\n")).gamma, 100u);
    CHECK_EQ(LoadDisplaySettings(Ini("[Display]\nGamma=130\n")).gamma, 130u);
    CHECK_EQ(LoadDisplaySettings(Ini("[Display]\nGamma=300\n")).gamma, 100u);
    CHECK_EQ(LoadDisplaySettings(Ini("[Display]\nGamma=10\n")).gamma, 100u);
}

TEST(settings_texture_sharpness_parsed)
{
    CHECK_EQ(LoadDisplaySettings(Ini("[Display]\n")).textureSharpness, 0u);
    CHECK_EQ(LoadDisplaySettings(Ini("[Display]\nTextureSharpness=2\n")).textureSharpness, 2u);
    CHECK_EQ(LoadDisplaySettings(Ini("[Display]\nTextureSharpness=3\n")).textureSharpness, 0u);
}

TEST(settings_smaa_parsed)
{
    CHECK(LoadDisplaySettings(Ini("[Display]\nAntiAliasing=SMAA\n")).antiAliasing == DisplaySettings::AaSmaa);
    CHECK(std::string(AntiAliasingName(DisplaySettings::AaSmaa)) == "SMAA");
}

TEST(upscaling_scale_from_window_height)
{
    CHECK_EQ(UpscalingScale(DisplaySettings::UpOff, 2160, 3.0f), 3.0f);
    CHECK_EQ(UpscalingScale(DisplaySettings::UpOff, 2160, 1.5f), 1.5f);
    CHECK_EQ(UpscalingScale(DisplaySettings::UpNative, 1080, 1.0f), 1.5f);  // 1920x1080
    CHECK_EQ(UpscalingScale(DisplaySettings::UpNative, 2160, 1.0f), 3.0f);
    CHECK_EQ(UpscalingScale(DisplaySettings::UpQuality, 2160, 1.0f), 2.0f); // 1440 rows
    CHECK_EQ(UpscalingScale(DisplaySettings::UpPerformance, 2160, 1.0f), 1.5f); // 1080 rows
    CHECK_EQ(UpscalingScale(DisplaySettings::UpBalanced, 2160, 1.0f), 2.0f); // 1270 rows: nearest 1440
    CHECK_EQ(UpscalingScale(DisplaySettings::UpPerformance, 1440, 4.0f), 1.0f);
    CHECK_EQ(UpscalingScale(DisplaySettings::UpUltraPerformance, 720, 1.0f), 1.0f);
    CHECK_EQ(UpscalingScale(DisplaySettings::UpNative, 4320, 1.0f), 4.0f);  // clamped
    CHECK_EQ(UpscalingScale(DisplaySettings::UpNative, 1200, 1.0f), 1.5f);  // 1.67: nearest step
}

TEST(save_setting_keeps_other_lines)
{
    auto p = std::filesystem::temp_directory_path() / "scda settings save (test).ini";
    std::ofstream(p, std::ios::binary) << "[Input]\r\nPlayStationNative=1\r\nButtonPrompts=Auto\r\n\r\n[Display]\r\nScale=1\r\nCleanGoggles=1\r\n";
    CHECK(SaveSetting(p, "Display", "scale", "2"));
    CHECK(SaveSetting(p, "Display", "Sharpening", "25"));
    CHECK(SaveSetting(p, "Update", "CheckOnStart", "0"));
    std::ifstream in(p, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK_EQ(text, std::string("[Input]\r\nPlayStationNative=1\r\nButtonPrompts=Auto\r\n\r\n[Display]\r\nscale=2\r\nCleanGoggles=1\r\n"
                               "Sharpening=25\r\n\r\n[Update]\r\nCheckOnStart=0\r\n"));
    DisplaySettings s = LoadDisplaySettings(p);
    CHECK(s.scale == 2 && s.sharpening == 25);
    CHECK(!LoadUpdateSettings(p).checkOnStart);
}

TEST(languages_come_from_the_disc_text_files)
{
    // The USA/Europe discs carry Default\loc-*.umd, not Double Agent's Packages\Texts folders.
    const auto dir = std::filesystem::temp_directory_path() / "bl_lang_test";
    std::filesystem::create_directories(dir / "Default");
    for (const char* f : { "loc-int.umd", "loc-esp.umd", "loc-nl.umd", "loc-dan.umd" })
        std::ofstream(dir / "Default" / f) << "x";
    CHECK(GameLanguagesOnDisc(dir) == (std::vector<uint32_t>{ 1, 5, 16 })); // Danish has no console language
    CHECK(GameLanguagesOnDisc(dir / "missing") == std::vector<uint32_t>{ 1 });
    CHECK(std::string(GameLanguageName(9)) == "Portuguese" && !GameLanguageName(2));
}
