# build.ps1 — cpostman (Windows)
#
# cpostman is an SDL3 + libcurl desktop/CLI app written in Modern C+ (.cp).
# Windows is NOT supported by the v1.0.0 build:
#   1. The C+ 0.3.3-alpha release publishes macOS arm64 and Linux tarballs only;
#      there is no native c+.exe yet (build the compiler from source first).
#   2. SDL3 and libcurl development files must come from vcpkg.
#
# Once a C+ compiler is on PATH (or $env:CPLUS points at c+.exe) and vcpkg has
# installed sdl3 + curl, build from apps\cpostman with:
#
#   c+ build src\cpostman.cp --release --sanitize=none ^
#     -I src -I <vcpkg>\installed\x64-windows\include ^
#     -o bin\cpostman.exe -- <vcpkg>\installed\x64-windows\lib\sdl3.lib <vcpkg>\installed\x64-windows\lib\curl.lib
#
# The GUI likewise needs SDL3.dll and the libcurl DLLs next to the executable.
Write-Host "cpostman: Windows build is unsupported in v1.0.0 — C+ 0.3.3-alpha has no native Windows compiler binary." -ForegroundColor Yellow
Write-Host "Build c+ from https://github.com/haseeb-heaven/c-plus, install sdl3 and curl with vcpkg, then run:" -ForegroundColor Yellow
Write-Host "  c+ build src\cpostman.cp --release --sanitize=none -I src -I <vcpkg>\installed\x64-windows\include -o bin\cpostman.exe -- <vcpkg>\installed\x64-windows\lib\sdl3.lib <vcpkg>\installed\x64-windows\lib\curl.lib"
exit 1
