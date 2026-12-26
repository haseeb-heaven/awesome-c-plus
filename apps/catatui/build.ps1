# Build catatui on Windows with the C+ compiler.
# Status: expected to work with the C+ Windows SDK (c+.exe) and a POSIX-emulation
# layer for termios (MSYS2 / clang-cl clang). The interactive demo uses termios
# and is not supported on native Windows: `demo` exits with a clear message,
# while `snapshot`, `ansi` and `bench` are pure stdio and portable.
param(
    [string]$CPlus = "c+"
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

if (-not (Get-Command $CPlus -ErrorAction SilentlyContinue)) {
    $default = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk-0.4.0\bin\c+.exe"
    if (Test-Path $default) { $CPlus = $default }
    else {
        Write-Error "C+ compiler not found. Install c+ 0.4.0-alpha for Windows or pass -CPlus <path>."
        exit 1
    }
}

New-Item -ItemType Directory -Force -Path bin | Out-Null
& $CPlus build src/catatui.cp --release --sanitize=none -o bin/catatui.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "built bin/catatui.exe"
