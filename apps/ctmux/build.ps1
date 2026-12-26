# Windows build note for this project.
#
# Both apps target POSIX systems: ctmux needs POSIX pseudo-terminals
# (posix_openpt / grantpt / unlockpt / ptsname), Unix-domain sockets and
# termios; chtop's Windows backend (Toolhelp32 / NtQuerySystemInformation)
# is not implemented. A Windows build is therefore NOT supported.
Write-Error "This project supports macOS and Linux only (POSIX pty / Unix sockets / termios). Build it with ./build.sh under WSL2 or macOS/Linux."
exit 1
