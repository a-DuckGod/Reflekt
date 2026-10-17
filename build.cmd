@echo off
rem Configure + build Reflekt with the MSVC x64 toolchain, CMake and Ninja.
rem Usage: build.cmd [extra cmake -D options]
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -find VC\Auxiliary\Build\vcvars64.bat`) do set "VCVARS=%%i"
if not defined VCVARS (
  echo Visual Studio 2022 C++ build tools not found.
  exit /b 1
)
call "%VCVARS%" >nul || exit /b 1
cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo %* || exit /b 1
cmake --build "%~dp0build" || exit /b 1
