@echo off
setlocal EnableExtensions

title IslandShell - Full Shell Installer

set "SCRIPT=%~dp0scripts\install_uiaccess.ps1"
if not exist "%SCRIPT%" set "SCRIPT=%~dp0install_uiaccess.ps1"
if not exist "%SCRIPT%" (
    echo.
    echo [ERROR] Could not find scripts\install_uiaccess.ps1.
    echo Please extract the ENTIRE ZIP archive first ^(Right-click ZIP -^> Extract All^),
    echo then double-click Install-IslandShell.cmd from the extracted folder.
    echo.
    pause
    exit /b 1
)

net session >nul 2>&1
if not %errorlevel%==0 (
    echo Requesting Administrator permission to install IslandShell...
    set "SELF=%~f0"
    powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath $env:SELF -Verb RunAs"
    exit /b %errorlevel%
)

echo.
echo === IslandShell Full Shell Installer ===
echo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT%" -SkipBuild -Interactive
set "RC=%errorlevel%"
echo.
if not "%RC%"=="0" (
    echo [ERROR] Installation failed with exit code %RC%.
)
pause
exit /b %RC%
