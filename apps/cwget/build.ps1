# Build cwget on Windows with the C+ Windows SDK.
#
# Status: cwget is written against POSIX (pthreads, pwrite, ftruncate, isatty)
# and libcurl.  C+ 0.3.3-alpha ships no Windows compiler binary, so this script
# is a documented best-effort build: it compiles when a c+ executable and a
# libcurl import library (vcpkg or the curl-for-win package) are available,
# and otherwise exits with a clear message instead of producing a broken
# binary.
#
#   .\build.ps1            release build -> bin\cwget.exe
#   .\build.ps1 -Debug     debug build
param(
    [switch]$Debug,
    [string]$CPlus = $env:CPLUS
)

$ErrorActionPreference = "Stop"
$ProjectDir = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not $CPlus) {
    $candidates = @(
        "$env:USERPROFILE\.capy\work\cplus-sdk\bin\c+.exe",
        "c+"
    )
    foreach ($c in $candidates) {
        if (Get-Command $c -ErrorAction SilentlyContinue) { $CPlus = $c; break }
    }
}
if (-not $CPlus) {
    Write-Error "C+ compiler not found. Install the C+ Windows SDK and set CPLUS=path\to\c+.exe."
    exit 1
}

$curlLib = $env:CURL_LIB_DIR
if (-not $curlLib) {
    foreach ($p in @("C:\vcpkg\installed\x64-windows\lib", "C:\curl\lib")) {
        if (Test-Path $p) { $curlLib = $p; break }
    }
}
if (-not $curlLib) {
    Write-Error "libcurl import library not found. Install libcurl (e.g. vcpkg install curl:x64-windows) and set CURL_LIB_DIR."
    exit 1
}

$mode = if ($Debug) { "--debug" } else { "--release --sanitize=none" }
New-Item -ItemType Directory -Force -Path "$ProjectDir\bin" | Out-Null
$out = "$ProjectDir\bin\cwget.exe"
$argsList = @(
    "build", "$ProjectDir\src\cwget.cp"
) + ($mode -split " ") + @(
    "--default", "--no-werror", "-I", "$ProjectDir\src", "-o", $out, "--",
    "-L$curlLib", "-lcurl", "-lws2_32", "-lm"
)
& $CPlus @argsList
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Output "built $out"
