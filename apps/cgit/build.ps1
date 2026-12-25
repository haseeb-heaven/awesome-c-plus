# Build cgit on Windows with the C+ compiler (c+ v0.3.3-alpha).
#
# NOTE: the 0.3.3-alpha toolchain ships no Windows compiler asset, and cgit
# links the system zlib and libcurl C ABIs. On Windows those come from vcpkg
# (zlib + curl) and the c+ build would need to be run from a Developer shell.
# This script asserts the required toolchain is present and fails clearly
# otherwise; it has NOT been exercised in this repository's CI.
param(
    [ValidateSet("--release", "--debug")]
    [string]$Mode = "--release"
)

$ErrorActionPreference = "Stop"
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Cplus = $env:CPLUS
if (-not $Cplus) {
    $candidate = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk\bin\c+.exe"
    if (Test-Path $candidate) { $Cplus = $candidate }
    elseif (Get-Command c+ -ErrorAction SilentlyContinue) { $Cplus = "c+" }
    else {
        Write-Error "c+ compiler not found. Install the C+ SDK (v0.3.3-alpha) or set CPLUS."
        exit 1
    }
}

New-Item -ItemType Directory -Force -Path (Join-Path $Here "bin"), (Join-Path $Here "dist") | Out-Null
& $Cplus build (Join-Path $Here "src\cgit.cp") $Mode --sanitize=none --no-werror -I (Join-Path $Here "src") -l z -l curl -o (Join-Path $Here "bin\cgit.exe")
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Output "bin\cgit.exe"
