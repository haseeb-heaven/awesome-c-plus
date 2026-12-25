# build.ps1 — sewing-pattern (Windows)
#
# Status: NOT SUPPORTED for the GUI build on Windows.
#
# Reason: the mesh preview window/UI now builds in C+ on SDL3 (stdlib/gfx_sdl3.hp).
# Install SDL3 development files and include the SDL3 path:
#
#   c+ build src\cloth_core.cp --release -o bin\sewing-pattern.exe
#
# That binary supports --steps N, --bench, --export-svg, --export-json and
# --selftest. Run build.sh on macOS for the full interactive app.
Write-Host "sewing-pattern builds on Windows with SDL3: c+ build src\cloth_core.cp --release --sanitize=none -I<SDL3 include> -o bin\sewing-pattern.exe -- -lSDL3"

exit 0
