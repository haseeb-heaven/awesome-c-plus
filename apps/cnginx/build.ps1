# cnginx — Windows build script.
#
# STATUS: UNSUPPORTED on native Windows.
#
# Why: cnginx is a POSIX server. It depends on POSIX sockets, poll(2),
# pthreads, glob(3), POSIX regex (regcomp/regexec) and the OpenSSL C ABI, none
# of which are provided by the Windows C runtime or by the C+ 0.3.3-alpha
# toolchain on Windows. Porting would need a WinSock/IOCP backend and a
# different worker model, which is out of scope for this port.
#
# Supported alternatives on Windows:
#   * WSL2 (Ubuntu): install libssl-dev zlib1g-dev and the C+ toolchain, then
#     run ./build.sh — the Linux path is supported by the same source.
#   * MSYS2/MinGW is not supported: the OpenSSL + pthread combination is not
#     tested and the toolchain targets macOS/Linux.
Write-Host "cnginx: native Windows build is not supported (POSIX sockets/pthreads/OpenSSL)."
Write-Host "Use WSL2 and run ./build.sh there. See README.md (Compatibility)."
exit 1
