@echo off
setlocal EnableExtensions

title IslandShell - Restore Stock Windows Explorer

set "TOGGLE=%~dp0scripts\toggle_shell.ps1"
if not exist "%TOGGLE%" set "TOGGLE=%~dp0toggle_shell.ps1"
if not exist "%TOGGLE%" (
    echo.
    echo [ERROR] Could not find scripts\toggle_shell.ps1.
    echo Please run Restore-Windows.cmd from inside the extracted IslandShell folder.
    echo.
    pause
    exit /b 1
)

echo.
echo === Restoring Stock Windows 11 Explorer ===
echo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%TOGGLE%" -Mode stock
set "RC=%errorlevel%"

set "FINDER=%~dp0scripts\toggle_default_finder.ps1"
if not exist "%FINDER%" set "FINDER=%~dp0toggle_default_finder.ps1"
if exist "%FINDER%" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%FINDER%" -Mode unregister >nul 2>&1
)

echo.
if "%RC%"=="0" (
    echo Stock Windows 11 Explorer has been restored!
    set "ANS="
    set /p "ANS=Sign out now to return to Windows Explorer? [y/N]: "
    if /i "%ANS%"=="y" start "" logoff.exe
    if /i "%ANS%"=="yes" start "" logoff.exe
    if /i "%ANS%"=="o" start "" logoff.exe
    if /i "%ANS%"=="oui" start "" logoff.exe
) else (
    echo [ERROR] Restore failed with exit code %RC%.
)
echo.
pause
exit /b %RC%
