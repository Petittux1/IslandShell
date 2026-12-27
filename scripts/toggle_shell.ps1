param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('app', 'shell', 'stock')]
    [string]$Mode
)

$ErrorActionPreference = 'Stop'
$parentDir = Split-Path -Parent $PSScriptRoot
$root = if ((Test-Path (Join-Path $PSScriptRoot 'MacIslandDock.exe')) -or
            (Test-Path (Join-Path $PSScriptRoot 'MacIslandDock_uiaccess.exe')) -or
            (Test-Path (Join-Path $PSScriptRoot 'MacFinder.exe'))) {
    $PSScriptRoot
} else {
    $parentDir
}
$pfDir = Join-Path $env:ProgramFiles 'MacIslandDock'
$pfLauncher = Join-Path $pfDir 'MacIslandLauncher.exe'
$pfExe = Join-Path $pfDir 'MacIslandDock.exe'

$candidates = @(
    $pfExe,
    (Join-Path $root 'MacIslandDock.exe'),
    (Join-Path $root 'build\MacIslandDock.exe')
)
$exe = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $exe) {
    throw "MacIslandDock.exe was not found in Program Files, next to scripts\, or under build\. Extract the release package or run build.ps1 first."
}
$shellTarget = if (Test-Path $pfLauncher) { $pfLauncher } else { $exe }

$winlogonKey = 'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Winlogon'
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'

switch ($Mode) {
    'app' {
        if (Test-Path $winlogonKey) {
            Remove-ItemProperty -Path $winlogonKey -Name 'Shell' -ErrorAction SilentlyContinue
        }
        Set-ItemProperty -Path $runKey -Name 'MacIslandDock' -Type String -Value "`"$exe`" --hide-taskbar"
        Write-Host "APP mode configured: boots with stock Windows Explorer + `"$exe`" --hide-taskbar (Winlogon\Shell restored)."
    }
    'shell' {
        Remove-ItemProperty -Path $runKey -Name 'MacIslandDock' -ErrorAction SilentlyContinue
        if (-not (Test-Path $winlogonKey)) {
            New-Item -Path $winlogonKey -Force | Out-Null
        }
        Set-ItemProperty -Path $winlogonKey -Name 'Shell' -Type String -Value "`"$shellTarget`" --shell"
        Write-Host "SHELL mode configured: HKCU\...\Winlogon\Shell = `"$shellTarget`" --shell."
        Write-Host "Sign out and sign back in (or reboot) to apply."
        Write-Host "Emergency recovery: press Ctrl+Shift+Esc -> Taskmgr.exe -> File -> Run new task -> explorer.exe"
    }
    'stock' {
        if (Test-Path $winlogonKey) {
            Remove-ItemProperty -Path $winlogonKey -Name 'Shell' -ErrorAction SilentlyContinue
        }
        Remove-ItemProperty -Path $runKey -Name 'MacIslandDock' -ErrorAction SilentlyContinue
        Write-Host "STOCK mode restored: default Windows 11 explorer.exe shell. Sign out and sign back in (or reboot) if currently in shell mode."
    }
}
