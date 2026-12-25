# PowerShell build script for sokol-demos.
# Windows is not supported: the sokol Objective-C backend is macOS-only.
Write-Error "sokol-demos builds only on macOS (sokol Objective-C backend)."
exit 1
