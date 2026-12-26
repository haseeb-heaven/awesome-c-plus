# cdbstudio Windows build script.
#
# The C+ toolchain (v0.3.3-alpha) has no published Windows compiler binary and
# cdbstudio links SDL3 + libsqlite3, so a Windows build is not supported yet.
# This script fails loudly instead of being a silent no-op.
param([switch]$Release)

Write-Error @"
cdbstudio: Windows build is not supported yet.
  * C+ 0.3.3-alpha ships compiler binaries for macOS arm64 and Linux x86_64 only.
  * cdbstudio also needs SDL3 (video) and libsqlite3, which the release toolchain
    does not bundle for Windows.
Build on macOS or Linux with ./build.sh instead; the CLI half (engine) is portable
C+ and can be compiled with any future Windows C+ compiler plus SDL3 + sqlite3.
"@
exit 1
