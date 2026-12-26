# build.ps1 — Windows build script for ccplus.
#
# The C+ 0.4.0-alpha toolchain publishes binaries for macOS (arm64) and Linux
# (x86_64 / arm64) only; there is no Windows C+ SDK release yet, so this
# script documents the intended build and fails clearly instead of pretending
# to work.  On Windows, build inside WSL2 with the Linux toolchain:
#     wsl bash apps/ccplus/build.sh
param(
    [string]$CPlus = $env:CPLUS
)
$ErrorActionPreference = "Stop"
if (-not $CPlus) {
    $candidate = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk-0.4.0\bin\c+.exe"
    if (Test-Path $candidate) { $CPlus = $candidate }
}
if (-not $CPlus) {
    Write-Error "The C+ compiler is not installed for Windows. Install c+ 0.4.0-alpha or run 'wsl bash apps/ccplus/build.sh' from WSL2."
    exit 1
}
New-Item -ItemType Directory -Force -Path bin, dist | Out-Null
& $CPlus build src/ccplus.cp --release --default --no-werror --sanitize=none -I src -o bin/ccplus.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Copy-Item bin/ccplus.exe dist/ccplus-windows-x86_64.exe -Force
Write-Host "built bin/ccplus.exe and dist/ccplus-windows-x86_64.exe"
