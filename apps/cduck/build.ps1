# Build cduck with the C+ compiler on Windows (PowerShell 5+).
#
# Requires the C+ SDK (c+ 0.4.0-alpha, Windows x86-64 or arm64 build) on PATH
# or in %USERPROFILE%\.capy\work\cplus-sdk-0.4.0\bin. The engine is plain C over the
# C standard library and libm; this script mirrors build.sh (CLI + library).
# STATUS: not validated on Windows from the macOS development host. The build
# command is the same one build.sh uses on macOS/Linux; the library archive
# step uses llvm-ar if available and is skipped otherwise.
$ErrorActionPreference = "Stop"
Set-Location -Path $PSScriptRoot

if (-not (Get-Command c+ -ErrorAction SilentlyContinue)) {
    $sdk = Join-Path $HOME ".capy\work\cplus-sdk-0.4.0\bin"
    if (Test-Path $sdk) { $env:PATH = "$sdk;$env:PATH" }
}
if (-not (Get-Command c+ -ErrorAction SilentlyContinue)) {
    Write-Error "c+ compiler not found. Install the C+ SDK (see README) and add bin\ to PATH."
    exit 1
}

$mode = "--release"
if ($args.Count -gt 0 -and $args[0] -eq "--debug") { $mode = "--debug" }

New-Item -ItemType Directory -Force -Path bin | Out-Null
New-Item -ItemType Directory -Force -Path dist | Out-Null

& c+ build src/cduck.cp $mode --default --no-werror --sanitize=none -I src -l m -o bin/cduck.exe
if ($LASTEXITCODE -ne 0) { Write-Error "cduck CLI build failed"; exit $LASTEXITCODE }

$arOk = $false
& c+ build src/cduck_embed.cp $mode --default --no-werror --sanitize=none -I src -c -o bin/cduck_embed.o 2>$null
if ($LASTEXITCODE -eq 0) {
    $ar = Get-Command llvm-ar -ErrorAction SilentlyContinue
    if (-not $ar) { $ar = Get-Command ar -ErrorAction SilentlyContinue }
    if ($ar) {
        & $ar.Source rcs dist/libcduck.a bin/cduck_embed.o
        if ($LASTEXITCODE -eq 0) { $arOk = $true }
    } else {
        Write-Warning "no ar/llvm-ar found; skipping dist/libcduck.a (CLI is still usable)"
    }
} else {
    Write-Warning "library object build failed; CLI is still usable"
}

Copy-Item -Force src/cduck.h dist/cduck.h
Write-Host "built bin/cduck.exe"
if ($arOk) { Write-Host "built dist/libcduck.a" }
Write-Host "bin/cduck.exe"
