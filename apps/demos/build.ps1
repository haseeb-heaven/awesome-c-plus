param([switch]$Release)

# The C+ 0.3.3-alpha SDK ships compiler binaries for macOS arm64 and Linux
# only; there is no Windows c+ compiler to drive these demos from PowerShell.
Write-Error "demos: the C+ 0.3.3-alpha toolchain does not provide a Windows compiler. Build the demos on macOS/Linux with ./build.sh (see README.md)."
exit 1
