# Build ckafka on Windows (PowerShell 5+).
# ckafka's broker and clients are built directly on POSIX sockets, poll(2),
# unistd and dirent; the C+ 0.3.3-alpha Windows backend does not provide those
# headers, so a native Windows build is not supported yet.
# Use WSL2 (Ubuntu) with the Linux C+ toolchain instead:
#   export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"; bash build.sh
$ErrorActionPreference = "Stop"
Write-Error ("ckafka is not supported natively on Windows yet: its broker uses POSIX sockets, " +
    "poll(2), unistd.h and dirent.h, which the C+ 0.3.3-alpha Windows backend does not provide. " +
    "Build and run it under WSL2 with build.sh (Linux toolchain).")
exit 1
