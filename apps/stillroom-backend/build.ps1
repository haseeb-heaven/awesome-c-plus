# Build stillroom-backend on Windows.
#
# STATUS: NOT SUPPORTED on Windows in this release.
#
# stillroom is a POSIX network daemon: its single-threaded event loop uses
# <poll.h>, BSD sockets (sys/socket.h, netinet/in.h, arpa/inet.h), unistd.h and
# clock_gettime(CLOCK_MONOTONIC). The C+ compiler itself targets Windows, so a
# port is a contained change (Winsock2 + WSAPoll + QueryPerformanceCounter), but
# it has not been done or tested here.
#
# On macOS / Linux use ./build.sh. On Windows, run under WSL or a Linux container:
#   wsl bash ./build.sh && ./bin/stillroom 8080
$ErrorActionPreference = "Stop"
Write-Host "stillroom: Windows native build is not supported (POSIX sockets/poll)."
Write-Host "Use ./build.sh on macOS/Linux, or run inside WSL: wsl bash ./build.sh"
exit 1
