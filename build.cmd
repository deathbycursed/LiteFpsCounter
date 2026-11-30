@echo off
rem LiteFpsCounter build script (Visual Studio 2022 Build Tools + CMake + Ninja)
rem usage: build.cmd [Release^|Debug]
setlocal
set CONFIG=%~1
if "%CONFIG%"=="" set CONFIG=Release

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
  echo [error] Visual Studio C++ build tools not found.
  exit /b 1
)
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

cd /d "%~dp0"
rem Set LFC_BUILD_DIR to use a short build path when the source path is very long (MAX_PATH).
if defined LFC_BUILD_DIR (set "BDIR=%LFC_BUILD_DIR%\%CONFIG%") else (set "BDIR=%~dp0build\%CONFIG%")
cmake -S . -B "%BDIR%" -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% || exit /b 1
cmake --build "%BDIR%" || exit /b 1
echo.
echo Build OK: %BDIR%\LiteFpsCounter.exe
endlocal
