# build.ps1 — cody (Windows)
#
# cody is a single C+ translation unit (src/cody_core.cp includes cody_ui.cp).
# The macOS-only pieces (CoreText glyph atlas and native open/save panels in
# src/cody_font.m) are replaced by built-in fallbacks in cody_ui.cp, so a
# Windows build only needs SDL3 and zlib development libraries.
#
# The C+ 0.4.0-alpha toolchain has no Windows build in this repository and
# the Windows target is not validated in CI, so this script documents the
# expected command and exits non-zero instead of pretending to succeed:
#
#   c+ src/cody_core.cp --release --default --no-werror --sanitize=none -I<SDL3 include> -I<zlib include> `
#      -o bin\cody.exe -- <SDL3 lib> -lSDL3 <zlib lib> -lz
#
# The binary supports the full windowed editor as well as `--selftest`,
# `--tree`, `--stats`, `--classify`, `--bench`, `--bench-ui`, `--save`,
# `--regex`, `--regex-replace`, `--lineop`, `--settings` and `--screenshot`.
Write-Error "cody Windows build is documented but not supported by this repository's toolchain/CI yet. Use MSYS2 + SDL3 + zlib with the c+ command above."
exit 1
