# build.ps1 - Windows build for cssh.
#
# CSSH IS NOT SUPPORTED ON WINDOWS in this release. The client is written against
# the POSIX socket, termios and poll APIs and links OpenSSL's libcrypto the way
# macOS/Linux do; a Windows port needs a Winsock + ConPTY transport layer that
# has not been written or tested. This script fails fast instead of producing a
# broken binary.
Write-Error "cssh does not support Windows builds: the transport uses POSIX sockets/termios/poll. Use macOS or Linux (see README.md)."
exit 1
