# Builds and runs tools\hg_leak_check.cpp against build\monitor_objs\hyper_glass.o
# (run .\build.ps1 -Target monitor first). Usage: .\tools\hg_leak_check.ps1 [-Cycles 40]
param([int]$Cycles = 40)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$clang = if ($env:CLANG_PATH) { $env:CLANG_PATH } else { 'C:\Program Files\Windhawk\Compiler\bin\clang++.exe' }
$obj = Join-Path $root 'build\hg_leak_check.o'
$exe = Join-Path $root 'build\hg_leak_check.exe'
& $clang -x c++ -std=c++23 -O2 -target x86_64-w64-mingw32 -DUNICODE -D_UNICODE -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 `
    -DNTDDI_VERSION=0x0A000008 -DWIN32_LEAN_AND_MEAN "-I$root\src" -c (Join-Path $root 'tools\hg_leak_check.cpp') -o $obj
if ($LASTEXITCODE -ne 0) { throw 'compile failed' }
& $clang -target x86_64-w64-mingw32 -static-libstdc++ -static-libgcc $obj (Join-Path $root 'build\monitor_objs\hyper_glass.o') `
    -o $exe -municode -lole32 -loleaut32 -lruntimeobject -lshell32 -ldwmapi -lgdi32 -ld3d11 -ldxgi -ldcomp -luuid -luser32
if ($LASTEXITCODE -ne 0) { throw 'link failed' }
& $exe $Cycles
exit $LASTEXITCODE
