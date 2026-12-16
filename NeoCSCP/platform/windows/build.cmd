@echo off
rem NeoCSCP Windows port: configure + build one machine (TEM-0420 slice 2).
rem Usage: build.cmd [machine]   (default machine: x1turbo)
rem The full log goes to build\build-<machine>-<stamp>.log (UTF-8); a copy of
rem the latest log is kept at build\build-<machine>.log (slice 2 log rotation:
rem every build keeps its own timestamped log, the history is never overwritten).
rem Requires: Visual Studio 2022 (MSVC), CMake >= 3.24, Python 3.
setlocal
cd /d %~dp0
set MACHINE=%1
if "%MACHINE%"=="" set MACHINE=x1turbo
if not exist build mkdir build
chcp 65001 >nul
for /f "usebackq delims=" %%t in (`powershell -noprofile -command "Get-Date -Format yyyyMMdd-HHmmss"`) do set STAMP=%%t
if "%STAMP%"=="" set STAMP=unknown-time
set LOG=build\build-%MACHINE%-%STAMP%.log
set LATEST=build\build-%MACHINE%.log
echo [neowin] machine=%MACHINE% stamp=%STAMP% > %LOG%
echo [neowin] configure: cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DNEOWIN_MACHINE=%MACHINE% >> %LOG%
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DNEOWIN_MACHINE=%MACHINE% >> %LOG% 2>&1
if errorlevel 1 (
  echo [neowin] CONFIGURE FAILED, see %LOG%
  copy /y %LOG% %LATEST% >nul
  exit /b 1
)
echo [neowin] build: cmake --build build --config Release --parallel >> %LOG%
cmake --build build --config Release --parallel >> %LOG% 2>&1
if errorlevel 1 (
  echo [neowin] BUILD FAILED, see %LOG%
  copy /y %LOG% %LATEST% >nul
  exit /b 1
)
copy /y %LOG% %LATEST% >nul
echo [neowin] OK, see %LOG% ^(latest copy: %LATEST%^)
