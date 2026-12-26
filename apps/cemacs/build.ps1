<#
.SYNOPSIS
Build cemacs with the C+ compiler on Windows.

.DESCRIPTION
cemacs is not supported on Windows yet. The terminal layer in
src/ce_loop.hp uses the POSIX <termios.h>, <sys/ioctl.h>, <sys/select.h>
and <signal.h> APIs (raw mode, TIOCGWINSZ, SIGWINCH, select) and Unix
process/directory calls (unistd, dirent, chmod, popen). None of those are
available in the Windows CRT, so there is no honest build to produce here.

The editor's non-interactive parts (buffers, mini-language, script driver,
selftest) would build with the Windows C+ toolchain once a Windows terminal
backend (e.g. the Win32 console API) replaces the POSIX raw-mode layer.
Until then this script fails loudly instead of pretending to succeed.

#>
param([switch]$Release)

Write-Error @"
cemacs does not build on Windows yet.

Reason: the terminal and process layer (src/ce_loop.hp, src/ce_cmd.hp) is
POSIX-only: termios raw mode, ioctl(TIOCGWINSZ), SIGWINCH, select(),
unistd/dirent and popen(). A Windows port needs a Win32 console backend
replacing those calls; that backend is not implemented.

Build and run cemacs on macOS (arm64) or Linux (x86_64/arm64) with:
    bash build.sh
"@
exit 1
