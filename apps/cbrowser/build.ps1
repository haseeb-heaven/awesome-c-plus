# build.ps1 — cbrowser (Windows)
#
# Status: NOT SUPPORTED for the browser GUI on Windows.
#
# Reason: CBrowser uses AppKit + WKWebView through src/bridge.m (Objective-C),
# which exist only on macOS. The C+ core (URL normalization, start page,
# bookmarks/zoom JSON stores and CLI) is portable C and can be checked with
# the C+ SDK once installed, e.g.:
#
#   c+ build src\main.cp --release --sanitize=none --no-werror -o bin\cbrowser.exe
#
# Build on macOS (./build.sh) for the full browser.
Write-Error "cbrowser (CBrowser) needs AppKit + WKWebView and builds on macOS only. Use ./build.sh on macOS."
exit 1
