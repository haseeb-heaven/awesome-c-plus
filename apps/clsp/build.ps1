# Build clsp on Windows with the C+ Windows SDK.
# The sources use only stdio/stdlib/string (POSIX open_memstream is used by
# the in-process selftest only). The C+ 0.3.3-alpha Windows SDK is not
# available on this machine, so this script is provided for parity with the
# other showcase projects and has not been exercised on Windows.
param([switch]$Release)

$ErrorActionPreference = "Stop"
$Cplus = $env:CPLUS
if (-not $Cplus) {
    if (Test-Path "$env:USERPROFILE\.capy\work\cplus-sdk\bin\c+.exe") {
        $Cplus = "$env:USERPROFILE\.capy\work\cplus-sdk\bin\c+.exe"
    } elseif (Get-Command c+ -ErrorAction SilentlyContinue) {
        $Cplus = "c+"
    } else {
        Write-Error "C+ compiler not found. Install c+ 0.3.3-alpha for Windows or set CPLUS=/path/to/c+."
        exit 1
    }
}

$Mode = if ($Release) { "--release" } else { "--debug" }
Set-Location $PSScriptRoot
New-Item -ItemType Directory -Force -Path bin | Out-Null
& $Cplus build src/clsp.cp $Mode --default --no-werror --sanitize=none -I src -o bin/clsp.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
New-Item -ItemType Directory -Force -Path dist | Out-Null
Copy-Item bin/clsp.exe dist/clsp-windows-x86_64.exe -Force
Write-Output "bin/clsp.exe"
