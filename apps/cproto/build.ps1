# build.ps1 — Windows build script for cproto.
#
# The C+ 0.4.0-alpha release includes Windows x64/arm64 compiler archives.
# This script builds when c+.exe is available; otherwise it fails clearly.
# WSL2 with the Linux toolchain also works:
#     wsl bash apps/cproto/build.sh
param(
    [switch]$Release,
    [string]$CPlus = $env:CPLUS
)
$ErrorActionPreference = "Stop"
if (-not $CPlus) {
    $candidate = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk-0.4.0\bin\c+.exe"
    if (Test-Path $candidate) { $CPlus = $candidate }
}
if (-not $CPlus) {
    $candidate = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk\bin\c+.exe"
    if (Test-Path $candidate) { $CPlus = $candidate }
}
if (-not $CPlus) {
    Write-Error "The C+ compiler is not installed for Windows. Install c+ 0.4.0-alpha or run 'wsl bash apps/cproto/build.sh' from WSL2."
    exit 1
}
New-Item -ItemType Directory -Force -Path bin, dist | Out-Null
$mode = if ($Release) { "--release" } else { "--release" }
& $CPlus src/cproto.cp $mode --default --no-werror --sanitize=none -I src -o bin/cproto.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Copy-Item bin/cproto.exe dist/cproto-windows-x86_64.exe -Force
Write-Host "built bin/cproto.exe and dist/cproto-windows-x86_64.exe"
