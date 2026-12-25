# PowerShell build script for doom-bloom.
# Windows is not supported yet: the SDL3 host is developed and verified on
# macOS arm64 (and Linux with SDL3); a native Windows SDL3 host has not been
# built.
Write-Error "doom-bloom does not build on Windows yet: the SDL3 host is supported on macOS/Linux only."
exit 1
