# Removes IslandShell completely: programs, settings, and what the installer set up.
#   .\scripts\uninstall.ps1 -DryRun   list what would be removed, change nothing
#   .\scripts\uninstall.ps1           asks you to type UNINSTALL (Administrator PowerShell)
# Only IslandShell's own folders, registry keys and certificate are touched.
param([switch]$DryRun)

$ErrorActionPreference = 'Stop'
$installDir = Join-Path $env:ProgramFiles 'MacIslandDock'
$certSubject = 'CN=MacIslandDock Local UIAccess'
$winlogonKey = 'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Winlogon'
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$appKey = 'HKCU:\Software\MacIslandDock'
$processes = @('MacIslandDock', 'MacIslandDock_uiaccess', 'MacIslandLauncher', 'MacFinder', 'MacActivityMonitor', 'MacTerminal')

$isAdmin = (New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $DryRun) {
    if (-not $isAdmin) { throw 'Run from an Administrator PowerShell (certificates and Program Files), or use -DryRun.' }
    Write-Host 'This permanently deletes IslandShell AND all its settings for this Windows account.'
    if ((Read-Host 'Type UNINSTALL to continue') -cne 'UNINSTALL') { Write-Host 'Cancelled, nothing changed.'; exit 1 }
}

$failed = @()
function Step([string]$What, [scriptblock]$Action) {
    if ($DryRun) { Write-Host "[dry-run] would $What"; return }
    Write-Host $What
    try { & $Action } catch { $script:failed += "$What : $_"; Write-Warning "$_" }
}

# 1. Stock shell and startup entry first, so a later failure still leaves a usable Windows.
$shell = (Get-ItemProperty $winlogonKey -Name Shell -ErrorAction SilentlyContinue).Shell
if ($shell -match 'MacIsland') { Step "restore Explorer as shell (remove HKCU Winlogon\Shell = $shell)" { Remove-ItemProperty $winlogonKey -Name Shell } }
$run = (Get-ItemProperty $runKey -Name MacIslandDock -ErrorAction SilentlyContinue).MacIslandDock
if ($run) { Step "remove startup entry HKCU Run\MacIslandDock = $run" { Remove-ItemProperty $runKey -Name MacIslandDock } }

# 2. Default folder handler (needs MacFinder.exe, so before the files go).
# Only while folders still open in MacFinder: a handler chosen since is left alone.
# A failure stops here, so MacFinder is never deleted while folders point at it.
$folderCmdKey = 'HKCU:\Software\Classes\Folder\shell\open\command'
function Test-FinderIsDefault { (Get-ItemProperty $folderCmdKey -ErrorAction SilentlyContinue).'(default)' -match 'MacFinder' }
if (Test-FinderIsDefault) {
    $finder = @((Join-Path $installDir 'MacFinder.exe'), (Join-Path $PSScriptRoot '..\MacFinder.exe'),
        (Join-Path $PSScriptRoot '..\build\MacFinder.exe'), (Join-Path $PSScriptRoot 'MacFinder.exe')) |
        Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $finder) { throw 'MacFinder is the default folder handler but MacFinder.exe is missing: rebuild or re-extract it, then run this again.' }
    if ($DryRun) { Write-Host "[dry-run] would restore the previous default folder handler ($finder --unregister-default)" }
    else {
        Write-Host 'Restoring the previous default folder handler'
        $p = Start-Process $finder -ArgumentList '--unregister-default' -Wait -PassThru
        if ($p.ExitCode -ne 0 -or (Test-FinderIsDefault)) { throw "Could not restore the default folder handler (exit $($p.ExitCode)); nothing was deleted." }
    }
}

