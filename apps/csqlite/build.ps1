# Build csqlite on Windows with the C+ compiler.
# The C+ toolchain (c+ 0.3.3-alpha) is currently distributed for macOS/Linux;
# see the project README for the Windows status.
param([switch]$Release)

$ErrorActionPreference = "Stop"
$projectDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$cplus = if ($env:CPLUS) { $env:CPLUS } else { "c+" }

if (-not (Get-Command $cplus -ErrorAction SilentlyContinue)) {
    [Console]::Error.WriteLine("csqlite: the C+ compiler (c+) was not found in PATH. The C+ 0.3.3-alpha toolchain currently ships macOS and Linux builds; set CPLUS to a Windows build when one is available.")
    exit 1
}

$mode = if ($Release) { "--release" } else { "--debug" }
New-Item -ItemType Directory -Force -Path (Join-Path $projectDir "bin") | Out-Null

& $cplus build (Join-Path $projectDir "src/csqlite.cp") $mode --sanitize=none -o (Join-Path $projectDir "bin/csqlite.exe")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $cplus -c (Join-Path $projectDir "src/csqlite_lib.cp") $mode --sanitize=none -o (Join-Path $projectDir "bin/csqlite.o")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Output "bin/csqlite.exe"
