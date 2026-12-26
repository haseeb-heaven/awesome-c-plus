# build.ps1 — theos-reader (Windows)
#
# Status: NOT SUPPORTED for the GUI build on Windows.
#
# Reason: the reader window/UI now builds in C+ on SDL3 (stdlib/gfx_sdl3.hp).
# Install SDL3 development files and include the SDL3 path:
#
#   c+ build src\theos_core.cp --release -o bin\theos-reader.exe
#
# That binary supports the full reader (--stats, --chapters, --toc, --search,
# --page/--pages, bookmarks/highlights, library, settings, --selftest) and the
# SDL3 window; the native macOS menu bar is macOS-only. Link zlib (-lz) as well.
Write-Host "theos-reader builds on Windows with SDL3 + zlib: c+ build src\theos_core.cp --release --sanitize=none -I<SDL3 include> -I<zlib include> -o bin\theos-reader.exe -- -lSDL3 -lz"

exit 0
