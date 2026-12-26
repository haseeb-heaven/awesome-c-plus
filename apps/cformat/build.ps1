<#
.SYNOPSIS
    Build cformat with the C+ compiler on Windows.

.DESCRIPTION
    Compiles src/cformat.cp into bin/cformat.exe using $env:CPLUS (falling
    back to `c+` on PATH). Release builds also copy the binary to
    dist/cformat-windows-x86_64.exe.

    The formatter itself is portable C17 (plus the C+ class/resource
    lowering) and uses only the C standard library and the cplus/cplus.h
    macros, so the Windows path is expected to work wherever the C+ Windows
    SDK is installed. It has not been run on a Windows machine in this
    repository (the CI runners are macOS and Linux) - see README.md.
#>
param([switch]$Release)
$ErrorActionPreference = "Stop"

$ProjectDir = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $ProjectDir

$Cplus = $env:CPLUS
if (-not $Cplus) {
    $sdk = Join-Path $env:USERPROFILE ".capy\work\cplus-sdk-0.4.0\bin\c+.exe"
    if (Test-Path $sdk) {
        $Cplus = $sdk
    } else {
        $cmd = Get-Command c+ -ErrorAction SilentlyContinue
        if ($cmd) { $Cplus = $cmd.Source }
    }
}
if (-not $Cplus) {
    Write-Error "C+ compiler not found. Install c+ 0.4.0-alpha or set `$env:CPLUS."
    exit 1
}

$Mode = if ($Release) { "--release" } else { "--debug" }
New-Item -ItemType Directory -Force -Path bin | Out-Null

& $Cplus build src/cformat.cp $Mode --default --no-werror --sanitize=none -I src -o bin/cformat.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Release) {
    New-Item -ItemType Directory -Force -Path dist | Out-Null
    Copy-Item bin/cformat.exe dist/cformat-windows-x86_64.exe -Force
}
Write-Output "bin/cformat.exe"
