# Build cinkscape on Windows (PowerShell).
#
# Requirements: C+ toolchain (`c+` on PATH or CPLUS set), SDL3 (vcpkg or a
# prebuilt SDL3-devel placed where the compiler can find it) and zlib.
#
#   .\build.ps1
#
# The Windows build links SDL3 dynamically (SDL3.dll must be next to the exe
# or on PATH). Everything except the SDL3 window (render / info / export /
# edit / bench / --selftest) is plain C portable code.
param(
    [string]$CPLUS = $env:CPLUS,
    [string]$SdlInclude = "C:\SDL3\include",
    [string]$SdlLib = "C:\SDL3\lib",
    [string]$ZlibLib = "zlib"
)
$ErrorActionPreference = "Stop"
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $CPLUS) {
    $Cand = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk\bin\c+.exe"
    if (Test-Path $Cand) { $CPLUS = $Cand } else { $CPLUS = "c+" }
}
New-Item -ItemType Directory -Force -Path (Join-Path $Here "bin") | Out-Null
$Out = Join-Path $Here "bin\cinkscape.exe"
Write-Host "Building cinkscape with $CPLUS ..."
& $CPLUS build (Join-Path $Here "src\main.cp") --release --sanitize=none --no-werror `
    "-I$SdlInclude" -o $Out -- "-L$SdlLib" -lSDL3 -lz
if ($LASTEXITCODE -ne 0) { throw "cinkscape build failed" }
Write-Host "built $Out"
Write-Host "Note: SDL3.dll and zlib1.dll must be available at runtime."
