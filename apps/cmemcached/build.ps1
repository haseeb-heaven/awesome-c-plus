# Build cmemcached on Windows.
#
# STATUS: NOT SUPPORTED on Windows in this release.
#
# cmemcached is a POSIX network daemon: its poll() event loop and sockets use
# <poll.h>, <sys/socket.h>, <netinet/in.h>, <netinet/tcp.h>, <arpa/inet.h>,
# <unistd.h> and <fcntl.h>. The C+ compiler targets Windows, so a port is a
# contained change (Winsock2 + WSAPoll + ioctlsocket), but it has not been
# written or tested here.
#
# On macOS / Linux use ./build.sh. On Windows, run under WSL or a Linux container:
#   wsl bash ./build.sh && ./bin/cmemcached -p 11211
$ErrorActionPreference = "Stop"
Write-Host "cmemcached: Windows native build is not supported (POSIX sockets/poll)."
Write-Host "Use ./build.sh on macOS/Linux, or run inside WSL: wsl bash ./build.sh"
exit 1
