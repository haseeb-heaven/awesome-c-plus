# caudacity build script for Windows.
#
# NOT SUPPORTED as of c+ 0.4.0-alpha: this app is not validated on Windows; the upstream C+ toolchain ships
# macOS arm64 and Linux x86_64 archives (no windows-x86_64 build), and this
# app links SDL3 plus miniaudio's platform audio backends. The Modern C+
# sources are portable C17 and build unchanged once a Windows C+ toolchain
# and SDL3 (vcpkg install sdl3) are available:
#
#   c+ build src/main.cp --release --sanitize=none --no-werror ^
#      -I src -I <cplus-sdk> -I <cplus-sdk>/third_party/miniaudio ^
#      -I <sdl3>/include -o bin/caudacity.exe -- miniaudio_impl.obj ^
#      <sdl3>/lib/SDL3.lib -lwinmm -lole32 -luser32 -lshell32
#
# Build miniaudio_impl.obj first:
#   cl /c /O2 /I <cplus-sdk>/third_party/miniaudio miniaudio_impl.c /Fo:miniaudio_impl.obj
#
# On Windows, use `caudacity.exe gui file.wav` for the editor, or the CLI
# modes documented in README.md (no macOS-only API is used by the C+ source).
param([switch]$Release)
Write-Error "caudacity: Windows build is not supported as of c+ 0.4.0-alpha (not validated on Windows). See the comment at the top of build.ps1 for the manual build recipe."
exit 1
