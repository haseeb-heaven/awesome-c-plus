# build.ps1 — Windows build for doom-cplus (headless modes; the native window shim is macOS/AppKit only).
# Requirements: C+ compiler (c+.exe) on PATH or set CPLUS_BIN, plus clang/cl for the stub shim.
# The headless modes (--frames, --selftest, --bench) are fully functional on Windows.
$ErrorActionPreference = "Stop"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path
$cplus = $env:CPLUS_BIN
if (-not $cplus) { $cplus = (Get-Command "c+" -ErrorAction SilentlyContinue).Source }
if (-not $cplus) { throw "C+ compiler not found. Install the C+ SDK and add c+.exe to PATH or set CPLUS_BIN." }
New-Item -ItemType Directory -Force -Path "$dir\bin", "$dir\build" | Out-Null
$clang = (Get-Command "clang" -ErrorAction SilentlyContinue).Source
if ($clang) {
    & $clang -c "$dir\src\mac_window_stub.c" -o "$dir\build\mac_window.obj"
    & $cplus build "$dir\src\main.cp" --release --no-werror -o "$dir\bin\doom-cplus.exe" -- "$dir\build\mac_window.obj"
} else {
    Write-Warning "clang not found: compiling without the stub shim will fail to link; install LLVM for Windows."
    & $cplus build "$dir\src\main.cp" --release --no-werror -o "$dir\bin\doom-cplus.exe"
}
Write-Host "built $dir\bin\doom-cplus.exe"
