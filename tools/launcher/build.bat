@echo off
rem Builds dist\BlacklistRecomp-Setup-<VERSION>.exe (installer + launcher) and the RecompLauncher zip.
rem Needs runtime\build\blacklist.exe (tools\build_runtime.bat with -DBL_RELEASE_BUILD=ON for a release)
rem and tools\xex_dump\xex_dump.exe (tools\xex_dump\build.bat). build.bat --no-ui: headless core only (tests).
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set PATH=C:\Program Files\LLVM\bin;%PATH%
cd /d "%~dp0"
set /p BL_VER=<..\..\VERSION
set /p BL_IMG=<..\..\config\expected_image.txt
set IMGUI=..\..\runtime\thirdparty\imgui
set UI=ui.cpp %IMGUI%\imgui.cpp %IMGUI%\imgui_draw.cpp %IMGUI%\imgui_tables.cpp %IMGUI%\imgui_widgets.cpp %IMGUI%\backends\imgui_impl_dx11.cpp %IMGUI%\backends\imgui_impl_win32.cpp
rem Controllers in the launcher: SDL3 (static, built by tools\build_runtime.bat) + the Windows libraries it needs.
set SDL_LIBS=..\..\runtime\build\SDL\SDL3-static.lib setupapi.lib imm32.lib version.lib oleaut32.lib cfgmgr32.lib hid.lib
if "%1"=="--no-ui" set UI=ui_stub.cpp
if "%1"=="--no-ui" set SDL_LIBS=
if not exist ..\..\dist mkdir ..\..\dist
rem The embedded game and xex_dump are LZMS-packed (pack.cpp): the setup stays under 100 MB (forge/GitLab upload limit).
clang-cl /nologo /O2 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS pack.cpp /Fe:pack.exe /link cabinet.lib >nul || exit /b 1
.\pack.exe ..\..\runtime\build\blacklist.exe blacklist.exe.lzms || exit /b 1
.\pack.exe ..\xex_dump\xex_dump.exe xex_dump.exe.lzms || exit /b 1
rc /nologo /fo launcher.res launcher.rc || exit /b 1
set OUT=..\..\dist\BlacklistRecomp-Setup-%BL_VER%.exe
clang-cl /nologo /O2 /std:c++20 /EHsc /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /DBL_VERSION=\"%BL_VER%\" /DBL_EXPECTED_IMAGE=\"%BL_IMG%\" /DIMGUI_IMPL_WIN32_DISABLE_GAMEPAD main.cpp core.cpp /I%IMGUI% /I..\..\external\SDL\include /I..\..\runtime\build\SDL\include-revision %UI% ..\stfs\stfs.cpp launcher.res /Fe:%OUT% /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib ole32.lib uuid.lib bcrypt.lib winhttp.lib advapi32.lib comdlg32.lib dwmapi.lib d3d11.lib dxgi.lib winmm.lib cabinet.lib %SDL_LIBS% || exit /b 1
del /q launcher.res *.obj pack.exe *.lzms 2>nul
echo Built %OUT%
rem RecompLauncher: the same program with recomplauncher.json next to it. Windows tar (bsdtar) on purpose:
rem Git's GNU tar earlier on PATH writes a tar archive under the .zip name.
if "%1"=="--no-ui" exit /b 0
copy /y ..\..\recomplauncher.json ..\..\dist\recomplauncher.json >nul || exit /b 1
copy /y %OUT% ..\..\dist\BlacklistRecomp-Setup.exe >nul
pushd ..\..\dist
del /q BlacklistRecomp-%BL_VER%-Windows-x64.zip 2>nul
"%SystemRoot%\System32\tar.exe" -a -c -f BlacklistRecomp-%BL_VER%-Windows-x64.zip BlacklistRecomp-Setup.exe recomplauncher.json || exit /b 1
del /q BlacklistRecomp-Setup.exe recomplauncher.json
popd
echo Built dist\BlacklistRecomp-%BL_VER%-Windows-x64.zip
