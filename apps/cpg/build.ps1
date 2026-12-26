# build.ps1 - Windows build script for cpg.
#
# Status: NOT SUPPORTED on Windows at this time.
#
# Reason: cpg is a POSIX server (BSD sockets, pthreads, termios for hidden
# password prompts, /dev/urandom, localtime_r). The C+ compiler (v0.3.3-alpha)
# ships macOS arm64 and Linux targets only, and the server has not been ported
# to Winsock/Windows threads. The SQL engine and wire protocol in src/*.hp are
# plain C-compatible code and would port with a small platform shim; see the
# README "Platform support" section. Linux and macOS build with ./build.sh.
#
# This script exits with a clear error instead of pretending to build.
Write-Host "cpg: Windows build is not supported (POSIX sockets/pthreads). Use macOS or Linux with build.sh." -ForegroundColor Red
exit 1
