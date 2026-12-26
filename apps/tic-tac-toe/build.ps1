# build.ps1 — Windows build for tic-tac-toe (SDL3 window + headless modes).
# Requirements: C+ compiler (c+.exe) on PATH or CPLUS_BIN, and the SDL3 VC SDK
# (SDL3_DIR pointing at the folder that contains include\ and lib\x64).
$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$cplus = $env:CPLUS_BIN
if (-not $cplus) { $cplus = (Get-Command "c+" -ErrorAction SilentlyContinue).Source }
if (-not $cplus) { throw "C+ compiler not found. Install the C+ SDK and add c+.exe to PATH or set CPLUS_BIN." }
if (-not $env:SDL3_DIR) { throw "SDL3_DIR not set. Download SDL3-devel for VC and point SDL3_DIR at it." }
New-Item -ItemType Directory -Force -Path "$dir\bin" | Out-Null
& $cplus build "$dir\src\main.cp" --release --sanitize=none --no-werror -I"$env:SDL3_DIR\include" -o "$dir\bin\tic-tac-toe.exe" -- "$env:SDL3_DIR\lib\x64\SDL3.lib"
Write-Host "built $dir\bin\tic-tac-toe.exe"
