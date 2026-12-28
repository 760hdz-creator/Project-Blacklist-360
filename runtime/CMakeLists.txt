cmake_minimum_required(VERSION 3.20)
# The release number: VERSION at the repo root (release tag v<number>; the in-game updater and the
# launcher compare it with the forge's latest release).
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION" BL_VERSION LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION")
project(BlacklistRecomp VERSION ${BL_VERSION} LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(SCDA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(XENON_ROOT "${SCDA_ROOT}/external/XenonRecomp")
set(GENERATED "${SCDA_ROOT}/generated")
# BL_GENERATED=<dir>: lifted code from elsewhere, e.g. G:/Project Zero/generated (Conviction) as a test bed
# for runtime-only work (perf kit) before Blacklist's own lift exists. Leave empty for the real build.
set(BL_GENERATED "" CACHE PATH "Use this generated/ dir instead of ../generated")
if(BL_GENERATED)
    set(GENERATED "${BL_GENERATED}")
endif()

# SHA-256 of the TU3 flat image generated/ was recompiled from (tools/xex_dump).
file(STRINGS "${SCDA_ROOT}/config/expected_image.txt" SCDA_EXPECTED_IMAGE_SHA256 LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SCDA_ROOT}/config/expected_image.txt")

# Flags match UnleashedRecomp's recompiled library.
add_compile_options(/clang:-march=sandybridge -fno-strict-aliasing /fp:strict /Zi)
# PDBs let the crash handler map a host fault to the generated line (its comment is the PPC instruction).
add_link_options(/DEBUG)

# XMA decoder (src/xma_decoder.h): FFmpeg when external/ffmpeg/build is configured, else none
# (XMA contexts stay undecoded: silent).
set(FFMPEG_BUILD "${SCDA_ROOT}/external/ffmpeg/build")
if(EXISTS "${FFMPEG_BUILD}/config.h")
    include("${CMAKE_CURRENT_SOURCE_DIR}/ffmpeg_xma.cmake")
else()
    add_library(scda_xma STATIC src/xma_null.c)
endif()

# Update check (F1 menu > Update): the latest release of SCDA_UPDATE_REPO on the forge
# (git.8gramlabs.com). Only release builds (BL_RELEASE_BUILD=ON, what the installer build uses)
# check at startup; dev builds check only when asked in the menu.
set(SCDA_UPDATE_REPO "8gramlabs/Project-Blacklist-360" CACHE STRING "Forge owner/name the update check asks" FORCE)
option(BL_RELEASE_BUILD "Release build: update check at startup" OFF)

# SDL3 (zlib): native PlayStation / Switch / other gamepads (src/pad.cpp), linked static so an
# update that replaces scda.exe alone carries it. Source: external/SDL (github.com/libsdl-org/SDL
# tag release-3.4.18, unmodified; git clone --depth 1 --branch release-3.4.18
# https://github.com/libsdl-org/SDL external/SDL). Missing: XInput pads only.
set(SDL_DIR "${SCDA_ROOT}/external/SDL")
if(EXISTS "${SDL_DIR}/CMakeLists.txt")
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    foreach(off SDL_AUDIO SDL_VIDEO SDL_GPU SDL_RENDER SDL_CAMERA SDL_POWER SDL_DIALOG SDL_TRAY
            SDL_TESTS SDL_TEST_LIBRARY SDL_EXAMPLES SDL_INSTALL SDL_UNINSTALL)
        set(${off} OFF CACHE BOOL "" FORCE)
    endforeach()
    add_subdirectory("${SDL_DIR}" "${CMAKE_BINARY_DIR}/SDL" EXCLUDE_FROM_ALL)
    add_library(scda_sdl INTERFACE)
    target_link_libraries(scda_sdl INTERFACE SDL3::SDL3-static)
    target_compile_definitions(scda_sdl INTERFACE SCDA_HAVE_SDL3)
else()
    add_library(scda_sdl INTERFACE)
endif()

# Dear ImGui (MIT, vendored unmodified in thirdparty/imgui): the F1 settings menu.
set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/imgui")
add_library(scda_imgui STATIC "${IMGUI_DIR}/imgui.cpp" "${IMGUI_DIR}/imgui_draw.cpp" "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp" "${IMGUI_DIR}/backends/imgui_impl_dx11.cpp" "${IMGUI_DIR}/backends/imgui_impl_win32.cpp")
target_include_directories(scda_imgui PUBLIC "${IMGUI_DIR}")
target_compile_options(scda_imgui PRIVATE -w)
# Its XInput-only gamepad feed is replaced by overlay.cpp's pad.h feed (PlayStation pads too).
target_compile_definitions(scda_imgui PRIVATE IMGUI_IMPL_WIN32_DISABLE_GAMEPAD)

# Recompiled PPC code (XenonRecomp output).
file(GLOB SCDA_PPC_SOURCES CONFIGURE_DEPENDS "${GENERATED}/ppc_recomp.*.cpp")
add_library(scda_ppc STATIC ${SCDA_PPC_SOURCES} "${GENERATED}/ppc_func_mapping.cpp")
target_include_directories(scda_ppc PUBLIC "${GENERATED}" "${XENON_ROOT}/thirdparty/simde")
target_precompile_headers(scda_ppc PRIVATE "${GENERATED}/ppc_recomp_shared.h")
target_compile_options(scda_ppc PRIVATE -Wno-unused-label -Wno-unused-variable)
target_compile_definitions(scda_ppc PRIVATE PPC_GUEST_TIMEBASE) # mftb = 50 MHz guest timebase (ppc_context.h)

add_executable(scda
    src/main.cpp
    src/title.cpp
    src/loader.cpp
    src/watchdog.cpp
    src/import_stub.cpp
    src/video.cpp
    src/pm4.cpp
    src/command_processor.cpp
    src/interrupts.cpp
    src/achievements.cpp
    src/audio.cpp
    src/xma.cpp
    src/memory.cpp
    src/module.cpp
    src/thread_context.cpp
    src/xam.cpp
    src/content.cpp
    src/input.cpp
    src/keybinds.cpp
    src/pad.cpp
    src/players.cpp
    src/prompts.cpp
    src/fov.cpp
    src/profiler.cpp
    src/timeline.cpp
    src/launch.cpp
    src/guest_time.cpp
    src/gpu/shader_cache.cpp
    src/gpu/draw.cpp
    src/gpu/draw_state.cpp
    src/gpu/frame_capture.cpp
    src/gpu/smaa.cpp
    src/gpu/nis.cpp
    src/gpu/d3d11_renderer.cpp
    src/gpu/xenos/shader_recompiler.cpp
    src/gpu/xenos/shader_recompiler_raw.cpp
    src/gpu/xenos/translate.cpp
    src/gpu/shader_compiler.cpp
    src/settings.cpp
    src/host_window.cpp
    src/overlay.cpp
    src/updater.cpp
    src/imports.cpp
    src/net.cpp
    src/fs.cpp
    src/kernel.cpp
    src/fibers.cpp
    src/xma_blacklist.cpp
    src/memtrack.cpp
    src/filemgr_trace.cpp
    src/pause_menu.cpp src/language.cpp
    src/menu_mouse.cpp
    src/mouse_aim.cpp
    src/online_unlocks.cpp
    src/fence_trace.cpp
    src/camera_trace.cpp
    src/imports_stubs.cpp
    scda.rc)
# SCDA guest hooks (menu_hooks, travel_trace, audio_trace, wait_trace, xma_xaudio) are not built:
# they override SC4 guest addresses, which are unrelated code in Conviction. Re-find before re-adding.
# Blacklist 360: pz_trace.cpp (Conviction guest hooks) is not built either; fov.cpp stays (overlay uses it, its
# GNames address 0x82F284D4 is Conviction's: re-find for Blacklist before the FOV option is turned on).
set_target_properties(scda PROPERTIES OUTPUT_NAME blacklist)
# BL_TRACY=ON: Tracy profiler client (external/tracy v0.11.1, BSD-3) + the BL_ZONE/BL_FRAME/... markers of
# include/perf.h. OFF (default): the markers compile to nothing. Connect tracy-profiler (same version) while the
# game runs; TRACY_ON_DEMAND = no cost until a profiler connects. docs/PERF.md.
option(BL_TRACY "Build with the Tracy profiler client" OFF)
if(BL_TRACY)
    target_sources(scda PRIVATE "${SCDA_ROOT}/external/tracy/public/TracyClient.cpp")
    target_include_directories(scda PRIVATE "${SCDA_ROOT}/external/tracy/public")
    target_compile_definitions(scda PRIVATE BL_TRACY TRACY_ENABLE TRACY_ON_DEMAND)
    target_link_libraries(scda PRIVATE ws2_32)
endif()
target_include_directories(scda PRIVATE include src)
target_link_libraries(scda PRIVATE scda_ppc scda_imgui scda_sdl gdiplus winhttp shell32 bcrypt dbghelp winmm d3d11 dxgi d3dcompiler xinput synchronization xaudio2 scda_xma cabinet)
# Recompiled code runs on the host stack; the main guest thread recurses deeply.
target_link_options(scda PRIVATE /STACK:0x4000000)
target_compile_definitions(scda PRIVATE SCDA_EXPECTED_IMAGE_SHA256="${SCDA_EXPECTED_IMAGE_SHA256}" NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)

# Tests: ctest --test-dir runtime/build
enable_testing()
add_executable(scda_tests tests/test_main.cpp tests/test_loader.cpp tests/test_watchdog.cpp tests/test_import_stub.cpp tests/test_video.cpp tests/test_pm4.cpp tests/test_command_processor.cpp tests/test_interrupts.cpp tests/test_fs.cpp tests/test_audio.cpp tests/test_xma.cpp tests/xma_fake_decoder.c tests/test_alloc_tracker.cpp tests/test_memory.cpp tests/test_module.cpp tests/test_thread_context.cpp tests/test_xam.cpp tests/test_time.cpp tests/test_shader_cache.cpp tests/test_draw.cpp tests/test_frame_queue.cpp tests/test_settings.cpp tests/test_d3d11_smoke.cpp tests/test_window_size.cpp tests/test_xenos_container.cpp tests/test_xenos_raw.cpp tests/test_shader_compiler.cpp tests/test_draw_state.cpp tests/test_input.cpp tests/test_prompts.cpp tests/test_launch.cpp tests/test_content.cpp tests/test_updater.cpp src/overlay.cpp src/achievements.cpp src/updater.cpp src/content.cpp src/input.cpp src/keybinds.cpp src/pad.cpp src/players.cpp src/prompts.cpp src/fov.cpp src/launch.cpp src/gpu/draw_state.cpp src/gpu/frame_capture.cpp src/gpu/shader_compiler.cpp src/gpu/xenos/shader_recompiler.cpp src/gpu/xenos/shader_recompiler_raw.cpp src/gpu/xenos/translate.cpp src/settings.cpp src/host_window.cpp src/gpu/d3d11_renderer.cpp src/gpu/smaa.cpp src/gpu/nis.cpp src/gpu/shader_cache.cpp src/gpu/draw.cpp src/guest_time.cpp src/thread_context.cpp src/xam.cpp src/kernel.cpp src/memory.cpp src/module.cpp src/fs.cpp src/audio.cpp src/xma.cpp src/interrupts.cpp src/video.cpp src/pm4.cpp src/command_processor.cpp src/loader.cpp src/watchdog.cpp src/import_stub.cpp src/title.cpp src/timeline.cpp "${SCDA_ROOT}/tools/stfs/stfs.cpp")
target_include_directories(scda_tests PRIVATE tests include src "${SCDA_ROOT}/tools/stfs" "${GENERATED}" "${XENON_ROOT}/thirdparty/simde")
target_compile_options(scda_tests PRIVATE /clang:-march=sandybridge)
target_link_libraries(scda_tests PRIVATE scda_imgui scda_sdl gdiplus winhttp shell32 bcrypt winmm d3d11 dxgi d3dcompiler xinput xaudio2 cabinet)
target_compile_definitions(scda_tests PRIVATE SCDA_EXPECTED_IMAGE_SHA256="${SCDA_EXPECTED_IMAGE_SHA256}" SCDA_TESTS SCDA_ROOT="${SCDA_ROOT}" NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
add_test(NAME scda_tests COMMAND scda_tests)

# XenosRecomp fork (MIT): fmt header-only from XenonRecomp's thirdparty.
foreach(t scda scda_tests)
    target_include_directories(${t} PRIVATE "${XENON_ROOT}/thirdparty/fmt/include")
    target_compile_definitions(${t} PRIVATE FMT_HEADER_ONLY SCDA_VERSION="${PROJECT_VERSION}" SCDA_UPDATE_REPO="${SCDA_UPDATE_REPO}" SCDA_RELEASE_BUILD=$<BOOL:${BL_RELEASE_BUILD}>)
endforeach()
