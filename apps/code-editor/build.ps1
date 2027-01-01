# build.ps1 — code-editor (Windows)
#
# code-editor is a C+ (Modern C+) desktop code editor whose window shell is
# GTK4 + GtkSourceView. The C+ toolchain currently ships macOS arm64 and Linux
# x86_64 packages; the Windows build is documented but NOT verified here.
#
# Prerequisites on Windows (best-effort path through MSYS2):
#   * C+ toolchain for Windows (c+ on PATH, or set CPLUS)
#   * MSYS2 mingw-w64 with GTK4 and GtkSourceView 5:
#       pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-pkg-config \
#                 mingw-w64-x86_64-gtk4 mingw-w64-x86_64-gtksourceview5
#   * Run this script from the "MSYS2 MINGW64" shell so pkg-config resolves
#     the mingw libraries.
#
# Build:
#   .\build.ps1 -Release
param([switch]$Release)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$mode = if ($Release) { "--release" } else { "--debug" }

$cplus = if ($env:CPLUS) { $env:CPLUS } else { "c+" }
if (-not (Get-Command $cplus -ErrorAction SilentlyContinue)) {
    Write-Error "C+ compiler '$cplus' not found. Install the C+ toolchain for Windows or set CPLUS=C:\path\to\c+.exe"
    exit 1
}
if (-not (Get-Command pkg-config -ErrorAction SilentlyContinue)) {
    Write-Error "pkg-config not found. Install MSYS2 mingw-w64-pkg-config (see the header of this script)."
    exit 1
}
$gtkCflags = (& pkg-config --cflags gtk4 gtksourceview-5) -join " "
if ($LASTEXITCODE -ne 0) {
    Write-Error "GTK4 / GtkSourceView 5 development files not found (install mingw-w64-x86_64-gtk4 and mingw-w64-x86_64-gtksourceview5)."
    exit 1
}
$gtkLibs = (& pkg-config --libs gtk4 gtksourceview-5) -join " "
$cc = if ($env:CC) { $env:CC } else { "gcc" }
$bin = Join-Path $here "bin"
New-Item -ItemType Directory -Force -Path $bin | Out-Null

Invoke-Expression "$cc -c -O2 -Wall -Wextra $gtkCflags `"$here/src/gtk4_ui.c`" -o `"$bin/gtk4_ui.o`""
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Invoke-Expression "& `"$cplus`" `"$here/src/main.cp`" -I`"$here/src`" $mode --no-werror --sanitize=none -o `"$bin/code-editor.exe`" -- `"$bin/gtk4_ui.o`" $gtkLibs"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "built $bin/code-editor.exe"
