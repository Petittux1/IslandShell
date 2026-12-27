param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('register', 'unregister', 'status')]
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
$candidates = @(
    (Join-Path $root 'MacFinder.exe'),
    (Join-Path $root 'build\MacFinder.exe'),
    (Join-Path $env:ProgramFiles 'MacIslandDock\MacFinder.exe')
)
$exe = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $exe) {
    throw "MacFinder.exe not found. Run build.ps1 -Target finder first."
}

switch ($Mode) {
    'register' {
        $p = Start-Process -FilePath $exe -ArgumentList '--register-default' -Wait -PassThru
        if ($p.ExitCode -eq 0) {
            Write-Host "MacFinder registered as per-user default folder handler: $exe"
        } else {
            throw "Failed to register MacFinder (exit $($p.ExitCode))."
        }
    }
    'unregister' {
        $p = Start-Process -FilePath $exe -ArgumentList '--unregister-default' -Wait -PassThru
        if ($p.ExitCode -eq 0) {
            Write-Host "Default Windows Explorer folder handler restored."
        } else {
            throw "Failed to unregister MacFinder (exit $($p.ExitCode))."
        }
    }
    'status' {
        $p = Start-Process -FilePath $exe -ArgumentList '--status-default' -Wait -PassThru
        if ($p.ExitCode -eq 0) {
            Write-Host "Status: MacFinder IS currently registered as the default folder handler."
        } else {
            Write-Host "Status: MacFinder is NOT currently registered as the default folder handler."
        }
    }
}
