# chaproxy on Windows is NOT supported: the proxy is built on POSIX sockets,
# poll(2), non-blocking connect and fork-free signal handling, and this port
# has not been moved to Winsock (WSAStartup, WSAEventSelect/WSAPoll, different
# error codes for connect-in-progress and half-close).
#
# Options on a Windows machine:
#   * run the Linux build inside WSL2 (bash apps/chaproxy/build.sh), or
#   * run the prebuilt macOS/Linux binary on those platforms.
#
# This script fails loudly instead of producing a half-working binary.
param(
    [string]$CPlus = "c+"
)

$ErrorActionPreference = "Stop"
Write-Error @"
chaproxy does not support native Windows in this release.

Reason: the implementation uses POSIX sockets, poll(2), non-blocking connect
with EINPROGRESS and shutdown() half-close semantics; it would need a Winsock
backend (WSAStartup, WSAPoll/select, WSAEWOULDBLOCK mapping) to run natively.

Use one of:
  * WSL2:  bash apps/chaproxy/build.sh && ./apps/chaproxy/bin/chaproxy --help
  * macOS / Linux: the release binary apps/chaproxy/dist/chaproxy-macos-arm64
"@
exit 1
