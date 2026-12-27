# Build cvi on Windows.
#
# Status: NOT SUPPORTED yet. C+ 0.4.0-alpha ships Windows x64/arm64 compiler
# archives, but cvi's interactive layer uses POSIX termios and needs a
# ConPTY/Win32 port; see apps/cvi/README.md.
param(
    [switch]$Release
)

$ErrorActionPreference = "Stop"

Write-Error @"
cvi cannot be built on Windows with C+ 0.4.0-alpha:
  * the interactive editor uses POSIX termios raw mode, which needs a Win32/ConPTY port.
Build on macOS or Linux (./build.sh) or run cvi inside WSL. See apps/cvi/README.md.
"@
exit 1
