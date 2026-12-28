# Build cplus-browser-agent on Windows — NOT SUPPORTED YET.
#
# The C+ 0.4.0-alpha toolchain (c+.exe) and the Wave 1 system dependencies
# (OpenSSL, zlib, brotli headers/libs) are not available in the same form on
# Windows as on macOS/Linux, so this project follows apps/ccurl and prints a
# clear notice instead of pretending to build.
#
# Native Windows support is tracked as a follow-up: when the C+ compiler ships
# a Windows SDK and a MSYS2/clang toolchain path is agreed for OpenSSL/zlib/
# brotli, this script should compile src/main.cp + src/base/cb_base.cp with the
# same flags as build.sh and write bin/cplus-browser-agent.exe.
Write-Host "cplus-browser-agent: Windows build is not supported yet."
Write-Host "Use macOS or Linux with C+ 0.4.0-alpha (see build.sh and README.md)."
Write-Host "Required: c+ (0.4.0-alpha), OpenSSL, zlib, brotli; MSYS2 or clang toolchain for shims."
exit 1
