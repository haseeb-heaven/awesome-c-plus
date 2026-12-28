# Build cplus-browser on Windows (PowerShell).
# The C+ 0.4.0-alpha compiler is available on Windows as bin\c+.exe in the
# SDK zip; the Wave 1 render stack adds OpenSSL, zlib and brotli which are
# not yet wired for MSVC, so Windows builds are marked unsupported for now.
param([switch]$Release)
$ErrorActionPreference = "Stop"

$cplus = $env:CPLUS
if (-not $cplus) { $cplus = "c+" }
if (-not (Get-Command $cplus -ErrorAction SilentlyContinue)) {
    Write-Error "c+ compiler not found. Set CPLUS to c+ 0.4.0-alpha or add it to PATH."
    exit 1
}

Write-Error ("cplus-browser: Windows build is not supported yet. " +
             "Wave 0 builds the stub with the C+ compiler on macOS/Linux; " +
             "Wave 1 adds OpenSSL/zlib/brotli for the network and PNG layers, " +
             "which needs a vcpkg or MSYS2 toolchain on Windows. " +
             "See apps/cplus-browser/README.md for the Windows status.")
exit 2
