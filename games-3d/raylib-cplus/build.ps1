# build.ps1 — Windows build for raylib-cplus.
# The vendored static archive in vendor/raylib/lib is macOS arm64 only.
# On Windows, install raylib (vcpkg install raylib:x64-windows, or the official
# raylib release for MSVC/mingw), then pass its include/lib directories:
#   $env:RAYLIB_DIR = "C:\vcpkg\installed\x64-windows"
#   .\build.ps1
$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$cplus = $env:CPLUS_BIN
if (-not $cplus) { $cplus = (Get-Command "c+" -ErrorAction SilentlyContinue).Source }
if (-not $cplus) { throw "C+ compiler not found. Install the C+ SDK and add c+.exe to PATH or set CPLUS_BIN." }
if (-not $env:RAYLIB_DIR) { throw "Set RAYLIB_DIR to a Windows raylib install (include\raylib.h + lib\raylib.lib) - the vendored archive is macOS arm64 only." }
New-Item -ItemType Directory -Force -Path "$dir\bin" | Out-Null
& $cplus build "$dir\src\main.cp" --release --no-werror -I "$env:RAYLIB_DIR\include" -o "$dir\bin\raylib-cplus.exe" -- "$env:RAYLIB_DIR\lib\raylib.lib" -lmsvcrt -lwinmm -lgdi32 -lshell32 -luser32 -lole32
Write-Host "built $dir\bin\raylib-cplus.exe"
