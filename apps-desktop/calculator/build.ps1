# PowerShell build script for the calculator.
# Windows is not supported yet: the GUI target links SDL3 + Nuklear and the
# suite is verified on macOS arm64 / Linux.
Write-Error "calculator does not build on Windows yet; use macOS or Linux with SDL3."
exit 1
