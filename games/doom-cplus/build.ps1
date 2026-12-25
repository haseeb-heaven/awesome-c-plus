# build.ps1 — Windows build for doom-cplus (SDL3 host + Modern C+ DOOM engine).
# Requirements: C+ compiler (c+.exe) on PATH or CPLUS_BIN, and the SDL3 SDK
# development files (SDL3_DIR pointing at an SDL3-devel tree with include/ and lib/).
# The SDL3 host is the same src/doom.cp + src/doom_engine.cp pair built by build.sh;
# no other library than SDL3 and the C runtime is needed on Windows.
$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$cplus = $env:CPLUS_BIN
if (-not $cplus) { $cplus = (Get-Command "c+" -ErrorAction SilentlyContinue).Source }
if (-not $cplus) { throw "C+ compiler not found. Install the C+ SDK and add c+.exe to PATH or set CPLUS_BIN." }
if (-not $env:SDL3_DIR) { throw "SDL3_DIR not set. Download SDL3-devel for VC and point SDL3_DIR at it." }
New-Item -ItemType Directory -Force -Path "$dir\bin", "$dir\dist" | Out-Null
& $cplus build "$dir\src\doom.cp" "$dir\src\doom_engine.cp" --release --default --no-werror --sanitize=none -I"$dir\src" -I"$env:SDL3_DIR\include" -o "$dir\bin\doom-cplus.exe" -- "$env:SDL3_DIR\lib\x64\SDL3.lib"
Copy-Item -Force "$dir\bin\doom-cplus.exe" "$dir\dist\doom-cplus-windows-x86_64.exe"
Write-Host "built $dir\bin\doom-cplus.exe"
