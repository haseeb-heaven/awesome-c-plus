# Build sysmon on Windows with the C+ Windows SDK.
# Requires c+ on PATH (or CPLUS pointing at c+.exe).
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

$CPLUS = $env:CPLUS
if (-not $CPLUS) {
    $cmd = Get-Command c+ -ErrorAction SilentlyContinue
    if ($cmd) { $CPLUS = $cmd.Source } else { throw "C+ compiler not found. Set CPLUS to c+.exe." }
}

New-Item -ItemType Directory -Force bin | Out-Null
& $CPLUS src/sysmon.cp --release --default --no-werror --sanitize=none -I src -o bin/sysmon.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "built bin/sysmon.exe"
