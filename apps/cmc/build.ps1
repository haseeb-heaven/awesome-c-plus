# Build cmc on Windows with the C+ compiler.
# Not executed on Windows in this environment: cmc's interactive TUI uses POSIX
# termios, so --selftest/--snapshot/--script are portable stdio while the live
# TUI needs macOS or Linux. The C+ Windows SDK ships no termios.h, so the build
# below is documented for completeness and expected to need a POSIX layer.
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
& $CPlus build src/main.cp --release --default --no-werror --sanitize=none -I src -o bin/cmc.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "built bin/cmc.exe"
