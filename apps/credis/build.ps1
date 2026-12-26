# Build credis with the C+ compiler on Windows.
#
# The C+ 0.3.3-alpha release ships no Windows compiler binary (only macOS
# arm64 and Linux x86_64/arm64), so this script cannot build the server yet.
# It fails loudly instead of pretending to work. Build under WSL2 with the
# Linux SDK, or wait for a Windows toolchain release.
param([switch]$Release)

$cplus = $env:CPLUS
if (-not $cplus) { $cplus = "c+" }

if (-not (Get-Command $cplus -ErrorAction SilentlyContinue)) {
    Write-Error "error: the C+ compiler (c+ 0.3.3-alpha) has no Windows build yet. Use WSL2 with the Linux SDK, or build on macOS/Linux. Nothing was built."
    exit 1
}

New-Item -ItemType Directory -Force -Path bin | Out-Null
$mode = if ($Release) { "--release" } else { "--debug" }
& $cplus build src\credis.cp $mode --sanitize=none -o bin\credis.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Output "bin\credis.exe"
