# Build cmemprof on Windows with the C+ compiler.
#
# The analyzer CLI (src/cmemprof.cp) is plain C and builds with the C+ 0.4.0-alpha
# Windows archive: `cmemprof report trace` and `cmemprof --selftest` work on
# Windows. The interposer runtime (src/libcmemprof.cp) uses the macOS
# __DATA,__interpose mechanism and the ELF LD_PRELOAD mechanism; there is no
# Windows equivalent in this implementation, so `cmemprof run` is not supported
# on Windows (build the trace on macOS/Linux and analyze it here).
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

$cplus = $env:CPLUS
if (-not $cplus) {
    $cmd = Get-Command c+ -ErrorAction SilentlyContinue
    if ($cmd) { $cplus = $cmd.Source }
}
if (-not $cplus) {
    Write-Error "C+ compiler not found. Install c+ 0.4.0-alpha (Windows x64/arm64 archive) and set CPLUS or add c+ to PATH."
    exit 1
}
New-Item -ItemType Directory -Force -Path bin | Out-Null
& $cplus src\cmemprof.cp --release --default --no-werror --sanitize=none -o bin\cmemprof.exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "built bin\cmemprof.exe (report + selftest only; run needs macOS/Linux)"
