# Build script for cwriter on Windows.
#
# cwriter links the system SDL3 development libraries, the vendored stb single
# translation unit (stb_truetype / stb_image / stb_image_write) and the C+
# compiler runtime. The C+ 0.4.0-alpha release includes Windows compiler
# archives, but cwriter also needs Windows SDL3 import libraries and a
# Windows-specific port; a native Windows build is not supported yet.
param([switch]$Release)

Write-Error "cwriter: Windows is not supported yet (SDL3 import libraries and a Windows port are not provided). Build on macOS or Linux with ./build.sh. The document core (src/cwriter_core.cp, src/cwriter_io.cp, src/cwriter_layout.cp) is portable C+."
exit 1
