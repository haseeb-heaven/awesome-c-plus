# build.ps1 — Windows build script for cprof.
#
# The C+ 0.4.0-alpha release includes Windows x64/arm64 compiler archives.
# This script builds the profiler CLI when c+.exe is available. Sampling
# (`cprof run`) relies on the Mach thread APIs and is macOS-only, so on
# Windows only --selftest/--help/--version work; WSL2 with the Linux build
# is the documented path for the CLI.
param(
    [string]$CPlus = $env:CPLUS
)
$ErrorActionPreference = "Stop"
if (-not $CPlus) {
    $candidate = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk\bin\c+.exe"
    if (Test-Path $candidate) { $CPlus = $candidate }
}
if (-not $CPlus) {
    Write-Error "The C+ compiler is not installed for Windows. Install c+ 0.4.0-alpha or run 'wsl bash apps/cprof/build.sh' from WSL2."
    exit 1
}
New-Item -ItemType Directory -Force -Path bin, dist | Out-Null
& $CPlus src/cprof.cp --release --default --no-werror --sanitize=none -o bin/cprof.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Copy-Item bin/cprof.exe dist/cprof-windows-x86_64.exe -Force
Write-Host "built bin/cprof.exe and dist/cprof-windows-x86_64.exe (sampling is macOS-only)"
