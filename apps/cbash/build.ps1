# Build cbash on Windows with the C+ compiler.
#
# cbash is a POSIX shell: it uses fork, waitpid, pipe, dup2, termios, kill and
# struct stat (st_mtimespec on macOS), so it does not compile for native
# Windows. This script keeps the project layout uniform and fails with a clear
# message instead of a compiler error wall. Use WSL, macOS or Linux to build.
#
# Not executed on Windows in this environment (developed and verified on
# macOS arm64).
param(
    [string]$CPlus = "c+"
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

if (-not (Get-Command $CPlus -ErrorAction SilentlyContinue)) {
    $default = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk-0.4.0\bin\c+.exe"
    if (Test-Path $default) { $CPlus = $default }
    else {
        Write-Error "C+ compiler not found. Install c+ 0.4.0-alpha or pass -CPlus <path>."
        exit 1
    }
}

Write-Host "cbash uses POSIX APIs (fork/waitpid/pipe/dup2/termios) and does not target native Windows."
Write-Host "Build it under WSL (bash apps/cbash/build.sh --release), macOS or Linux instead."
Write-Host "The C+ compiler was found at: $CPlus"
exit 1