# 3. Running processes.
$running = @(Get-Process -Name $processes -ErrorAction SilentlyContinue)
if ($running) {
    Step "stop running processes: $(($running.ProcessName | Sort-Object -Unique) -join ', ')" {
        $dock = Join-Path $installDir 'MacIslandDock.exe'
        if ((Test-Path $dock) -and ($running.ProcessName -contains 'MacIslandDock')) {
            Start-Process $dock -ArgumentList '--quit' -Wait
            Start-Sleep -Seconds 3
        }
        Get-Process MacActivityMonitor -ErrorAction SilentlyContinue | ForEach-Object { if ($_.CloseMainWindow()) { [void]$_.WaitForExit(3000) } }
        Get-Process -Name $processes -ErrorAction SilentlyContinue | Stop-Process -Force
        Start-Sleep -Seconds 1
    }
}

# A working desktop right away, whatever fails later. An explorer.exe process is
# not enough (folder windows run without the desktop): look for the taskbar.
Add-Type -Namespace IslandShell -Name Win -MemberDefinition '[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern System.IntPtr FindWindow(string cls, string title);'
if ($DryRun) { Write-Host '[dry-run] would start explorer.exe if no taskbar is left' }
else {
    function Test-Taskbar { [IslandShell.Win]::FindWindow('Shell_TrayWnd', [NullString]::Value) -ne [IntPtr]::Zero }
    if (-not (Test-Taskbar)) {
        # This PowerShell is elevated: a one-shot "Limited" task gives Explorer the normal user token.
        $task = 'IslandShellStartExplorer'
        try {
            $action = New-ScheduledTaskAction -Execute "$env:WINDIR\explorer.exe"
            $principal = New-ScheduledTaskPrincipal -UserId ([Security.Principal.WindowsIdentity]::GetCurrent().Name) -LogonType Interactive -RunLevel Limited
            # No time limit: the default one would end Explorer after 3 days.
            $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero) -Priority 5
            Register-ScheduledTask $task -Action $action -Principal $principal -Settings $settings -Force | Out-Null
            Start-ScheduledTask $task
            for ($i = 0; $i -lt 20 -and -not (Test-Taskbar); $i++) { Start-Sleep -Milliseconds 500 }
        } catch {
            Write-Warning "Could not start Explorer through a task: $_"
        } finally {
            Unregister-ScheduledTask $task -Confirm:$false -ErrorAction SilentlyContinue
        }
        # A desktop with admin rights until sign-out beats none.
        if (-not (Test-Taskbar)) { Start-Process "$env:WINDIR\explorer.exe" }
    }
}

# 4. Certificate created by the installer (exact subject only).
foreach ($store in 'My', 'Root', 'TrustedPublisher') {
    foreach ($cert in @(Get-ChildItem "Cert:\LocalMachine\$store" -ErrorAction SilentlyContinue | Where-Object { $_.Subject -eq $certSubject })) {
        Step "remove certificate $($cert.Thumbprint) from LocalMachine\$store" {
            if ($store -eq 'My') { Remove-Item $cert.PSPath -DeleteKey } else { Remove-Item $cert.PSPath }
        }
    }
}

# 5. Programs, settings, caches, temporary files.
$paths = @($installDir, (Join-Path $env:LOCALAPPDATA 'MacIslandDock'), (Join-Path $env:APPDATA 'MacIslandDock'), $appKey)
$paths += @(Get-ChildItem $env:TEMP -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match '^(MacTerminal_paste_\d+\.png|MacIslandDock_staged\.exe|MacIslandLauncher_staged\.exe|MacAnimHook_staged\.dll|MacFinder_staged\.exe|MacActivityMonitor_staged\.exe|MacTerminal_staged\.exe|MacIslandDock_UIAccess\.cer)$' } |
    ForEach-Object FullName)
foreach ($path in $paths) {
    if (Test-Path -LiteralPath $path) { Step "delete $path" { Remove-Item -LiteralPath $path -Recurse -Force } }
}

Write-Host ''
Write-Host 'The installer creates no scheduled task. Not undone here: scripts\debloat.ps1 (use its -Undo), and this extracted folder (delete it yourself).'
if ($DryRun) { Write-Host 'Dry run: nothing was changed.' }
elseif ($failed) { Write-Warning "Finished with errors:`n$($failed -join "`n")"; exit 1 }
else { Write-Host 'IslandShell removed. Sign out and back in to finish.' }