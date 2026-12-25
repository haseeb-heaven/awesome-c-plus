# build.ps1 — Windows build for last-drop (SDL3 window + C+ audio.hp over miniaudio).
# Requirements: C+ compiler (c+.exe) on PATH or CPLUS_BIN, the SDL3 SDK (SDL3_DIR),
# and miniaudio sources (MINIAUDIO_DIR pointing at third_party/miniaudio).
$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$cplus = $env:CPLUS_BIN
if (-not $cplus) { $cplus = (Get-Command "c+" -ErrorAction SilentlyContinue).Source }
if (-not $cplus) { throw "C+ compiler not found. Install the C+ SDK and add c+.exe to PATH or set CPLUS_BIN." }
if (-not $env:SDL3_DIR) { throw "SDL3_DIR not set. Download SDL3-devel for VC and point SDL3_DIR at it." }
if (-not $env:MINIAUDIO_DIR) { throw "MINIAUDIO_DIR not set. Point it at third_party/miniaudio from the C+ SDK." }
New-Item -ItemType Directory -Force -Path "$dir\bin", "$dir\build" | Out-Null
if (-not (Test-Path "$dir\build\miniaudio.obj")) {
    $clang = (Get-Command "clang" -ErrorAction SilentlyContinue).Source
    if (-not $clang) { throw "clang not found: needed once to compile miniaudio_impl.c." }
    & $clang -c "$env:MINIAUDIO_DIR\miniaudio_impl.c" -O2 -I"$env:MINIAUDIO_DIR" -o "$dir\build\miniaudio.obj"
}
& $cplus build "$dir\src\main.cp" --release --sanitize=none --no-werror -I"$env:SDL3_DIR\include" -I"$env:MINIAUDIO_DIR" -o "$dir\bin\last-drop.exe" -- "$dir\build\miniaudio.obj" "$env:SDL3_DIR\lib\x64\SDL3.lib"
Write-Host "built $dir\bin\last-drop.exe"
