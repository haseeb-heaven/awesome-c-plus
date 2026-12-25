# Build uq on Windows with the C+ compiler.
# uq is pure stdio (no termios/POSIX calls), so it should build and run with
# the C+ Windows SDK. This script was not executed on Windows in this
# environment (the project was developed and verified on macOS arm64).
param(
    [string]$CPlus = "c+"
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

if (-not (Get-Command $CPlus -ErrorAction SilentlyContinue)) {
    $default = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk\bin\c+.exe"
    if (Test-Path $default) { $CPlus = $default }
    else {
        Write-Error "C+ compiler not found. Install c+ 0.3.3-alpha for Windows or pass -CPlus <path>."
        exit 1
    }
}

New-Item -ItemType Directory -Force -Path bin | Out-Null
& $CPlus build src/uq.cp --release --sanitize=none -o bin/uq.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "built bin/uq.exe"
