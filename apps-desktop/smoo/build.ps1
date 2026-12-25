# build.ps1 — smoo (Windows)
#
# Status: NOT SUPPORTED for the GUI build on Windows.
#
# Reason: smoo's native window is an AppKit (Cocoa) application written as an
# Objective-C shim (src/text_editor.m), which only exists on macOS. The C+
# piece-table core (src/smoo_core.cp) is portable plain C, so a Windows build
# can compile the headless core with the C+ toolchain once `c+` is installed:
#
#   c+ build src/smoo_core.cp --release --legacy-c -o bin\smoo.exe
#
# That binary supports `smoo --selftest` and `smoo --version`; the native
# window (smoo_run_gui) is not linked. Run build.sh on macOS for the full app
# and on Linux for the headless build.
Write-Host "smoo GUI build is not supported on Windows (AppKit/Objective-C shim is macOS-only)."
Write-Host "Headless core can be built with: c+ build src/smoo_core.cp --release --legacy-c -o bin\smoo.exe"
exit 0
