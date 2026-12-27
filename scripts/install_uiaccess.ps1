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

function Install-TrustCert {
    param([Parameter(Mandatory = $true)]$CertObj)
    $tmpCer = Join-Path $env:TEMP 'MacIslandDock_UIAccess.cer'
    try {
        Export-Certificate -Cert $CertObj -FilePath $tmpCer -Force | Out-Null
        foreach ($storePath in @('Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher')) {
            $existing = Get-ChildItem $storePath | Where-Object { $_.Thumbprint -eq $CertObj.Thumbprint }
            if (-not $existing) {
                Import-Certificate -FilePath $tmpCer -CertStoreLocation $storePath | Out-Null
                Write-Host "Imported certificate $($CertObj.Thumbprint) into $storePath"
            }
        }
    } finally {
        if (Test-Path $tmpCer) { Remove-Item $tmpCer -Force -ErrorAction SilentlyContinue }
    }
}

function Test-SignFile {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [Parameter(Mandatory = $true)]$CertObj
    )
    $sig = $null
    $verified = $null
    for ($attempt = 1; $attempt -le 3; $attempt++) {
        $sig = Set-AuthenticodeSignature -FilePath $FilePath -Certificate $CertObj -HashAlgorithm SHA256 -ErrorAction Continue
        $verified = Get-AuthenticodeSignature -FilePath $FilePath
        if ($verified.Status -eq 'Valid') {
            return @{ Ok = $true; Sig = $sig; Verified = $verified }
        }
        if ($attempt -lt 3) {
            Start-Sleep -Milliseconds 600
        }
    }
    return @{ Ok = $false; Sig = $sig; Verified = $verified }
}

function Replace-InstalledFile {
    param(
        [Parameter(Mandatory = $true)][string]$SourcePath,
        [Parameter(Mandatory = $true)][string]$DestPath
    )
    Get-ChildItem -Path "$DestPath.old*" -ErrorAction SilentlyContinue |
        Remove-Item -Force -ErrorAction SilentlyContinue

    $oldPath = $null
    if (Test-Path $DestPath) {
        # Rename to a unique timestamped name before copying; NTFS allows renaming user-mapped binaries.
        $oldPath = "$DestPath.old." + [DateTime]::UtcNow.Ticks
        Move-Item -Path $DestPath -Destination $oldPath -Force
    }

    Copy-Item -Path $SourcePath -Destination $DestPath -Force

    if ($oldPath -and (Test-Path $oldPath)) {
        Remove-Item -Path $oldPath -Force -ErrorAction SilentlyContinue
        if (Test-Path $oldPath) {
            Start-Sleep -Milliseconds 150
            Remove-Item -Path $oldPath -Force -ErrorAction SilentlyContinue
        }
    }
}

if (-not $SkipBuild) {
    Write-Host "Building UIAccess shell, launcher, and MacAnimHook.dll..."
    & (Join-Path $root 'build.ps1') -Target shell -OutputName 'MacIslandDock_uiaccess.exe' -UiAccess
    if (-not (Test-Path (Join-Path $buildDir 'MacFinder.exe'))) {
        & (Join-Path $root 'build.ps1') -Target finder
    }
    if (-not (Test-Path (Join-Path $buildDir 'MacActivityMonitor.exe'))) {
        & (Join-Path $root 'build.ps1') -Target monitor
    }
}

$binDir = if (Test-Path (Join-Path $buildDir 'MacIslandDock_uiaccess.exe')) { $buildDir } else { $root }
$builtShell = Join-Path $binDir 'MacIslandDock_uiaccess.exe'
$builtLauncher = Join-Path $binDir 'MacIslandLauncher.exe'
$builtHookDll = Join-Path $binDir 'MacAnimHook.dll'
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
        -Provider 'Microsoft Enhanced RSA and AES Cryptographic Provider' `
        -KeySpec Signature `
        -NotAfter $now.AddYears(10)
} else {
    Write-Host "Reusing existing certificate $($cert.Thumbprint) (expires $($cert.NotAfter.ToString('yyyy-MM-dd')))."
}

# 2. Trust public cert in LocalMachine\Root and LocalMachine\TrustedPublisher
Install-TrustCert -CertObj $cert

