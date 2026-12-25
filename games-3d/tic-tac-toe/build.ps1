# PowerShell build script for tic-tac-toe.
param(
    [string]$CPlus = "c+"
)
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
if (-not (Get-Command $CPlus -ErrorAction SilentlyContinue)) {
    $default = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk\bin\c+.exe"
    if (Test-Path $default) { $CPlus = $default }
    else { Write-Error "C+ compiler not found."; exit 1 }
}
New-Item -ItemType Directory -Force -Path bin | Out-Null
& $CPlus build src/tic_tac_toe_cli.cp --release --default --no-werror --sanitize=none -o bin/tic-tac-toe.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "built bin/tic-tac-toe.exe"
