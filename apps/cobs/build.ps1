# cobs - Windows build script.
#
# cobs captures the screen through Apple's ScreenCaptureKit and encodes H.264
# with VideoToolbox; both are macOS-only frameworks, and cobs has no Windows
# capture backend. The C+ 0.3.3-alpha toolchain also ships no Windows compiler.
# This script therefore fails loudly instead of pretending to build.

param([switch]$Release)

Write-Error @"
cobs cannot be built on Windows:
  - ScreenCaptureKit / VideoToolbox are macOS-only frameworks;
  - cobs has no Windows Desktop Duplication / Media Foundation backend;
  - the C+ 0.3.3-alpha toolchain has no Windows compiler build.
Build and run cobs on macOS (bash build.sh). See README.md for details.
"@
exit 1
