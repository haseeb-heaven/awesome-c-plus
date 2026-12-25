# build.ps1 — smoo (Windows)
#
# Build smoo (C+ piece-table editor + SDL3 window/UI) on Windows.
#
# The C+ core and the SDL3 UI layer live in src/smoo_core.cp. Install the SDL3
# development files (vcpkg: sdl3) and build with:
#
#   c+ build src/smoo_core.cp --release -I<SDL3 include> -o bin\smoo.exe -- <SDL3 lib> -lSDL3
#
# The binary supports the full windowed editor as well as `smoo --selftest`
# and `smoo --version`.
Write-Host "Build smoo on Windows with SDL3: c+ build src/smoo_core.cp --release --sanitize=none -I<SDL3 include> -o bin\smoo.exe -- -lSDL3"
exit 0
