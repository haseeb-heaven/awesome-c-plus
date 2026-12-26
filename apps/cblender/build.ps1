# build.ps1 — Windows build for cblender (SDL3 window + C+ headless modes).
#
# Requirements:
#   * C+ compiler (c+.exe) on PATH or CPLUS_BIN. A native Windows C+ compiler
#     is not published for v0.4.0-alpha, so on Windows this script is only
#     usable once such a compiler is installed; the headless commands
#     (--selftest, render, viewport, script, bench) are pure C+ and portable.
#   * SDL3 SDK (set SDL3_DIR, e.g. SDL3-devel-3.x.x-VC) and zlib (ZLIB_DIR with
#     zlib.lib + zlib.h). The PNG writer links zlib's compress2/crc32.
$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$cplus = $env:CPLUS_BIN
if (-not $cplus) { $cplus = (Get-Command "c+" -ErrorAction SilentlyContinue).Source }
if (-not $cplus) { throw "C+ compiler not found. Install the C+ SDK and add c+.exe to PATH or set CPLUS_BIN." }
if (-not $env:SDL3_DIR) { throw "SDL3_DIR not set. Download SDL3-devel for VC and point SDL3_DIR at it." }
if (-not $env:ZLIB_DIR) { throw "ZLIB_DIR not set. Point ZLIB_DIR at a zlib build (include\zlib.h, lib\zlib.lib)." }
New-Item -ItemType Directory -Force -Path "$dir\bin" | Out-Null
& $cplus build "$dir\src\main.cp" --release --sanitize=none --no-werror `
  -I"$env:SDL3_DIR\include" -I"$env:ZLIB_DIR\include" `
  -o "$dir\bin\cblender.exe" -- `
  "$env:SDL3_DIR\lib\x64\SDL3.lib" "$env:ZLIB_DIR\lib\zlib.lib"
Write-Host "built $dir\bin\cblender.exe"
