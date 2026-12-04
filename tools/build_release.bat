@echo off
rem Release build: blacklist.exe with the startup update check (BL_RELEASE_BUILD=ON), then the
rem installer/launcher (dist\BlacklistRecomp-Setup-<VERSION>.exe and the RecompLauncher zip).
rem Dev builds go back to BL_RELEASE_BUILD=OFF afterwards. Publish with tools/publish.sh <VERSION> <notes.md>.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set PATH=C:\Program Files\LLVM\bin;%PATH%
cd /d "%~dp0..\runtime"
cmake -S . -B build -DBL_RELEASE_BUILD=ON >nul || exit /b 1
cmake --build build --target scda || goto :fail
call "%~dp0launcher\build.bat" || goto :fail
cmake -S . -B build -DBL_RELEASE_BUILD=OFF >nul
echo Release build done. The next tools\build_runtime.bat builds a dev blacklist.exe again.
exit /b 0
:fail
cmake -S . -B build -DBL_RELEASE_BUILD=OFF >nul
exit /b 1
