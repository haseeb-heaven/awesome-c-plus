# PowerShell build script for pacman.
# Windows is not supported: the sokol Objective-C window backend is macOS-only.
Write-Error "pacman builds only on macOS (sokol Objective-C backend)."
exit 1
