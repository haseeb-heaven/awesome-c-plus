# Build cprometheus on Windows with the C+ compiler.
# The C+ v0.4.0-alpha release ships Windows x64/arm64 archives; install one and
# put c+.exe on PATH (or set CPLUS) before running this script.
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

$cplus = $env:CPLUS
if (-not $cplus) {
    $cmd = Get-Command c+ -ErrorAction SilentlyContinue
    if ($cmd) { $cplus = $cmd.Source }
}
if (-not $cplus) {
    Write-Error "C+ compiler not found. Install c+ 0.4.0-alpha (Windows x64/arm64 archive) and set CPLUS or add c+ to PATH."
    exit 1
}
New-Item -ItemType Directory -Force -Path bin | Out-Null
& $cplus src\cprometheus.cp --release --sanitize=none -o bin\cprometheus.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "built bin\cprometheus.exe"
