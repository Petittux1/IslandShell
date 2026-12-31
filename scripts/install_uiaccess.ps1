param(
    [switch]$SkipBuild,
    [switch]$Interactive,
    [ValidateSet('shell', 'app')]
    [string]$Mode = 'shell',
    [switch]$EnableTransparency,
    [switch]$RegisterDefaultFinder,
    [switch]$NoReboot,
    [switch]$Unbloat,
    [switch]$RestoreUnbloat,
    [switch]$SkipUnbloat
)

$ErrorActionPreference = 'Stop'

if ($Unbloat -and $RestoreUnbloat) {
    Write-Error "-Unbloat and -RestoreUnbloat are mutually exclusive."
    exit 1
}

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Error "install_uiaccess.ps1 must be run from an Administrator PowerShell (for LocalMachine cert store + C:\Program Files\MacIslandDock). Open an elevated PowerShell (e.g. Ctrl+Shift+Esc -> File -> Run new task -> powershell.exe with Admin checked) and re-run."
    exit 1
}

$parentDir = Split-Path -Parent $PSScriptRoot
$root = if ((Test-Path (Join-Path $PSScriptRoot 'MacIslandDock.exe')) -or
            (Test-Path (Join-Path $PSScriptRoot 'MacIslandDock_uiaccess.exe')) -or
            (Test-Path (Join-Path $PSScriptRoot 'MacFinder.exe'))) {
    $PSScriptRoot
} else {
    $parentDir
}
Get-ChildItem -Path $root -Recurse -File -ErrorAction SilentlyContinue | Unblock-File -ErrorAction SilentlyContinue
$buildDir = Join-Path $root 'build'
$installDir = Join-Path $env:ProgramFiles 'MacIslandDock'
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
    & (Join-Path $root 'build.ps1') -Target finder
    & (Join-Path $root 'build.ps1') -Target monitor
    & (Join-Path $root 'build.ps1') -Target terminal
    & (Join-Path $root 'build.ps1') -Target snip
    & (Join-Path $root 'build.ps1') -Target updater
}

$binDir = if (Test-Path (Join-Path $buildDir 'MacIslandDock_uiaccess.exe')) { $buildDir } else { $root }
$builtShell = Join-Path $binDir 'MacIslandDock_uiaccess.exe'
$builtLauncher = Join-Path $binDir 'MacIslandLauncher.exe'
$builtHookDll = Join-Path $binDir 'MacAnimHook.dll'
if (-not (Test-Path $builtShell)) { throw "Missing $builtShell" }
if (-not (Test-Path $builtLauncher)) { throw "Missing $builtLauncher" }

