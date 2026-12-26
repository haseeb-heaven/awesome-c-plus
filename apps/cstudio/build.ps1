param([switch]$Release)

# cstudio is a native SDL3 desktop IDE.
# The C+ toolchain (v0.3.3-alpha) ships macOS arm64 and Linux x86_64/arm64
# compilers only; there is no Windows compiler asset yet. cstudio also links
# the pty, poll, fork/exec and LLDB APIs of POSIX, so a Windows build would
# need a Win32 port (ConPTY + a DAP debugger backend) before it can run.
Write-Error @"
cstudio cannot be built on Windows with C+ 0.3.3-alpha.
Reasons:
  1. The C+ 0.3.3-alpha release has no Windows compiler binary (macOS arm64 + Linux only).
  2. cstudio uses POSIX pty/fork/exec/poll for its terminal, build runner and language server,
     plus SDL3 for the window; those need a ConPTY/Windows port.
Run cstudio on macOS (release binary dist/cstudio-macos-arm64) or build it on Linux with ./build.sh.
"@
exit 1
