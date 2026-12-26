# build.ps1 — smoo (Windows)
#
# smoo is a single C+ translation unit (src/smoo_core.cp includes smoo_ui.cp).
# The macOS-only pieces (CoreText glyph atlas and native open/save panels in
# src/smoo_font.m) are replaced by built-in fallbacks in smoo_ui.cp, so a
# Windows build only needs SDL3 and zlib development libraries.
#
# The C+ 0.3.3-alpha toolchain has no Windows build in this repository and
# the Windows target is not validated in CI, so this script documents the
# expected command and exits non-zero instead of pretending to succeed:
#
#   c+ build src/smoo_core.cp --release --sanitize=none -I<SDL3 include> -I<zlib include> `
#      -o bin\smoo.exe -- <SDL3 lib> -lSDL3 <zlib lib> -lz
#
# The binary supports the full windowed editor as well as `--selftest`,
# `--tree`, `--stats`, `--classify`, `--bench`, `--bench-ui`, `--save`,
# `--regex`, `--regex-replace`, `--lineop`, `--settings` and `--screenshot`.
Write-Error "smoo Windows build is documented but not supported by this repository's toolchain/CI yet. Use MSYS2 + SDL3 + zlib with the c+ command above."
exit 1