# Refuse stale binaries: a *_new.exe left by build.ps1, or (in a source checkout) exes older than the sources.
foreach ($name in @('MacFinder', 'MacActivityMonitor', 'MacTerminal', 'MacSnip', 'MacUpdater')) {
    $base = Join-Path $binDir "$name.exe"
    $new = Join-Path $binDir "${name}_new.exe"
    if ((Test-Path $new) -and (Test-Path $base) -and ((Get-Item $new).LastWriteTime -gt (Get-Item $base).LastWriteTime)) {
        throw "$new is newer than $name.exe. Close $name and rebuild."
    }
}
$srcDir = Join-Path $root 'src'
if ($binDir -eq $buildDir -and (Test-Path $srcDir)) {
    $newestSrc = (@(Get-ChildItem $srcDir -Recurse -File) + @(Get-Item (Join-Path $root 'tools\prepare_island_core.py')) |
        Measure-Object -Property LastWriteTime -Maximum).Maximum
    foreach ($name in @('MacIslandDock_uiaccess.exe', 'MacIslandLauncher.exe', 'MacAnimHook.dll', 'MacFinder.exe', 'MacActivityMonitor.exe', 'MacTerminal.exe', 'MacSnip.exe', 'MacUpdater.exe')) {
        $bin = Join-Path $binDir $name
        if ((Test-Path $bin) -and (Get-Item $bin).LastWriteTime -lt $newestSrc) {
            throw "$name is older than the sources. Re-run without -SkipBuild (or run .\build.ps1)."
        }
    }
}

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
$stageLauncher = Join-Path $env:TEMP 'MacIslandLauncher_staged.exe'
$stageHookDll = Join-Path $env:TEMP 'MacAnimHook_staged.dll'
$stageFinder = Join-Path $env:TEMP 'MacFinder_staged.exe'
$stageMonitor = Join-Path $env:TEMP 'MacActivityMonitor_staged.exe'
$stageTerminal = Join-Path $env:TEMP 'MacTerminal_staged.exe'
$stageSnip = Join-Path $env:TEMP 'MacSnip_staged.exe'
$stageUpdater = Join-Path $env:TEMP 'MacUpdater_staged.exe'
try {
    Copy-Item -Path $builtShell -Destination $stageShell -Force
    Unblock-File -Path $stageShell -ErrorAction SilentlyContinue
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
        Unblock-File -Path $stageShell -ErrorAction SilentlyContinue
        $res = Test-SignFile -FilePath $stageShell -CertObj $cert
    }

    if (-not $res.Ok) {
        throw "Authenticode signing failed after certificate regeneration. SetStatus=$($res.Sig.Status) ($($res.Sig.StatusMessage)); VerifyStatus=$($res.Verified.Status) ($($res.Verified.StatusMessage)). Program Files and Winlogon\Shell were NOT modified."
    }
    Write-Host "Staged shell signature verified: Status=$($res.Verified.Status), Thumbprint=$($res.Verified.SignerCertificate.Thumbprint)"

    $stagedExtras = @(
        @{ Name = 'MacIslandLauncher.exe'; Src = $builtLauncher; Stage = $stageLauncher; Required = $true },
        @{ Name = 'MacAnimHook.dll'; Src = $builtHookDll; Stage = $stageHookDll; Required = $false },
        @{ Name = 'MacFinder.exe'; Src = (Join-Path $binDir 'MacFinder.exe'); Stage = $stageFinder; Required = $false },
        @{ Name = 'MacActivityMonitor.exe'; Src = (Join-Path $binDir 'MacActivityMonitor.exe'); Stage = $stageMonitor; Required = $false },
        @{ Name = 'MacTerminal.exe'; Src = (Join-Path $binDir 'MacTerminal.exe'); Stage = $stageTerminal; Required = $false },
        @{ Name = 'MacSnip.exe'; Src = (Join-Path $binDir 'MacSnip.exe'); Stage = $stageSnip; Required = $false },
        @{ Name = 'MacUpdater.exe'; Src = (Join-Path $binDir 'MacUpdater.exe'); Stage = $stageUpdater; Required = $false }
    )
    foreach ($item in $stagedExtras) {
        if (-not (Test-Path $item.Src)) {
            if ($item.Required) { throw "Missing $($item.Src)" }
            continue
        }
        Copy-Item -Path $item.Src -Destination $item.Stage -Force
        Unblock-File -Path $item.Stage -ErrorAction SilentlyContinue
        Write-Host "Staging and signing $($item.Stage)..."
        $signRes = Test-SignFile -FilePath $item.Stage -CertObj $cert
        if (-not $signRes.Ok) {
            throw "Authenticode signing failed for $($item.Name). SetStatus=$($signRes.Sig.Status) ($($signRes.Sig.StatusMessage)); VerifyStatus=$($signRes.Verified.Status) ($($signRes.Verified.StatusMessage)). Program Files and Winlogon\Shell were NOT modified."
        }
        Write-Host "Staged $($item.Name) signature verified: Status=$($signRes.Verified.Status), Thumbprint=$($signRes.Verified.SignerCertificate.Thumbprint)"
    }

    # 4. Stop running MacIslandDock / helper processes before replacing Program Files binaries
    Get-Process MacActivityMonitor -ErrorAction SilentlyContinue | ForEach-Object { if ($_.CloseMainWindow()) { [void]$_.WaitForExit(3000) } }
    foreach ($procName in @('MacFinder', 'MacActivityMonitor', 'MacTerminal', 'MacSnip', 'MacUpdater', 'MacIslandLauncher')) {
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

    # 5. Deploy verified signed shell + launcher + hook DLL + helpers to Program Files\MacIslandDock\
    if (-not (Test-Path $installDir)) {
        New-Item -ItemType Directory -Path $installDir -Force | Out-Null
    }

    $destShell = Join-Path $installDir 'MacIslandDock.exe'
    $destLauncher = Join-Path $installDir 'MacIslandLauncher.exe'
    Replace-InstalledFile -SourcePath $stageShell -DestPath $destShell
    Unblock-File -Path $destShell -ErrorAction SilentlyContinue

    foreach ($item in $stagedExtras) {
        if (-not (Test-Path $item.Stage)) { continue }
        $dstPath = Join-Path $installDir $item.Name
        Replace-InstalledFile -SourcePath $item.Stage -DestPath $dstPath
        Unblock-File -Path $dstPath -ErrorAction SilentlyContinue
        $finalItemVerified = Get-AuthenticodeSignature -FilePath $dstPath
        if ($finalItemVerified.Status -ne 'Valid') {
            throw "Installed signature verification failed for $dstPath (Status=$($finalItemVerified.Status))."
        }
        $kb = [math]::Round((Get-Item $dstPath).Length / 1KB, 1)
        Write-Host "Installed $($item.Name) ($kb KB, Signature=$($finalItemVerified.Status))"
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
    foreach ($tmp in @($stageShell, $stageLauncher, $stageHookDll, $stageFinder, $stageMonitor, $stageTerminal, $stageSnip, $stageUpdater)) {
        if (Test-Path $tmp) { Remove-Item $tmp -Force -ErrorAction SilentlyContinue }
    }
}

# 7. Configure chosen mode (Shell replacement or App alongside Explorer)
$winlogonKey = 'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Winlogon'
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
if ($Mode -eq 'app') {
    if (Test-Path $winlogonKey) {
        Remove-ItemProperty -Path $winlogonKey -Name 'Shell' -ErrorAction SilentlyContinue
    }
    Set-ItemProperty -Path $runKey -Name 'MacIslandDock' -Type String -Value "`"$destShell`" --hide-taskbar"
    Write-Host "APP mode configured: HKCU\...\Run\MacIslandDock = `"$destShell`" --hide-taskbar (Winlogon\Shell restored)."
} else {
    Remove-ItemProperty -Path $runKey -Name 'MacIslandDock' -ErrorAction SilentlyContinue
    if (-not (Test-Path $winlogonKey)) {
        New-Item -Path $winlogonKey -Force | Out-Null
    }
    Set-ItemProperty -Path $winlogonKey -Name 'Shell' -Type String -Value "`"$destLauncher`" --shell"
    Write-Host "SHELL mode configured: HKCU\...\Winlogon\Shell = `"$destLauncher`" --shell"
}

# 7b. Check Windows Transparency Effects (EnableTransparency=0 forces flat opaque gray for Acrylic & Island Liquid Glass)
try {
    $persKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize'
    $etProp = Get-ItemProperty -Path $persKey -Name 'EnableTransparency' -ErrorAction SilentlyContinue
    if ($EnableTransparency -or ($null -ne $etProp -and [int]$etProp.EnableTransparency -eq 0 -and $Interactive)) {
        $doEnable = [bool]$EnableTransparency
        if (-not $doEnable -and $Interactive) {
            Write-Host ""
            Write-Host "WARNING: Windows Transparency Effects are currently OFF (EnableTransparency = 0)." -ForegroundColor Yellow
            Write-Host "         Acrylic and Dynamic Island Liquid Glass will appear as flat opaque gray until enabled." -ForegroundColor Yellow
            $ansTr = Read-Host "Enable Windows Transparency Effects now so Acrylic & Island Liquid Glass work? [Y/n]"
            $doEnable = [string]::IsNullOrWhiteSpace($ansTr) -or $ansTr -match '^(y|yes|o|oui)$'
        }
        if ($doEnable) {
            Set-ItemProperty -Path $persKey -Name 'EnableTransparency' -Type DWord -Value 1 -Force
            if (-not ('IslandShellThemeBroadcast' -as [type])) {
                Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class IslandShellThemeBroadcast {
    [DllImport("user32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    private static extern IntPtr SendMessageTimeout(
        IntPtr hWnd, uint Msg, UIntPtr wParam, string lParam,
        uint fuFlags, uint uTimeout, out UIntPtr lpdwResult);
    public static void Notify() {
        UIntPtr res;
        SendMessageTimeout(new IntPtr(0xffff), 0x001A, UIntPtr.Zero, "ImmersiveColorSet", 2, 500, out res);
    }
}
'@
            }
            [IslandShellThemeBroadcast]::Notify()
            Write-Host "Enabled Windows Transparency Effects." -ForegroundColor Green
        }
    } elseif ($null -ne $etProp -and [int]$etProp.EnableTransparency -eq 0) {
        Write-Host "WARNING: Windows Transparency Effects are OFF (EnableTransparency = 0)." -ForegroundColor Yellow
        Write-Host "         Tip: open Finder Settings -> Glass & Backdrop -> 'Enable now', or Windows Settings -> Personalization -> Colors -> Transparency effects." -ForegroundColor Yellow
    }
} catch {}

if ($RegisterDefaultFinder) {
    $finderScript = @(
        (Join-Path $PSScriptRoot 'toggle_default_finder.ps1'),
        (Join-Path $root 'scripts\toggle_default_finder.ps1'),
        (Join-Path $root 'toggle_default_finder.ps1')
    ) | Where-Object { Test-Path $_ } | Select-Object -First 1
    if ($finderScript) {
        try {
            & $finderScript -Mode register
        } catch {
            Write-Warning "Could not register MacFinder as default folder handler: $_"
        }
    }
}

Write-Host ""
Write-Host "Installation complete!"

# 8. Optional reversible Windows debloat (explicit opt-in only; never applied silently)
$debloatScript = @(
    (Join-Path $PSScriptRoot 'debloat.ps1'),
    (Join-Path $root 'scripts\debloat.ps1'),
    (Join-Path $root 'debloat.ps1')
) | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $SkipUnbloat) {
    if (-not $debloatScript) {
        if ($Unbloat -or $RestoreUnbloat) { Write-Warning "debloat.ps1 not found; skipping unbloat step." }
    } else {
        Write-Host ""
        & $debloatScript -Status
        $debloatApplied = Test-Path (Join-Path $env:ProgramData 'MacIslandDock\debloat-backup.json')
        $doDebloat = [bool]$Unbloat
        $doUndo = [bool]$RestoreUnbloat
        if ($Interactive -and -not ($Unbloat -or $RestoreUnbloat)) {
            Write-Host ""
            if ($debloatApplied) {
                $ansUndo = Read-Host "Restore Windows debloat to pre-debloat default? [y/N]"
                $doUndo = $ansUndo -match '^(y|yes|o|oui)$'
            } else {
                $ansDebloat = Read-Host "Apply Windows debloat (reversible)? [y/N]"
                $doDebloat = $ansDebloat -match '^(y|yes|o|oui)$'
            }
        }
        if ($doDebloat) {
            & $debloatScript -Apply
        } elseif ($doUndo) {
            & $debloatScript -Undo
        }
    }
}

if ($Interactive) {
    if (-not $RegisterDefaultFinder) {
        $finderScript = @(
            (Join-Path $PSScriptRoot 'toggle_default_finder.ps1'),
            (Join-Path $root 'scripts\toggle_default_finder.ps1'),
            (Join-Path $root 'toggle_default_finder.ps1')
        ) | Where-Object { Test-Path $_ } | Select-Object -First 1
        if ($finderScript) {
            Write-Host ""
            $ansFinder = Read-Host "Also set MacFinder as your default folder opener? [Y/n]"
            if ([string]::IsNullOrWhiteSpace($ansFinder) -or $ansFinder -match '^(y|yes|o|oui)$') {
                try {
                    & $finderScript -Mode register
                } catch {
                    Write-Warning "Could not register MacFinder as default folder handler: $_"
                }
            }
        }
    }
}

Write-Host ""
Write-Host "REBOOT IS REQUIRED so explorer.exe is cleanly replaced (bugs may persist until you restart)." -ForegroundColor Yellow
Write-Host "REDEMARRAGE REQUIS : redemarrez Windows pour remplacer proprement explorer.exe." -ForegroundColor Yellow
Write-Host "必须重新启动：请重启 Windows，以便干净地替换 explorer.exe。" -ForegroundColor Yellow

if ($Interactive -and -not $NoReboot) {
    Write-Host ""
    $ansReboot = Read-Host "Redémarrer maintenant ? [O/n]"
    if ([string]::IsNullOrWhiteSpace($ansReboot) -or $ansReboot -match '^(o|oui|y|yes)$') {
        Write-Host "Rebooting now..."
        Restart-Computer -Force
        exit 0
    }
}

if ($Mode -eq 'app') {
    Write-Host "APP mode ready. Launch now (a reboot is still required):"
    Write-Host "  Start-Process `"$destShell`" -ArgumentList '--hide-taskbar'"
} else {
    Write-Host "Or start immediately from a NON-elevated PowerShell (a reboot is still required later):"
    Write-Host "  Start-Process `"$destLauncher`" -ArgumentList '--shell', '--no-startup'"
}
