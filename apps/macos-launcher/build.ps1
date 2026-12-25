# build.ps1 — macos-launcher (Windows)
#
# Status: NOT SUPPORTED for the GUI build on Windows.
#
# Reason: the launcher panel is an AppKit application with a Carbon global
# hotkey (src/launcher.m), both macOS-only frameworks. The C+ matcher core
# (src/launcher_core.cp) is portable plain C, so a Windows build can compile
# the headless CLI (--query / --list / --count / --selftest) once `c+` is
# installed:
#
#   c+ build src/launcher_core.cp --release --legacy-c -o bin\macos-launcher.exe
#
# That binary has no window or hotkey; the AppKit panel is not linked. Run
# build.sh on macOS for the full app and on Linux for the headless build.
Write-Host "macos-launcher GUI build is not supported on Windows (AppKit/Carbon shim is macOS-only)."
Write-Host "Headless matcher can be built with: c+ build src/launcher_core.cp --release --sanitize=none --legacy-c -o bin\macos-launcher.exe"
exit 0
