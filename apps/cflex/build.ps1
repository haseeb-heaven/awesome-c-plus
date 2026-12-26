# Build cflex on Windows with the C+ compiler.
# Not executed on Windows in this environment (developed and verified on macOS arm64).
param(
    [string]$CPlus = "c+"
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

if (-not (Get-Command $CPlus -ErrorAction SilentlyContinue)) {
    $default = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk-0.4.0\bin\c+.exe"
    if (Test-Path $default) { $CPlus = $default }
    else {
        Write-Error "C+ compiler not found. Install c+ 0.4.0-alpha for Windows or pass -CPlus <path>."
        exit 1
    }
}

New-Item -ItemType Directory -Force -Path bin, dist | Out-Null
& $CPlus build src/cflex.cp --release --default --no-werror --sanitize=none -I src -o bin/cflex.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Copy-Item bin/cflex.exe dist/cflex-windows-x86_64.exe -Force
Write-Host "built bin/cflex.exe"
