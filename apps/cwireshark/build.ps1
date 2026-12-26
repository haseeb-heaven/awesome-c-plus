# Build cwireshark on Windows.
# Status: NOT supported natively on Windows.
#
# cwireshark's live capture is implemented against macOS /dev/bpf* and Linux
# AF_PACKET, and its interactive three-pane TUI uses POSIX termios. The C+
# Windows SDK (c+.exe) cannot provide termios, so a native Windows binary is
# not produced. Use WSL2 (Ubuntu) and run ./build.sh there instead, or analyse
# captured files on macOS / Linux.
param(
    [string]$CPlus = "c+"
)

Write-Error @"
cwireshark cannot be built natively for Windows:
  - live capture targets macOS BPF devices and Linux AF_PACKET sockets
  - the interactive TUI depends on POSIX termios / escape sequences
Use WSL2 (Ubuntu) and run ./build.sh inside it, or build on macOS / Linux.
"@
exit 1
