# Build rivet-actors on Windows.
#
# STATUS: NOT SUPPORTED on Windows in this release.
#
# rivet-actors is a POSIX network daemon: its single-threaded event loop uses
# <poll.h>, BSD sockets and clock_gettime(CLOCK_MONOTONIC), none of which exist
# in the Windows C runtime (Winsock would need a separate select()/WSAStartup
# port). The C+ compiler itself targets Windows, so a port is a contained
# change to the socket layer, but it has not been done or tested here.
#
# On macOS / Linux use ./build.sh. On Windows, run the runtime under WSL or a
# Linux container:
#   wsl bash ./build.sh && ./bin/rivet-actors run examples/counter.rvt --port 7800
$ErrorActionPreference = "Stop"
Write-Host "rivet-actors: Windows native build is not supported (POSIX sockets/poll)."
Write-Host "Use ./build.sh on macOS/Linux, or run inside WSL: wsl bash ./build.sh"
exit 1
