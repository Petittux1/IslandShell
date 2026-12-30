param(
    [switch]$Clean,
    [ValidateSet('all', 'shell', 'finder', 'monitor', 'terminal', 'snip', 'updater', 'setup')]
    [string]$Target = 'all',
    [string]$OutputName = 'MacIslandDock.exe',
    [string]$ClangPath = '',
    [string]$ModSource = '',
    [switch]$UiAccess
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$srcDir = Join-Path $root 'src'
$buildDir = Join-Path $root 'build'
$clang = if ($ClangPath) {
    $ClangPath
} elseif ($env:CLANG_PATH) {
    $env:CLANG_PATH
} else {
    'C:\Program Files\Windhawk\Compiler\bin\clang++.exe'
}
$manifestPath = Join-Path $srcDir 'app.manifest'
$uiAccessManifestPath = Join-Path $srcDir 'app_uiaccess.manifest'
$embedPy = Join-Path $root 'tools\embed_manifest.py'

if (-not (Test-Path $buildDir)) {
    New-Item -ItemType Directory -Path $buildDir -Force | Out-Null
}

$commonFlags = @(
    '-x', 'c++', '-std=c++23', '-O2',
    '-target', 'x86_64-w64-mingw32',
    '-DUNICODE', '-D_UNICODE',
    '-DWINVER=0x0A00', '-D_WIN32_WINNT=0x0A00',
    '-D_WIN32_IE=0x0A00', '-DNTDDI_VERSION=0x0A000008',
    '-D__USE_MINGW_ANSI_STDIO=0', '-DWIN32_LEAN_AND_MEAN',
    '-Wno-pragma-pack', '-Wno-pragma-system-header-outside-header',
    "-ffile-prefix-map=$root=.",
    "-I$srcDir"
)

function Embed-AppManifest([string]$exePath, [string]$customManifest = '') {
    $mf = if ($customManifest) { $customManifest } else { $manifestPath }
    if (Test-Path $mf) {
        $env:PYTHONUTF8 = '1'
        python $embedPy $exePath $mf
        if ($LASTEXITCODE -ne 0) { throw "Manifest embedding failed for $exePath" }
    }
}

function Compile-CppUnits([string[]]$relPaths, [string]$objSubdir) {
    $outSub = Join-Path $buildDir $objSubdir
    if (-not (Test-Path $outSub)) {
        New-Item -ItemType Directory -Path $outSub -Force | Out-Null
    }
    $objs = @()
    foreach ($rel in $relPaths) {
        $cpp = Join-Path $srcDir $rel
        $base = [System.IO.Path]::GetFileNameWithoutExtension($rel)
        $obj = Join-Path $outSub "$base.o"
        Write-Host "Compiling $rel..."
        & $clang @commonFlags -c $cpp -o $obj
        if ($LASTEXITCODE -ne 0) { throw "$rel compilation failed" }
        $objs += $obj
    }
    return $objs
}

if ($Target -eq 'all' -or $Target -eq 'shell') {
    $modSrc = if ($ModSource) {
        $ModSource
    } elseif ($env:MAC_ISLAND_SRC) {
        $env:MAC_ISLAND_SRC
    } else {
        'C:\ProgramData\Windhawk\ModsSource\mac-island-dock.wh.cpp'
    }
    if (-not (Test-Path $modSrc)) {
        throw "Upstream source not found at $modSrc. Install 'Mac Island & Dock' v4.0.0 in Windhawk or pass -ModSource / set MAC_ISLAND_SRC."
    }
    $prepPy = Join-Path $root 'tools\prepare_island_core.py'
    $genCpp = Join-Path $buildDir 'island_core_gen.cpp'
    if ($Clean -or -not (Test-Path $genCpp) -or
        ((Get-Item $modSrc).LastWriteTime -gt (Get-Item $genCpp).LastWriteTime) -or
        ((Get-Item $prepPy).LastWriteTime -gt (Get-Item $genCpp).LastWriteTime)) {
        Write-Host "Generating island_core_gen.cpp from v4.0.0..."
        $env:PYTHONUTF8 = '1'
        python $prepPy $modSrc
        if ($LASTEXITCODE -ne 0) { throw "prepare_island_core.py failed" }
    }

    $coreObj = Join-Path $buildDir 'island_core.o'
    $shimHdr = Join-Path $srcDir 'windhawk_api.h'
    $needCore = $Clean -or -not (Test-Path $coreObj)
    if (-not $needCore) {
        $objTime = (Get-Item $coreObj).LastWriteTime
        # The generated core includes several src headers: any newer one rebuilds it.
        if (@(Get-Item $genCpp) + @(Get-ChildItem $srcDir -Filter *.h) | Where-Object { $_.LastWriteTime -gt $objTime }) {
            $needCore = $true
        }
    }
    if ($needCore) {
        Write-Host "Compiling island_core.o (C++23, ~30s)..."
        & $clang @commonFlags -DWH_MOD -include $shimHdr -c $genCpp -o $coreObj
        if ($LASTEXITCODE -ne 0) { throw "island_core.o compilation failed" }
    } else {
        Write-Host "island_core.o is up-to-date, skipping."
    }

    $shellObjs = @($coreObj) + (Compile-CppUnits @(
        'windhawk_shim.cpp', 'shared_shell_gpu.cpp', 'hyper_glass.cpp', 'hyper_mouse.cpp', 'usn_index.cpp', 'file_search.cpp', 'mac_glass_menu.cpp', 'mac_gradient_theme.cpp', 'mac_icon_pack.cpp', 'shell_context_actions.cpp', 'window_animator.cpp', 'standalone_dock.cpp', 'alt_tab.cpp', 'config_share.cpp',
        'desktop_icons.cpp', 'run_dialog.cpp', 'audio_interface_ctl.cpp', 'volume_osd.cpp', 'island_notify_bubble.cpp', 'wechat_uia_reader.cpp', 'shell_host.cpp', 'main.cpp'
    ) 'shell_objs')

    $shellExe = Join-Path $buildDir $OutputName
    $shellLibs = @(
        '-mwindows', '-municode',
        '-lole32', '-loleaut32', '-lruntimeobject', '-lshell32', '-ldwmapi',
        '-lcomctl32', '-lgdi32', '-lmsimg32', '-ld2d1', '-ldwrite',
        '-ld3d11', '-ldxgi', '-ldcomp', '-lwindowscodecs', '-lpropsys', '-lpsapi',
        '-lwlanapi', '-luuid', '-lversion', '-lbthprops', '-ldxva2', '-lshlwapi',
        '-lwinhttp', '-lwinmm', '-liphlpapi', '-lshcore', '-lcomdlg32', '-limm32',
        '-lsetupapi', '-lcfgmgr32', '-luserenv', '-lbcrypt', '-luxtheme', '-luser32', '-ladvapi32'
    )
    Write-Host "Linking $shellExe..."
    & $clang -s -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc @shellObjs -o $shellExe @shellLibs
    if ($LASTEXITCODE -ne 0) { throw "Shell linking failed" }
    $shellManifest = if ($UiAccess) { $uiAccessManifestPath } else { $manifestPath }
    Embed-AppManifest $shellExe $shellManifest
    Write-Host "BUILD SUCCESS: $shellExe"

    # The installer takes the UIAccess exe: keep it in step with a full build.
    if ($Target -eq 'all' -and -not $UiAccess) {
        $uiExe = Join-Path $buildDir 'MacIslandDock_uiaccess.exe'
        & $clang -s -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc @shellObjs -o $uiExe @shellLibs
        if ($LASTEXITCODE -ne 0) { throw "UIAccess shell linking failed" }
        Embed-AppManifest $uiExe $uiAccessManifestPath
        Write-Host "BUILD SUCCESS: $uiExe"
    }

    $launcherObjs = @(Compile-CppUnits @('launcher_main.cpp') 'shell_objs')
    $launcherExe = Join-Path $buildDir 'MacIslandLauncher.exe'
    $launcherLibs = @('-mwindows', '-municode', '-lshell32', '-luser32')
    Write-Host "Linking $launcherExe..."
    & $clang -s -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc @launcherObjs -o $launcherExe @launcherLibs
    if ($LASTEXITCODE -ne 0) { throw "Launcher linking failed" }
    Embed-AppManifest $launcherExe $manifestPath
    Write-Host "BUILD SUCCESS: $launcherExe"

    $hookDll = Join-Path $buildDir 'MacAnimHook.dll'
    Write-Host "Building $hookDll..."
    & $clang -x c++ -std=c++23 -O2 -s -shared -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc `
        -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DWIN32_LEAN_AND_MEAN `
        "-I$srcDir" (Join-Path $srcDir 'anim_hook\anim_hook.cpp') -o $hookDll -luser32 -ldwmapi -lkernel32
    if ($LASTEXITCODE -ne 0) { throw "MacAnimHook.dll build failed" }
    Write-Host "BUILD SUCCESS: $hookDll"
}

if ($Target -eq 'all' -or $Target -eq 'finder') {
    $finderObjs = Compile-CppUnits @(
        'hyper_glass.cpp', 'mac_glass_menu.cpp', 'mac_gradient_theme.cpp', 'mac_icon_pack.cpp', 'shell_context_actions.cpp', 'usn_index.cpp',
        'finder\finder_thumbs.cpp', 'finder\finder_pdf.cpp', 'finder\finder_drive.cpp', 'finder\finder_print.cpp', 'finder\finder_neighbors.cpp', 'finder\finder_default_fm.cpp',
        'finder\finder_fastops.cpp', 'finder\finder_archive.cpp', 'finder\finder_tags.cpp',
        'finder\finder_convert.cpp', 'finder\finder_list_view.cpp', 'finder\finder_photos_view.cpp', 'finder\finder_preview_wing.cpp', 'finder\finder_quicklook.cpp',
        'finder\finder_settings_view.cpp',
        'finder\finder_shell.cpp', 'finder\finder_shell_window.cpp', 'finder\finder_window.cpp', 'finder\main_finder.cpp'
    ) 'finder_objs'

    $finderDefault = Join-Path $buildDir 'MacFinder.exe'
    $finderLocked = Get-Process -Name 'MacFinder' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $finderDefault }
    $finderOutName = if ($finderLocked) { 'MacFinder_new.exe' } else { 'MacFinder.exe' }
    $finderExe = Join-Path $buildDir $finderOutName
    $finderLibs = @(
        '-mwindows', '-municode',
        '-lole32', '-loleaut32', '-lruntimeobject', '-lshell32', '-lshlwapi', '-ldwmapi',
        '-lcomctl32', '-lcomdlg32', '-lwinspool', '-lsetupapi', '-lcfgmgr32', '-lgdi32', '-ld2d1', '-ldwrite', '-ld3d11', '-ldxgi', '-ldcomp', '-lpropsys', '-lwindowscodecs',
        '-luuid', '-luxtheme', '-luser32', '-ladvapi32', '-lshcore'
    )
    Write-Host "Linking $finderExe..."
    & $clang -s -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc @finderObjs -o $finderExe @finderLibs
    if ($LASTEXITCODE -ne 0) { throw "MacFinder linking failed" }
    Embed-AppManifest $finderExe
    Write-Host "BUILD SUCCESS: $finderExe"
}

