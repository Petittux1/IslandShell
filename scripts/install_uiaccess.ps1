param(
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Error "install_uiaccess.ps1 must be run from an Administrator PowerShell (for LocalMachine cert store + C:\Program Files\MacIslandDock). Open an elevated PowerShell (e.g. Ctrl+Shift+Esc -> File -> Run new task -> powershell.exe with Admin checked) and re-run."
    exit 1
}

$root = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $root 'build'
$installDir = 'C:\Program Files\MacIslandDock'
$certSubject = 'CN=MacIslandDock Local UIAccess'

if (-not $SkipBuild) {
    Write-Host "Building UIAccess shell and launcher..."
    & (Join-Path $root 'build.ps1') -Target shell -OutputName 'MacIslandDock_uiaccess.exe' -UiAccess
    if (-not (Test-Path (Join-Path $buildDir 'MacFinder.exe'))) {
        & (Join-Path $root 'build.ps1') -Target finder
    }
    if (-not (Test-Path (Join-Path $buildDir 'MacActivityMonitor.exe'))) {
        & (Join-Path $root 'build.ps1') -Target monitor
    }
}

$builtShell = Join-Path $buildDir 'MacIslandDock_uiaccess.exe'
$builtLauncher = Join-Path $buildDir 'MacIslandLauncher.exe'
if (-not (Test-Path $builtShell)) { throw "Missing $builtShell" }
if (-not (Test-Path $builtLauncher)) { throw "Missing $builtLauncher" }

# 1. Create or reuse self-signed code-signing cert in LocalMachine\My
$now = Get-Date
$cert = Get-ChildItem 'Cert:\LocalMachine\My' |
    Where-Object { $_.Subject -eq $certSubject -and $_.HasPrivateKey -and $_.NotAfter -gt $now.AddDays(30) } |
    Sort-Object NotAfter -Descending |
    Select-Object -First 1

if (-not $cert) {
    Write-Host "Creating self-signed Code Signing certificate ($certSubject)..."
    $cert = New-SelfSignedCertificate `
        -Type CodeSigningCert `
        -Subject $certSubject `
        -CertStoreLocation 'Cert:\LocalMachine\My' `
        -NotAfter $now.AddYears(10)
} else {
    Write-Host "Reusing existing certificate $($cert.Thumbprint) (expires $($cert.NotAfter.ToString('yyyy-MM-dd')))."
}

# 2. Trust public cert in LocalMachine\Root and LocalMachine\TrustedPublisher
$tmpCer = Join-Path $env:TEMP 'MacIslandDock_UIAccess.cer'
try {
    Export-Certificate -Cert $cert -FilePath $tmpCer -Force | Out-Null
    foreach ($storePath in @('Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher')) {
        $existing = Get-ChildItem $storePath | Where-Object { $_.Thumbprint -eq $cert.Thumbprint }
        if (-not $existing) {
            Import-Certificate -FilePath $tmpCer -CertStoreLocation $storePath | Out-Null
            Write-Host "Imported certificate into $storePath"
        }
    }
} finally {
    if (Test-Path $tmpCer) { Remove-Item $tmpCer -Force -ErrorAction SilentlyContinue }
}

# 3. Stop running MacIslandDock / helper processes before replacing Program Files binaries
foreach ($procName in @('MacFinder', 'MacActivityMonitor')) {
    if (Get-Process -Name $procName -ErrorAction SilentlyContinue) {
        Stop-Process -Name $procName -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 300
    }
}

$runningDock = Get-Process -Name 'MacIslandDock' -ErrorAction SilentlyContinue
if ($runningDock) {
    Write-Host "Stopping running MacIslandDock..."
    $quitTarget = ($runningDock | Select-Object -First 1).Path
    if ($quitTarget -and (Test-Path $quitTarget)) {
        Start-Process -FilePath $quitTarget -ArgumentList '--quit' -Wait
    }
    for ($i = 0; $i -lt 20; $i++) {
        Start-Sleep -Milliseconds 500
        if (-not (Get-Process -Name 'MacIslandDock' -ErrorAction SilentlyContinue)) { break }
    }
    if (Get-Process -Name 'MacIslandDock' -ErrorAction SilentlyContinue) {
        Stop-Process -Name 'MacIslandDock' -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 500
    }
}

# 4. Deploy binaries to C:\Program Files\MacIslandDock\
if (-not (Test-Path $installDir)) {
    New-Item -ItemType Directory -Path $installDir -Force | Out-Null
}

$destShell = Join-Path $installDir 'MacIslandDock.exe'
$destLauncher = Join-Path $installDir 'MacIslandLauncher.exe'
Copy-Item -Path $builtShell -Destination $destShell -Force
Copy-Item -Path $builtLauncher -Destination $destLauncher -Force

foreach ($extra in @('MacFinder.exe', 'MacActivityMonitor.exe')) {
    $srcExtra = Join-Path $buildDir $extra
    if (Test-Path $srcExtra) {
        Copy-Item -Path $srcExtra -Destination (Join-Path $installDir $extra) -Force
    }
}

# 5. Authenticode-sign MacIslandDock.exe and verify Valid status before updating Winlogon\Shell
Write-Host "Signing $destShell..."
$sig = Set-AuthenticodeSignature -FilePath $destShell -Certificate $cert -HashAlgorithm SHA256
$verified = Get-AuthenticodeSignature -FilePath $destShell
if ($verified.Status -ne 'Valid') {
    throw "Authenticode signature verification failed for $destShell (Status=$($verified.Status), Message=$($verified.StatusMessage)). Winlogon\Shell was NOT modified."
}
Write-Host "Signature verified: Status=$($verified.Status), Thumbprint=$($verified.SignerCertificate.Thumbprint)"

# 6. Update HKCU Winlogon\Shell to MacIslandLauncher.exe --shell
$winlogonKey = 'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Winlogon'
if (-not (Test-Path $winlogonKey)) {
    New-Item -Path $winlogonKey -Force | Out-Null
}
Set-ItemProperty -Path $winlogonKey -Name 'Shell' -Type String -Value "`"$destLauncher`" --shell"
Write-Host "Updated HKCU\...\Winlogon\Shell = `"$destLauncher`" --shell"

Write-Host ""
Write-Host "Installation complete!"
Write-Host "To start the UIAccess shell right now from a NON-elevated PowerShell (so it runs at Medium + UIAccess):"
Write-Host "  Start-Process `"$destLauncher`" -ArgumentList '--shell', '--no-startup'"
