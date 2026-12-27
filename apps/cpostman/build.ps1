# build.ps1 — cpostman (Windows)
#
# cpostman is an SDL3 + libcurl desktop/CLI app written in Modern C+ (.cp).
# Windows has not been verified for this v1.0.0 build:
#   1. Use the Windows x64/arm64 archive from the C+ 0.4.0-alpha release.
#   2. SDL3 and libcurl development files must come from vcpkg.
#
# Once a C+ compiler is on PATH (or $env:CPLUS points at c+.exe) and vcpkg has
# installed sdl3 + curl, build from apps\cpostman with:
#
#   c+ src\cpostman.cp --release --sanitize=none ^
#     -I src -I <vcpkg>\installed\x64-windows\include ^
#     -o bin\cpostman.exe -- <vcpkg>\installed\x64-windows\lib\sdl3.lib <vcpkg>\installed\x64-windows\lib\curl.lib
#
# The GUI likewise needs SDL3.dll and the libcurl DLLs next to the executable.
Write-Host "cpostman: Windows build is unverified — install the C+ 0.4.0-alpha Windows SDK plus sdl3 and curl via vcpkg, then run:" -ForegroundColor Yellow
Write-Host "  c+ src\cpostman.cp --release --sanitize=none -I src -I <vcpkg>\installed\x64-windows\include -o bin\cpostman.exe -- <vcpkg>\installed\x64-windows\lib\sdl3.lib <vcpkg>\installed\x64-windows\lib\curl.lib"
exit 1
