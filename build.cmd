@echo off
rem Windows x86 build: MSVC (vcvars32) + CMake + Ninja -> build\rally.exe
rem Set VSDIR if Visual Studio 2022 is installed somewhere else.
setlocal
if "%VSDIR%"=="" set "VSDIR=E:\Microsoft Visual Studio\2022\Professional"
if exist "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" goto have_vs
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -property installationPath`) do set "VSDIR=%%i"
:have_vs
call "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
set "PATH=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
cd /d "%~dp0"
if not exist build\build.ninja cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo || exit /b 1
cmake --build build %* || exit /b 1
