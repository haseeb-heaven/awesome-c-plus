# Build csql-parser on Windows PowerShell with the C+ compiler (c+ 0.3.3-alpha).
# The parser uses only the C standard library, so the same sources compile on the
# Windows host build of c+ (the release binary would be csql-parser-windows-x64.exe).
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
$cplus = $env:CPLUS
if (-not $cplus) {
  $sdk = Join-Path $HOME ".capy\work\cplus-sdk\bin\c+.exe"
  if (Test-Path $sdk) { $cplus = $sdk }
  elseif (Get-Command c+ -ErrorAction SilentlyContinue) { $cplus = "c+" }
  else { Write-Error "C+ compiler not found. Install c+ 0.3.3-alpha or set CPLUS."; exit 1 }
}
New-Item -ItemType Directory -Force -Path bin, dist | Out-Null
& $cplus build src/csql_parser.cp --release --default --no-werror --sanitize=none -I src -o bin/csql-parser.exe
Copy-Item bin/csql-parser.exe dist/csql-parser-windows-x64.exe -Force
Write-Output "bin/csql-parser.exe"
