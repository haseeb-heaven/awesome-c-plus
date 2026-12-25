# Build python-parser with the C+ compiler on Windows (PowerShell 5+).
# Requires the C+ SDK (c+ v0.3.3-alpha, Windows x86-64 build) on PATH or in
# %USERPROFILE%\.capy\work\cplus-sdk\bin. The source uses only the C standard
# library, so it builds unchanged on the Windows host.
$ErrorActionPreference = "Stop"
Set-Location -Path $PSScriptRoot
if (-not (Get-Command c+ -ErrorAction SilentlyContinue)) {
    $sdk = Join-Path $HOME ".capy\work\cplus-sdk\bin"
    if (Test-Path $sdk) { $env:PATH = "$sdk;$env:PATH" }
}
if (-not (Get-Command c+ -ErrorAction SilentlyContinue)) {
    Write-Error "c+ compiler not found. Install the C+ SDK (see README) and add bin\ to PATH."
    exit 1
}
New-Item -ItemType Directory -Force -Path bin | Out-Null
& c+ build src/python_parser.cp --release --sanitize=none -o bin/python-parser.exe
if ($LASTEXITCODE -ne 0) { Write-Error "build failed"; exit $LASTEXITCODE }
Write-Host "built bin/python-parser.exe"
