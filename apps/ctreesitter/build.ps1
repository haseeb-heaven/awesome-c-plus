# Build ctreesitter on Windows with the C+ compiler.
# Not executed on Windows in this environment (developed and verified on macOS arm64).
param(
    [string]$CPlus = "c+",
    [switch]$Release
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

if (-not (Get-Command $CPlus -ErrorAction SilentlyContinue)) {
    $default = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk\bin\c+.exe"
    if (Test-Path $default) { $CPlus = $default }
    else {
        Write-Error "C+ compiler not found. Install c+ 0.3.3-alpha for Windows or pass -CPlus <path>."
        exit 1
    }
}

if (Get-Command python -ErrorAction SilentlyContinue) {
    python tools/embed.py | Out-Null
}

New-Item -ItemType Directory -Force -Path bin | Out-Null
& $CPlus build src/ctreesitter.cp --release --default --no-werror --sanitize=none -I src -o bin/ctreesitter.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "built bin/ctreesitter.exe"
