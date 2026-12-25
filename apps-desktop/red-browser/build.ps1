# build.ps1 — red-browser (Windows)
#
# Status: NOT SUPPORTED for the browser GUI on Windows.
#
# Reason: red-browser embeds Apple's WKWebView inside an AppKit window via an
# Objective-C shim (src/browser.m). Neither AppKit nor WKWebView exists on
# Windows. The C+ side (URL normalization + embedded start page) is portable
# plain C and can be compiled headlessly with `c+` once installed:
#
#   c+ build src\main.cp --release --legacy-c -o bin\red-browser.exe
#
# Build on macOS (./build.sh) for the full browser.
Write-Host "red-browser GUI is not supported on Windows (AppKit/WKWebView shim is macOS-only)."
Write-Host "Headless CLI can be built with: c+ build src\main.cp --release --legacy-c -o bin\red-browser.exe"
exit 0