if ($Target -eq 'all' -or $Target -eq 'monitor') {
    $monObjs = Compile-CppUnits @(
        'monitor\perf_sampler.cpp', 'monitor\monitor_window.cpp', 'monitor\main_monitor.cpp', 'hyper_glass.cpp', 'mac_d2d_table.cpp', 'mac_glass_menu.cpp', 'mac_gradient_theme.cpp', 'run_dialog.cpp'
    ) 'monitor_objs'

    $monDefault = Join-Path $buildDir 'MacActivityMonitor.exe'
    $monLocked = Get-Process -Name 'MacActivityMonitor' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $monDefault }
    $monOutName = if ($monLocked) { 'MacActivityMonitor_new.exe' } else { 'MacActivityMonitor.exe' }
    $monExe = Join-Path $buildDir $monOutName
    $monLibs = @(
        '-mwindows', '-municode',
        '-lole32', '-loleaut32', '-lruntimeobject', '-lshell32', '-ldwmapi',
        '-lcomctl32', '-lgdi32', '-ld2d1', '-ldwrite', '-ld3d11', '-ldxgi', '-ldcomp',
        '-lpdh', '-liphlpapi', '-lws2_32', '-lpsapi',
        '-luuid', '-luxtheme', '-luser32', '-ladvapi32', '-lshcore'
    )
    Write-Host "Linking $monExe..."
    & $clang -s -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc @monObjs -o $monExe @monLibs
    if ($LASTEXITCODE -ne 0) { throw "MacActivityMonitor linking failed" }
    Embed-AppManifest $monExe
    Write-Host "BUILD SUCCESS: $monExe"
}

