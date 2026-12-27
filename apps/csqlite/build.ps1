# Build csqlite on Windows with the C+ compiler.
# The C+ 0.4.0-alpha release includes Windows compiler archives; csqlite's
# pager still uses POSIX pread/pwrite/fcntl, so see the README for status.
param([switch]$Release)

$ErrorActionPreference = "Stop"
$projectDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$cplus = if ($env:CPLUS) { $env:CPLUS } else { "c+" }

if (-not (Get-Command $cplus -ErrorAction SilentlyContinue)) {
    [Console]::Error.WriteLine("csqlite: the C+ compiler (c+) was not found in PATH. Install the C+ 0.4.0-alpha Windows archive and set CPLUS to c+.exe.")
    exit 1
}

$mode = if ($Release) { "--release" } else { "--debug" }
New-Item -ItemType Directory -Force -Path (Join-Path $projectDir "bin") | Out-Null

& $cplus (Join-Path $projectDir "src/csqlite.cp") $mode --sanitize=none -o (Join-Path $projectDir "bin/csqlite.exe")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $cplus -c (Join-Path $projectDir "src/csqlite_lib.cp") $mode --sanitize=none -o (Join-Path $projectDir "bin/csqlite.o")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Output "bin/csqlite.exe"
