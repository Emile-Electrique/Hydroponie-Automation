<#
.SYNOPSIS
    Regenerate the localt.hydroponics.v1 JSON fixtures and the golden test header
    from the real hydro_core serializers.

.DESCRIPTION
    Compiles tools/gen_fixtures/gen_fixtures.cpp together with lib/hydro_core using
    the MinGW toolchain PlatformIO installs for the host_test environment
    (platformio/windows_x86), then writes:
      docs/schemas/fixtures/valid/*.json
      docs/schemas/fixtures/invalid/*.json
      test/test_records/golden_records.h

    Run `pio test -e host_test` once first so the toolchain and ArduinoJson are
    present. Needs no network access.

    Regenerating changes the golden header: only do it for an intentional wire
    contract change (made together with the PC adapter, schemas and docs), or
    when adding new fixtures.
#>
[CmdletBinding()]
param()

$root = Split-Path -Parent $PSScriptRoot
$gcc = Join-Path $env:USERPROFILE '.platformio\packages\toolchain-gccmingw32\bin'
if (-not (Test-Path (Join-Path $gcc 'g++.exe'))) {
    Write-Error "MinGW toolchain not found at $gcc. Run: pio test -e host_test"
    exit 1
}
$json = Join-Path $root '.pio\libdeps\host_test\ArduinoJson\src'
if (-not (Test-Path $json)) {
    Write-Error "ArduinoJson not found at $json. Run: pio test -e host_test"
    exit 1
}

$env:PATH = "$gcc;$env:PATH"
$out = Join-Path $root '.pio\gen_fixtures.exe'
$sources = @(Join-Path $root 'tools\gen_fixtures\gen_fixtures.cpp') +
           @(Get-ChildItem (Join-Path $root 'lib\hydro_core\src\*.cpp') | ForEach-Object { $_.FullName })

foreach ($d in @('docs\schemas\fixtures\valid', 'docs\schemas\fixtures\valid\kinds', 'docs\schemas\fixtures\invalid',
                 'docs\schemas\fixtures\collector\valid', 'docs\schemas\fixtures\collector\invalid',
                 'docs\schemas\fixtures\status', 'test\test_records')) {
    New-Item -ItemType Directory -Force (Join-Path $root $d) | Out-Null
}

$inc = @(
    "-I$(Join-Path $root 'lib\hydro_core\src')",
    "-I$(Join-Path $root 'test\support')",
    "-I$json"
)
& g++ -std=gnu++11 -O1 -Wall $inc $sources -o $out
if ($LASTEXITCODE -ne 0) {
    Write-Error 'gen_fixtures build failed'
    exit 1
}

Push-Location $root
try {
    & $out 'docs/schemas/fixtures' 'test/test_records/golden_records.h'
    $code = $LASTEXITCODE
} finally {
    Pop-Location
}
if ($code -ne 0) {
    Write-Error 'gen_fixtures reported errors'
    exit 1
}