if ($Target -eq 'all' -or $Target -eq 'terminal') {
    $termObjs = Compile-CppUnits @(
        'terminal\conpty_session.cpp', 'terminal\terminal_window.cpp', 'terminal\main_terminal.cpp',
        'hyper_glass.cpp', 'mac_glass_menu.cpp', 'mac_gradient_theme.cpp'
    ) 'terminal_objs'

    $termDefault = Join-Path $buildDir 'MacTerminal.exe'
    $termLocked = Get-Process -Name 'MacTerminal' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $termDefault }
    $termOutName = if ($termLocked) { 'MacTerminal_new.exe' } else { 'MacTerminal.exe' }
    $termExe = Join-Path $buildDir $termOutName
    $termLibs = @(
        '-mwindows', '-municode',
        '-lole32', '-loleaut32', '-lruntimeobject', '-lshell32', '-ldwmapi',
        '-lcomctl32', '-lgdi32', '-ld2d1', '-ldwrite', '-ld3d11', '-ldxgi', '-ldcomp',
        '-lwindowscodecs', '-luuid', '-luxtheme', '-luser32', '-ladvapi32', '-lshcore'
    )
    Write-Host "Linking $termExe..."
    & $clang -s -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc @termObjs -o $termExe @termLibs
    if ($LASTEXITCODE -ne 0) { throw "MacTerminal linking failed" }
    Embed-AppManifest $termExe
    Write-Host "BUILD SUCCESS: $termExe"
}

