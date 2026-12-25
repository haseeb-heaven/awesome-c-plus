# build.ps1 — red-browser (Windows)
#
# Status: NOT SUPPORTED for the browser GUI on Windows.
#
# Reason: red-browser now builds its window/UI in C+ on SDL3 (stdlib/gfx_sdl3.hp).
# Install SDL3 development files (vcpkg: sdl3) and link with -lSDL3. The C+ side (URL normalization + embedded start page) is portable
# plain C and can be compiled headlessly with `c+` once installed:
#
#   c+ build src\main.cp --release -o bin\red-browser.exe
#
# Build on macOS (./build.sh) for the full browser.
Write-Host "red-browser builds on Windows with SDL3: c+ build src\main.cp --release --sanitize=none -I<SDL3 include> -o bin\red-browser.exe -- -lSDL3"
Write-Host "Headless CLI can be built with: c+ build src\main.cp --release --sanitize=none -o bin\red-browser.exe"
exit 0
