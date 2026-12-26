# build.ps1 — cgimp (Windows)
#
# cgimp is a C+ (Modern C+, default safe mode) raster image editor with an SDL3
# GUI.  The C+ toolchain currently ships macOS arm64 and Linux x86_64 packages;
# Windows is best-effort and not tested here.
#
# Prerequisites on Windows:
#   * C+ toolchain (c+ on PATH or CPLUS set)
#   * clang (to compile the vendored stb_image object once)
#   * SDL3 development files (vcpkg: `vcpkg install sdl3:x64-windows`)
#   * the C+ SDK's third_party/stb headers (stb_image.h, stb_image_write.h, stb_impl.c)
#
# Build:
#   $env:SDL3_ROOT = "C:\vcpkg\installed\x64-windows"   # contains include\SDL3 and lib\SDL3.lib
#   $env:CPLUS_SDK_DIR = "C:\cplus-sdk"
#   .\build.ps1 -Release
param([switch]$Release)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$mode = if ($Release) { "--release" } else { "--debug" }

$cplus = if ($env:CPLUS) { $env:CPLUS } else { "c+" }
if (-not (Get-Command $cplus -ErrorAction SilentlyContinue)) {
    Write-Error "C+ compiler '$cplus' not found. Install the C+ toolchain or set CPLUS=C:\path\to\c+.exe"
    exit 1
}
$sdk = if ($env:CPLUS_SDK_DIR) { $env:CPLUS_SDK_DIR } else { Join-Path $env:USERPROFILE ".cplus-sdk" }
$stb = Join-Path $sdk "third_party\stb"
if (-not (Test-Path (Join-Path $stb "stb_image.h"))) {
    Write-Error "stb headers not found under $stb (set CPLUS_SDK_DIR to the C+ SDK root)."
    exit 1
}
$sdl = if ($env:SDL3_ROOT) { $env:SDL3_ROOT } else { "C:\vcpkg\installed\x64-windows" }
if (-not (Test-Path (Join-Path $sdl "include\SDL3\SDL.h"))) {
    Write-Error "SDL3 not found under $sdl (set SDL3_ROOT, e.g. vcpkg install sdl3:x64-windows)."
    exit 1
}
if (-not (Get-Command clang -ErrorAction SilentlyContinue)) {
    Write-Error "clang is required to compile the stb_image object file once."
    exit 1
}

New-Item -ItemType Directory -Force -Path (Join-Path $here "bin"), (Join-Path $here "build") | Out-Null
$stbObj = Join-Path $here "build\stb_impl.obj"
& clang -O2 -c (Join-Path $stb "stb_impl.c") "-I$stb" -o $stbObj
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$exe = Join-Path $here "bin\cgimp.exe"
& $cplus build (Join-Path $here "src\cgimp.cp") $mode --default --no-werror --sanitize=none `
    "-I$here\src" "-I$stb" "-I$sdl\include" -o $exe -- `
    $stbObj "-L$sdl\lib" -lSDL3
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host $exe
