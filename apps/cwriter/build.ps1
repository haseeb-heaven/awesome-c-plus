# Build script for cwriter on Windows.
#
# cwriter links the system SDL3 development libraries, the vendored stb single
# translation unit (stb_truetype / stb_image / stb_image_write) and the C+
# compiler runtime. The C+ 0.3.3-alpha toolchain ships a macOS/Linux SDK only
# (there is no Windows c+ binary or SDL3 import library in the SDK), so a
# Windows build is not supported yet.
param([switch]$Release)

Write-Error "cwriter: Windows is not supported by the C+ 0.3.3-alpha toolchain (no c+ compiler or SDL3 libs for Windows). Build on macOS or Linux with ./build.sh. The document core (src/cwriter_core.cp, src/cwriter_io.cp, src/cwriter_layout.cp) is portable C++-flavoured C+ and can be compiled once a Windows toolchain exists."
exit 1
