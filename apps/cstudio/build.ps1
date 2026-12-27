param([switch]$Release)

# cstudio is a native SDL3 desktop IDE.
# The C+ toolchain (v0.4.0-alpha) ships Windows x64/arm64 compiler archives,
# but cstudio uses the pty, poll, fork/exec and LLDB APIs of POSIX, so a
# Windows build would need a Win32 port (ConPTY + a DAP debugger backend).
Write-Error @"
cstudio cannot be built on Windows with C+ 0.4.0-alpha.
Reasons:
  1. cstudio uses POSIX pty/fork/exec/poll for its terminal, build runner and language server,
     plus SDL3 for the window; those need a ConPTY/Windows port even with the Windows C+ SDK.
Run cstudio on macOS (release binary dist/cstudio-macos-arm64) or build it on Linux with ./build.sh.
"@
exit 1