if ($Target -eq 'all' -or $Target -eq 'snip') {
    $snipObjs = Compile-CppUnits @(
        'snip\snip_capture.cpp', 'snip\snip_recorder.cpp', 'snip\snip_trimmer.cpp', 'snip\snip_ui.cpp', 'snip\main_snip.cpp',
        'mac_gradient_theme.cpp', 'mac_glass_menu.cpp'
    ) 'snip_objs'

    $snipDefault = Join-Path $buildDir 'MacSnip.exe'
    $snipLocked = Get-Process -Name 'MacSnip' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $snipDefault }
    $snipOutName = if ($snipLocked) { 'MacSnip_new.exe' } else { 'MacSnip.exe' }
    $snipExe = Join-Path $buildDir $snipOutName
    $snipLibs = @(
        '-mwindows', '-municode',
        '-lole32', '-loleaut32', '-lruntimeobject', '-lshell32', '-lshlwapi', '-ldwmapi',
        '-lcomctl32', '-lcomdlg32', '-lgdi32', '-ld2d1', '-ldwrite', '-ld3d11', '-ldxgi',
        '-lwindowscodecs', '-lmfplat', '-lmfreadwrite', '-lmfuuid', '-lmf', '-lwinmm',
        '-luuid', '-luxtheme', '-luser32', '-ladvapi32', '-lshcore'
    )
    Write-Host "Linking $snipExe..."
    & $clang -s -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc @snipObjs -o $snipExe @snipLibs
    if ($LASTEXITCODE -ne 0) { throw "MacSnip linking failed" }
    Embed-AppManifest $snipExe
    Write-Host "BUILD SUCCESS: $snipExe"
}

if ($Target -eq 'all' -or $Target -eq 'updater') {
    $updObjs = Compile-CppUnits @(
        'updater\updater_core.cpp', 'updater\install_engine.cpp', 'updater\main_updater.cpp', 'mac_gradient_theme.cpp'
    ) 'updater_objs'

    $updDefault = Join-Path $buildDir 'MacUpdater.exe'
    $updLocked = Get-Process -Name 'MacUpdater' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $updDefault }
    $updOutName = if ($updLocked) { 'MacUpdater_new.exe' } else { 'MacUpdater.exe' }
    $updExe = Join-Path $buildDir $updOutName
    $updLibs = @(
        '-mwindows', '-municode',
        '-lole32', '-loleaut32', '-lshell32', '-lshlwapi', '-ldwmapi',
        '-lgdi32', '-ld2d1', '-ldwrite', '-lwinhttp', '-lbcrypt',
        '-luuid', '-luxtheme', '-luser32', '-ladvapi32', '-lshcore'
    )
    Write-Host "Linking $updExe..."
    & $clang -s -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc @updObjs -o $updExe @updLibs
    if ($LASTEXITCODE -ne 0) { throw "MacUpdater linking failed" }
    Embed-AppManifest $updExe
    Write-Host "BUILD SUCCESS: $updExe"
}

if ($Target -eq 'all' -or $Target -eq 'setup') {
    $setupObjs = Compile-CppUnits @(
        'updater\updater_core.cpp', 'updater\install_engine.cpp', 'updater\main_setup.cpp', 'mac_gradient_theme.cpp'
    ) 'setup_objs'

    $setupExe = Join-Path $buildDir 'IslandShell-Setup.exe'
    $setupLibs = @(
        '-mwindows', '-municode',
        '-lole32', '-loleaut32', '-lshell32', '-lshlwapi', '-ldwmapi',
        '-lgdi32', '-ld2d1', '-ldwrite', '-lwinhttp', '-lbcrypt',
        '-luuid', '-luxtheme', '-luser32', '-ladvapi32', '-lshcore'
    )
    Write-Host "Linking $setupExe..."
    & $clang -s -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc @setupObjs -o $setupExe @setupLibs
    if ($LASTEXITCODE -ne 0) { throw "IslandShell-Setup linking failed" }
    Embed-AppManifest $setupExe
    Write-Host "BUILD SUCCESS: $setupExe"
}
