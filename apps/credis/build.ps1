# Build credis with the C+ compiler on Windows.
#
# The C+ 0.4.0-alpha release ships Windows x64/arm64 compiler archives, but
# credis uses POSIX sockets/pthreads and has not been verified natively on
# Windows. This script attempts a build when c+.exe is on PATH; otherwise use
# WSL2 with the Linux SDK.
param([switch]$Release)

$cplus = $env:CPLUS
if (-not $cplus) { $cplus = "c+" }

if (-not (Get-Command $cplus -ErrorAction SilentlyContinue)) {
    Write-Error "error: the C+ compiler (c+ 0.4.0-alpha) was not found. Install the Windows C+ SDK, or use WSL2 with the Linux SDK. Nothing was built."
    exit 1
}

New-Item -ItemType Directory -Force -Path bin | Out-Null
$mode = if ($Release) { "--release" } else { "--debug" }
& $cplus src\credis.cp $mode --sanitize=none -o bin\credis.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Output "bin\credis.exe"
