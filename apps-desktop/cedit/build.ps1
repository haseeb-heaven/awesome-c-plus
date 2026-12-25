# PowerShell build script for cedit.
# Windows is not supported yet: cedit is an SDL3 desktop editor developed and
# verified on macOS arm64 and built against the system SDL3 package.
Write-Error "cedit does not build on Windows yet: the SDL3 desktop build is supported on macOS/Linux only."
exit 1
