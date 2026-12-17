@echo off
rem NeoCSCP Windows port: configure + build one machine (TEM-0420 slice 2).
rem TEM-0421 slice 1: optional scope arg; core builds only neowin_core +
rem neowin_common (no link) for the machine-2 survey, all (default) builds
rem every target including neowin_<machine>.exe as before.
rem Usage: build.cmd [machine] [scope]   (default machine: x1turbo, default scope: all)
rem The full log goes to build\build-<machine>-<stamp>.log (UTF-8); a copy of
rem the latest log is kept at build\build-<machine>.log (slice 2 log rotation:
rem every build keeps its own timestamped log, the history is never overwritten).
rem Requires: Visual Studio 2022 (MSVC), CMake >= 3.24, Python 3.
setlocal
cd /d %~dp0
set MACHINE=%1
if "%MACHINE%"=="" set MACHINE=x1turbo
set SCOPE=%2
if "%SCOPE%"=="" set SCOPE=all
if not exist build mkdir build
chcp 65001 >nul
for /f "usebackq delims=" %%t in (`powershell -noprofile -command "Get-Date -Format yyyyMMdd-HHmmss"`) do set STAMP=%%t
if "%STAMP%"=="" set STAMP=unknown-time
set LOG=build\build-%MACHINE%-%STAMP%.log
set LATEST=build\build-%MACHINE%.log
echo [neowin] machine=%MACHINE% scope=%SCOPE% stamp=%STAMP% > %LOG%
echo [neowin] configure: cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DNEOWIN_MACHINE=%MACHINE% >> %LOG%
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DNEOWIN_MACHINE=%MACHINE% >> %LOG% 2>&1
if errorlevel 1 (
  echo [neowin] CONFIGURE FAILED, see %LOG%
  copy /y %LOG% %LATEST% >nul
  exit /b 1
)
if /i "%SCOPE%"=="core" (
  echo [neowin] build: cmake --build build --config Release --parallel --target neowin_core neowin_common >> %LOG%
  cmake --build build --config Release --parallel --target neowin_core neowin_common >> %LOG% 2>&1
) else (
  echo [neowin] build: cmake --build build --config Release --parallel >> %LOG%
  cmake --build build --config Release --parallel >> %LOG% 2>&1
)
if errorlevel 1 (
  echo [neowin] BUILD FAILED, see %LOG%
  copy /y %LOG% %LATEST% >nul
  exit /b 1
)
copy /y %LOG% %LATEST% >nul
echo [neowin] OK, see %LOG% ^(latest copy: %LATEST%^)
