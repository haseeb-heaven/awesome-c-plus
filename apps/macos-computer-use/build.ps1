# Build macos-computer-use on Windows.
#
# UNSUPPORTED on Windows by design: this tool is a thin CLI over macOS-only
# frameworks — Accessibility (AXUIElement / AXIsProcessTrusted), CoreGraphics
# (CGEvent, CGWindowList, CGDisplay, CGImageDestination) and AppKit
# (NSPasteboard, NSRunningApplication). There is no Windows equivalent of
# those APIs and the Objective-C shim (src/shim.m) cannot be compiled there.
#
# On Windows, use equivalent tools for the same job:
#   * windows / screenshot / input: PowerShell UI Automation + System.Drawing,
#     or the Windows "PowerToys" / "AutoHotkey" utilities.
#   * clipboard: Get-Clipboard / Set-Clipboard.
Write-Error "macos-computer-use is macOS-only (Accessibility + CoreGraphics + AppKit). Build it on macOS with ./build.sh."
exit 1