# 3. Stage & Authenticode-sign BEFORE stopping the running shell or touching Program Files
$stageShell = Join-Path $env:TEMP 'MacIslandDock_staged.exe'
$stageHookDll = Join-Path $env:TEMP 'MacAnimHook_staged.dll'
try {
    Copy-Item -Path $builtShell -Destination $stageShell -Force
    Write-Host "Staging and signing $stageShell..."
    $res = Test-SignFile -FilePath $stageShell -CertObj $cert

    if (-not $res.Ok) {
        Write-Warning "Signing failed with cert $($cert.Thumbprint): SetStatus=$($res.Sig.Status) ($($res.Sig.StatusMessage)), VerifyStatus=$($res.Verified.Status) ($($res.Verified.StatusMessage)). Regenerating certificate..."
        $cert = New-SelfSignedCertificate `
            -Type CodeSigningCert `
            -Subject $certSubject `
            -CertStoreLocation 'Cert:\LocalMachine\My' `
            -Provider 'Microsoft Enhanced RSA and AES Cryptographic Provider' `
            -KeySpec Signature `
            -NotAfter $now.AddYears(10)
        Write-Host "Created replacement certificate $($cert.Thumbprint)."
        Install-TrustCert -CertObj $cert
        Copy-Item -Path $builtShell -Destination $stageShell -Force
        $res = Test-SignFile -FilePath $stageShell -CertObj $cert
    }

    if (-not $res.Ok) {
        throw "Authenticode signing failed after certificate regeneration. SetStatus=$($res.Sig.Status) ($($res.Sig.StatusMessage)); VerifyStatus=$($res.Verified.Status) ($($res.Verified.StatusMessage)). Program Files and Winlogon\Shell were NOT modified."
    }
    Write-Host "Staged shell signature verified: Status=$($res.Verified.Status), Thumbprint=$($res.Verified.SignerCertificate.Thumbprint)"

    $haveHookDll = Test-Path $builtHookDll
    if ($haveHookDll) {
        Copy-Item -Path $builtHookDll -Destination $stageHookDll -Force
        Write-Host "Staging and signing $stageHookDll..."
        $hookRes = Test-SignFile -FilePath $stageHookDll -CertObj $cert
        if (-not $hookRes.Ok) {
            throw "Authenticode signing failed for MacAnimHook.dll. SetStatus=$($hookRes.Sig.Status) ($($hookRes.Sig.StatusMessage)); VerifyStatus=$($hookRes.Verified.Status) ($($hookRes.Verified.StatusMessage)). Program Files and Winlogon\Shell were NOT modified."
        }
        Write-Host "Staged hook DLL signature verified: Status=$($hookRes.Verified.Status), Thumbprint=$($hookRes.Verified.SignerCertificate.Thumbprint)"
    }

    # 4. Stop running MacIslandDock / helper processes before replacing Program Files binaries
    foreach ($procName in @('MacFinder', 'MacActivityMonitor', 'MacIslandLauncher')) {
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
            for ($i = 0; $i -lt 10; $i++) {
                Start-Sleep -Milliseconds 500
                if (-not (Get-Process -Name 'MacIslandDock' -ErrorAction SilentlyContinue)) { break }
            }
        }
        Start-Sleep -Milliseconds 300
    }

    # 5. Deploy verified signed shell + launcher + hook DLL + helpers to C:\Program Files\MacIslandDock\
    if (-not (Test-Path $installDir)) {
        New-Item -ItemType Directory -Path $installDir -Force | Out-Null
    }

    $destShell = Join-Path $installDir 'MacIslandDock.exe'
    $destLauncher = Join-Path $installDir 'MacIslandLauncher.exe'
    Replace-InstalledFile -SourcePath $stageShell -DestPath $destShell
    Replace-InstalledFile -SourcePath $builtLauncher -DestPath $destLauncher

    if ($haveHookDll) {
        $destHookDll = Join-Path $installDir 'MacAnimHook.dll'
        Replace-InstalledFile -SourcePath $stageHookDll -DestPath $destHookDll
        $finalHookVerified = Get-AuthenticodeSignature -FilePath $destHookDll
        if ($finalHookVerified.Status -ne 'Valid') {
            throw "Installed signature verification failed for $destHookDll (Status=$($finalHookVerified.Status))."
        }
        Write-Host "Installed MacAnimHook.dll signature verified: Status=$($finalHookVerified.Status)"
    }

    foreach ($extra in @('MacFinder.exe', 'MacActivityMonitor.exe')) {
        $srcExtra = Join-Path $binDir $extra
        if (Test-Path $srcExtra) {
            $dstExtra = Join-Path $installDir $extra
            Replace-InstalledFile -SourcePath $srcExtra -DestPath $dstExtra
            $kb = [math]::Round((Get-Item $dstExtra).Length / 1KB, 1)
            Write-Host "Installed $extra ($kb KB)"
        }
    }

    $srcIcons = @(
        (Join-Path $root 'assets\icons\macos'),
        (Join-Path $root 'icons\macos')
    ) | Where-Object { Test-Path $_ } | Select-Object -First 1
    if ($srcIcons) {
        $dstIcons = Join-Path $installDir 'icons\macos'
        New-Item -ItemType Directory -Path $dstIcons -Force | Out-Null
        Copy-Item -Path (Join-Path $srcIcons '*') -Destination $dstIcons -Recurse -Force
        Write-Host "Installed macOS icon pack to $dstIcons"
    }

    # 6. Re-verify installed shell signature before updating Winlogon\Shell
    $finalVerified = Get-AuthenticodeSignature -FilePath $destShell
    if ($finalVerified.Status -ne 'Valid') {
        throw "Installed signature verification failed for $destShell (Status=$($finalVerified.Status), Message=$($finalVerified.StatusMessage)). Winlogon\Shell was NOT modified."
    }
    Write-Host "Installed signature verified: Status=$($finalVerified.Status), Thumbprint=$($finalVerified.SignerCertificate.Thumbprint)"
} finally {
    if (Test-Path $stageShell) { Remove-Item $stageShell -Force -ErrorAction SilentlyContinue }
    if (Test-Path $stageHookDll) { Remove-Item $stageHookDll -Force -ErrorAction SilentlyContinue }
}

# 7. Update HKCU Winlogon\Shell to MacIslandLauncher.exe --shell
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
