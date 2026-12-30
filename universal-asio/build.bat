@echo off
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x64 -vcvars_ver=14.44 >nul 2>&1
if not exist build mkdir build
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1
cmake --build build
if errorlevel 1 exit /b 1
build\bin\UsbDescriptorTest.exe
if errorlevel 1 exit /b 1
build\bin\AsioComTest.exe build\bin\UniversalAsio64.dll
if errorlevel 1 exit /b 1
echo BUILD OK
