# build.ps1 — Windows build script for cwasm.
#
# The C+ 0.4.0-alpha release includes Windows x64/arm64 compiler archives.
# This script builds when c+.exe is available; otherwise it fails clearly.
# WSL2 with the Linux toolchain also works:
#     wsl bash apps/cwasm/build.sh
param(
    [string]$CPlus = $env:CPLUS
)
$ErrorActionPreference = "Stop"
if (-not $CPlus) {
    $candidate = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk\bin\c+.exe"
    if (Test-Path $candidate) { $CPlus = $candidate }
}
if (-not $CPlus) {
    Write-Error "The C+ compiler is not installed for Windows. Install c+ 0.4.0-alpha or run 'wsl bash apps/cwasm/build.sh' from WSL2."
    exit 1
}
New-Item -ItemType Directory -Force -Path bin, dist | Out-Null
& $CPlus src/cwasm.cp --release --default --no-werror --sanitize=none -I src -o bin/cwasm.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Copy-Item bin/cwasm.exe dist/cwasm-windows-x86_64.exe -Force
Write-Host "built bin/cwasm.exe and dist/cwasm-windows-x86_64.exe"
