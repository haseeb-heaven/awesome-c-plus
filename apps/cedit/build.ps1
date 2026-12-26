# build.ps1 — cedit (Windows)
#
# Build cedit (C+ Markdown editor with an SDL3 window/UI) on Windows.
# The editor is one C+ translation unit (src/cedit.cp) plus three header-only
# modules (cedit_text.hp, cedit_md.hp, cedit_hl.hp); the only system
# dependency beyond libc is SDL3.
#
# Install the SDL3 development files (vcpkg: sdl3) and build with:
#
#   c+ build src/cedit.cp --release --default --no-werror --sanitize=none -I src -I<SDL3 include> -o bin\cedit.exe -- <SDL3 lib>\SDL3.lib
#
# The binary supports the windowed editor as well as `--export`, `--proof`,
# `--version` and `--help`.
Write-Host "Build cedit on Windows with SDL3: c+ build src/cedit.cp --release --default --no-werror --sanitize=none -I src -I<SDL3 include> -o bin\cedit.exe -- <SDL3 lib>\SDL3.lib"
exit 0
