# Build cleveldb with the C+ compiler (Windows PowerShell).
#
# The C+ 0.3.3-alpha SDK ships macOS arm64 and Linux (x86_64/arm64) compilers
# only; there is no Windows compiler asset yet. This script explains that and
# exits non-zero instead of silently doing nothing.
param([switch]$Release)
$ErrorActionPreference = "Stop"
$cplus = $env:CPLUS
if (-not $cplus) { $cmd = Get-Command c+ -ErrorAction SilentlyContinue; if ($cmd) { $cplus = $cmd.Source } }
if (-not $cplus -or -not (Test-Path $cplus)) {
    Write-Error "cleveldb: the C+ 0.3.3-alpha toolchain has no Windows compiler asset yet. Build on macOS/Linux (see README) or use WSL."
    exit 1
}
Write-Error "cleveldb: Windows builds are not supported by C+ 0.3.3-alpha (no Windows compiler asset). The POSIX sources are portable; once c+ runs on Windows, build with: c+ build src/cldb.main.cp --release -o bin/cleveldb.exe"
exit 2
