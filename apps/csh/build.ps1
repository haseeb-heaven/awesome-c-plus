# Build csh with the C+ compiler on Windows.
#
# csh is a POSIX shell: its process model (fork/exec/waitpid/process groups),
# termios line editing and job control depend on POSIX APIs that Windows does
# not provide. This script therefore fails unless csh is built under WSL,
# where the bash build script applies:
#
#   wsl bash apps/csh/build.sh --release
#
param(
    [switch]$Release
)

Write-Error "csh requires POSIX fork/exec/waitpid, termios and Unix signals; it is not supported natively on Windows. Build and run it under WSL with: wsl bash apps/csh/build.sh --release"
exit 1
