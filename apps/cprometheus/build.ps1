# Build cprometheus on Windows with the C+ compiler.
# The upstream C+ v0.3.3-alpha toolchain ships binaries for macOS arm64 and
# Linux x86_64 only; there is no Windows compiler asset yet, so this script is
# documented for completeness and fails with a clear message when c+ is absent.
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

$cplus = $env:CPLUS
if (-not $cplus) {
    $cmd = Get-Command c+ -ErrorAction SilentlyContinue
    if ($cmd) { $cplus = $cmd.Source }
}
if (-not $cplus) {
    Write-Error "C+ compiler not found. Install c+ 0.3.3-alpha (macOS/Linux builds available; no Windows binary yet) and set CPLUS or add c+ to PATH."
    exit 1
}
New-Item -ItemType Directory -Force -Path bin | Out-Null
& $cplus build src\cprometheus.cp --release --sanitize=none -o bin\cprometheus.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "built bin\cprometheus.exe"
