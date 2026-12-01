@echo off
rem Build TCSCC_Setup.exe. Needs fresh/runtime/build/tcscc.exe (fresh/tools/build_runtime.bat) and tools/xex_dump/xex_dump.exe (tools/xex_dump/build.bat) first.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set PATH=C:\Program Files\LLVM\bin;%PATH%
cd /d "%~dp0"
rem Version shown by the update prompt and stored in HKCU\Software\TCSCCRecomp: the release number
rem (project VERSION in fresh/runtime/CMakeLists.txt, the one the in-game updater compares; release
rem tag v<number>) + the short hash of fresh/, "-dirty" with uncommitted changes there.
set TCSCC_NUM=0.0.0
set TCSCC_HASH=dev
set TCSCC_DIRTY=
for /f "tokens=3" %%n in ('findstr /b /c:"project(TCSCCRecomp VERSION" "%~dp0..\..\fresh\runtime\CMakeLists.txt"') do set TCSCC_NUM=%%n
for /f %%v in ('git -C "%~dp0..\..\fresh" rev-parse --short HEAD') do set TCSCC_HASH=%%v
for /f %%d in ('git -C "%~dp0..\..\fresh" status --porcelain --untracked-files=no') do set TCSCC_DIRTY=-dirty
set TCSCC_VER=%TCSCC_NUM%+%TCSCC_HASH%%TCSCC_DIRTY%
echo Installer version %TCSCC_VER%
rc /nologo /fo installer.res installer.rc || exit /b 1
clang-cl /nologo /O2 /DTCSCC_VERSION=\"%TCSCC_VER%\" /std:c++20 /EHsc /MT /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS installer.cpp installer.res /Fe:TCSCC_Setup.exe /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib comctl32.lib comdlg32.lib shell32.lib ole32.lib uuid.lib bcrypt.lib windowscodecs.lib msimg32.lib uxtheme.lib advapi32.lib || exit /b 1
rem RecompLauncher: the portable zip, TCSCC_Setup.exe with recomplauncher.json next to it.
copy /y "%~dp0..\..\fresh\recomplauncher.json" recomplauncher.json >nul || exit /b 1
del /q TCSCC-Recomp-%TCSCC_NUM%-Windows-x64.zip 2>nul
tar -a -c -f TCSCC-Recomp-%TCSCC_NUM%-Windows-x64.zip TCSCC_Setup.exe recomplauncher.json || exit /b 1
del /q recomplauncher.json
echo Built TCSCC-Recomp-%TCSCC_NUM%-Windows-x64.zip
