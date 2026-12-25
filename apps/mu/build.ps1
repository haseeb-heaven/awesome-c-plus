# Build mu on Windows with the C+ compiler (c+ v0.3.3-alpha).
#
# Functional status: the source compiles on Windows (the raw POSIX-socket
# transport is compiled out under _WIN32); every http:// and https:// URL goes
# through the bundled curl.exe transport, and --mock works without any network.
# Prerequisite: c+ on PATH (or set $env:CPLUS) and curl.exe (ships with Windows 10+).
#
#   pwsh -File build.ps1
$ErrorActionPreference = "Stop"
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Root = Split-Path -Parent (Split-Path -Parent $Here)
$CPlus = if ($env:CPLUS) { $env:CPLUS } else { "c+" }

New-Item -ItemType Directory -Force -Path (Join-Path $Here "bin") | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $Root "dist\mu") | Out-Null

& $CPlus build (Join-Path $Here "src\main.cp") --release --sanitize=none -o (Join-Path $Here "bin\mu.exe")
if ($LASTEXITCODE -ne 0) { throw "c+ build failed with exit code $LASTEXITCODE" }
Write-Host "built $(Join-Path $Here 'bin\mu.exe')"
