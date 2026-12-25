# build.ps1 — theos-reader (Windows)
#
# Status: NOT SUPPORTED for the GUI build on Windows.
#
# Reason: the reader window is an AppKit application written as an Objective-C
# shim (src/reader.m), which is macOS-only. The C+ core (mmap index + arena
# line layout + search) uses POSIX mmap/opendir and is portable plain C; it can
# be compiled headlessly with the C+ toolchain once installed:
#
#   c+ build src\theos_core.cp --release --legacy-c -o bin\theos-reader.exe
#
# That binary supports --stats, --chapters, --search, --bench-scroll and
# --selftest; it does not open a window. Run build.sh on macOS for the full app.
Write-Host "theos-reader GUI is not supported on Windows (AppKit shim is macOS-only)."
Write-Host "Headless CLI can be built with: c+ build src\theos_core.cp --release --legacy-c -o bin\theos-reader.exe"
exit 0
