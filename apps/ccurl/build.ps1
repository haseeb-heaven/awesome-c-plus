# Build ccurl on Windows with the C+ compiler.
#
# STATUS: NOT SUPPORTED (documented, fails loudly).
#
# Reason: ccurl's transport layer is POSIX sockets (getaddrinfo, non-blocking
# connect + poll, fcntl, SO_NOSIGPIPE/MSG_NOSIGNAL) plus OpenSSL and zlib.
# The C+ Windows SDK used by this repository does not ship OpenSSL/zlib import
# libraries or headers, and the socket calls above are not available on
# Winsock without a port (WSAStartup, ioctlsocket, WSAPoll, wsaerror mapping).
#
# The non-transport logic (URL parsing, chunked decoding, cookie jar,
# multipart encoding, base64, gzip decode via zlib, selftest) is portable C
# and compiles with C+ on any platform; a Windows port needs a small transport
# shim plus prebuilt OpenSSL/zlib. Until then this script refuses to fake a
# build.
param(
    [string]$CPlus = "c+"
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

Write-Error @"
ccurl: Windows build is not supported yet.

Why: the HTTP engine uses POSIX sockets (poll/fcntl/getaddrinfo semantics) and
links OpenSSL + zlib, which are not provided by the C+ Windows toolchain.
A Windows port would need a Winsock transport shim and MSVC builds of OpenSSL
and zlib; the protocol logic itself (URL, chunked, cookies, multipart, gzip,
selftest) is portable.

Build on macOS or Linux instead:
  cd apps/ccurl && ./build.sh
"@
exit 1
