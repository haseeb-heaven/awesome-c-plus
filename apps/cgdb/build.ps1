param([switch]$Release)
# Build cgdb on Windows.
#
# cgdb drives an LLDB backend over POSIX named pipes and renders a termios
# full-screen terminal UI, so Windows is not supported by this project yet:
# the backend bridge needs LLDB with the Python API and the frontend needs
# mkfifo/termios.  Use WSL2 with the Linux build (see README) or run the
# macOS/Linux binary.

Write-Error @"
cgdb: Windows is not supported.

cgdb is a terminal frontend for LLDB built on POSIX named pipes (mkfifo) and
termios raw mode. Windows has neither, and LLDB for Windows does not ship the
embedded Python bridge cgdb drives. Use WSL2 (Ubuntu) and build with
apps/cgdb/build.sh, or use the prebuilt macOS/Linux release binaries.
"@
exit 1
