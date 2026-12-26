# build.ps1 — smoo (Windows)
#
# Build smoo (C+ piece-table editor + SDL3 window/UI) on Windows.
# The editor is a single C+ translation unit: src/smoo_core.cp includes
# src/smoo_ui.cp (SDL3 window, tabs, sidebar, find bar, palette). The
# CoreText glyph-atlas shim (src/smoo_font.m) is macOS-only; on Windows and
# Linux smoo_ui.cp falls back to SDL's built-in debug font, so no extra
# object file is needed.
#
# Install the SDL3 development files (vcpkg: sdl3) and build with:
#
#   c+ build src/smoo_core.cp --release --sanitize=none -I<SDL3 include> -o bin\smoo.exe -- <SDL3 lib> -lSDL3
#
# The binary supports the full windowed editor as well as `--selftest`,
# `--tree`, `--stats`, `--classify` and `--bench`.
Write-Host "Build smoo on Windows with SDL3: c+ build src/smoo_core.cp --release --sanitize=none -I<SDL3 include> -o bin\smoo.exe -- -lSDL3"
exit 0
