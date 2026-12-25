# build.ps1 — theos-reader (Windows)
#
# Status: NOT SUPPORTED for the GUI build on Windows.
#
# Reason: the reader window/UI now builds in C+ on SDL3 (stdlib/gfx_sdl3.hp).
# Install SDL3 development files and include the SDL3 path:
#
#   c+ build src\theos_core.cp --release -o bin\theos-reader.exe
#
# That binary supports --stats, --chapters, --search, --bench-scroll and
# --selftest; it does not open a window. Run build.sh on macOS for the full app.
Write-Host "theos-reader builds on Windows with SDL3: c+ build src\theos_core.cp --release --sanitize=none -I<SDL3 include> -o bin\theos-reader.exe -- -lSDL3"

exit 0
