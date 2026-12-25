# build.ps1 — sewing-pattern (Windows)
#
# Status: NOT SUPPORTED for the GUI build on Windows.
#
# Reason: the mesh preview window is an AppKit application written as an
# Objective-C shim (src/pattern_view.m), which is macOS-only. The C+ cloth
# solver and SVG/JSON exporters (src/cloth_core.cp) are portable plain C and
# can be compiled headlessly with the C+ toolchain once installed:
#
#   c+ build src\cloth_core.cp --release --legacy-c -o bin\sewing-pattern.exe
#
# That binary supports --steps N, --bench, --export-svg, --export-json and
# --selftest. Run build.sh on macOS for the full interactive app.
Write-Host "sewing-pattern GUI is not supported on Windows (AppKit shim is macOS-only)."
Write-Host "Headless CLI can be built with: c+ build src\cloth_core.cp --release --legacy-c -o bin\sewing-pattern.exe"
exit 0
