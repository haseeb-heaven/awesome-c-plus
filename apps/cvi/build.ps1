# Build cvi on Windows.
#
# Status: NOT SUPPORTED yet. The C+ 0.3.3-alpha toolchain ships compiler
# binaries for macOS arm64 and Linux only (no Windows c+.exe), and cvi's
# interactive layer uses POSIX termios. The headless/scripted modes
# (--selftest, --keys, --bench) are plain POSIX/ANSI C and will build with a C+
# Windows toolchain once one is released; see apps/cvi/README.md.
param(
    [switch]$Release
)

$ErrorActionPreference = "Stop"

Write-Error @"
cvi cannot be built on Windows with C+ 0.3.3-alpha:
  * the C+ compiler has no Windows release yet (macOS arm64 and Linux x86_64/arm64 only);
  * the interactive editor uses POSIX termios raw mode.
Build on macOS or Linux (./build.sh) or run cvi inside WSL. See apps/cvi/README.md.
"@
exit 1
