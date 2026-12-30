# Build voxel-runner on Windows (SDL3 + OpenGL 3.3 core).
# Requires the C+ compiler on PATH (or CPLUS_BIN) and the SDL3 MSVC development
# package (sdl3.lib, SDL3 headers) extracted into SDL3_DIR.
param(
    [string]$Sdl3Dir = $env:SDL3_DIR
)
$ErrorActionPreference = "Stop"
$Dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$Cplus = $env:CPLUS_BIN
if (-not $Cplus) { $Cplus = (Get-Command c+ -ErrorAction SilentlyContinue).Source }
if (-not $Cplus) { Write-Error "C+ compiler not found (set CPLUS_BIN)"; exit 1 }
if (-not $Sdl3Dir) { Write-Error "Set SDL3_DIR to the extracted SDL3 development package"; exit 1 }
New-Item -ItemType Directory -Force -Path "$Dir\bin" | Out-Null
& $Cplus "$Dir\src\main.cp" --release --sanitize=none --no-werror `
    "-I$Sdl3Dir\include" -o "$Dir\bin\voxel-runner.exe" -- `
    "$Sdl3Dir\lib\SDL3.lib" opengl32.lib user32.lib shell32.lib
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "built $Dir\bin\voxel-runner.exe"
