# Build Fleam IDE on Windows. Usage: pwsh apps/fleam-ide/build.ps1
#
# Needs the C+ compiler on PATH (c+ / c+.exe) and an SDL3 development SDK.
# Set SDL3 to the folder holding SDL3's include/ and lib/ (zip from
# https://github.com/libsdl-org/SDL/releases, the *-win64 SDK):
#   $env:SDL3 = "C:\SDL3\SDL3-3.x.y-win64"
# The script copies SDL3.dll next to the binary and leaves the release binary
# at dist\fleam-ide-windows-x64.exe.

$ErrorActionPreference = "Stop"

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$cplus = "c+"
$sdk = $env:SDL3
if (-not $sdk) {
  Write-Error "SDL3 is not set. Download the SDL3 win64 SDK and set `$env:SDL3 to its folder."
}

New-Item -ItemType Directory -Force -Path "$here\bin" | Out-Null
New-Item -ItemType Directory -Force -Path "$here\dist" | Out-Null

& $cplus build "$here\src\main.cp" --release --sanitize=none `
  -I"$sdk\include" -o "$here\bin\fleam-ide.exe" -- `
  -L"$sdk\lib" -lSDL3 -lSDL3main -luser32 -lgdi32 -lwinmm -limm -lole32 -loleaut32 -luuid -lavrt -lshell32 -lsetupapi

Copy-Item "$sdk\lib\SDL3.dll" "$here\bin\SDL3.dll" -Force
Copy-Item "$here\bin\fleam-ide.exe" "$here\dist\fleam-ide-windows-x64.exe" -Force

Write-Host "built $here\bin\fleam-ide.exe"
