@echo off
setlocal
set "VSDIR=E:\Microsoft Visual Studio\2022\Professional"
call "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
set "PATH=%VSDIR%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
cd /d "%~dp0"
if not exist build_trace\build.ninja cmake -S . -B build_trace -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DRALLY_TRACE=ON || exit /b 1
cmake --build build_trace || exit /b 1
