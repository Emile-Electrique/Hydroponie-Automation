<#
.SYNOPSIS
    Regenerate tools/web_mock/config.json (GET /api/config shape) from the real
    hydro_core configuration writers, for the browser mock.

.DESCRIPTION
    Uses the MinGW toolchain PlatformIO installs for host_test. Run
    `pio test -e host_test` once first so the toolchain and ArduinoJson exist.
#>
[CmdletBinding()]
param()

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$gcc = Join-Path $env:USERPROFILE '.platformio\packages\toolchain-gccmingw32\bin'
$json = Join-Path $root '.pio\libdeps\host_test\ArduinoJson\src'
if (-not (Test-Path (Join-Path $gcc 'g++.exe')) -or -not (Test-Path $json)) {
    Write-Error 'MinGW toolchain or ArduinoJson missing. Run: pio test -e host_test'
    exit 1
}
$env:PATH = "$gcc;$env:PATH"
$out = Join-Path $root '.pio\gen_mock_data.exe'
$sources = @(Join-Path $root 'tools\web_mock\gen_mock_data.cpp') +
           @(Get-ChildItem (Join-Path $root 'lib\hydro_core\src\*.cpp') | ForEach-Object { $_.FullName })
$inc = @("-I$(Join-Path $root 'lib\hydro_core\src')", "-I$(Join-Path $root 'test\support')", "-I$json")
& g++ -std=gnu++11 -O1 -Wall $inc $sources -o $out
if ($LASTEXITCODE -ne 0) { Write-Error 'gen_mock_data build failed'; exit 1 }
& $out (Join-Path $root 'tools\web_mock\config.json')
exit $LASTEXITCODE
