# build.ps1 — Windows build script for cpm.
#
# cpm is a POSIX-socket / zlib program written in Modern C+. It builds with
# the C+ 0.4.0-alpha Windows compiler when c+.exe and a zlib import library are
# available; otherwise use WSL2 with the Linux toolchain:
#     wsl bash apps/cpm/build.sh
param(
    [string]$CPlus = $env:CPLUS
)
$ErrorActionPreference = "Stop"
if (-not $CPlus) {
    $candidate = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk-0.4.0\bin\c+.exe"
    if (Test-Path $candidate) { $CPlus = $candidate }
}
if (-not $CPlus) {
    Write-Error "The C+ compiler is not installed for Windows. Install c+ 0.4.0-alpha or run 'wsl bash apps/cpm/build.sh' from WSL2."
    exit 1
}
Write-Error "cpm uses POSIX sockets (netdb.h/sys/socket.h) and libz, which the Windows C+ 0.4.0-alpha target does not ship out of the box. Use WSL2: wsl bash apps/cpm/build.sh"
exit 1
