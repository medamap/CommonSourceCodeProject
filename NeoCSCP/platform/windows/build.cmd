@echo off
rem NeoCSCP Windows port: configure + compile one machine (TEM-0420 slice 1).
rem Usage: build.cmd [machine]   (default machine: x1turbo)
rem The full log goes to build\build-<machine>.log (UTF-8).
rem Requires: Visual Studio 2022 (MSVC), CMake >= 3.24, Python 3.
setlocal
cd /d %~dp0
set MACHINE=%1
if "%MACHINE%"=="" set MACHINE=x1turbo
set LOG=build\build-%MACHINE%.log
if not exist build mkdir build
chcp 65001 >nul
echo [neowin] machine=%MACHINE% > %LOG%
echo [neowin] configure: cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DNEOWIN_MACHINE=%MACHINE% >> %LOG%
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DNEOWIN_MACHINE=%MACHINE% >> %LOG% 2>&1
if errorlevel 1 (
  echo [neowin] CONFIGURE FAILED, see %LOG%
  exit /b 1
)
echo [neowin] build: cmake --build build --config Release --parallel >> %LOG%
cmake --build build --config Release --parallel >> %LOG% 2>&1
if errorlevel 1 (
  echo [neowin] BUILD FAILED, see %LOG%
  exit /b 1
)
echo [neowin] OK, see %LOG%
