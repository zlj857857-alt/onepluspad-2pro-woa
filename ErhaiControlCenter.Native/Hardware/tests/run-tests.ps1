param(
    [switch]$SkipLive
)

$ErrorActionPreference = 'Stop'
$testsDir = $PSScriptRoot
$hardwareDir = Split-Path -Parent $testsDir
$buildDir = Join-Path $testsDir 'build'
$exePath = Join-Path $buildDir 'HardwareTests.exe'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) {
    throw 'Visual Studio Installer was not found.'
}
$vsRoot = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsRoot) {
    throw 'Install the Visual Studio C++ x64 build tools.'
}

$vcvars = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars)) {
    throw "vcvars64.bat not found under $vsRoot"
}

New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

$sources = @(Get-ChildItem -LiteralPath $hardwareDir -Filter '*.cpp' -File | Sort-Object Name | ForEach-Object {
    '"' + $_.FullName + '"'
})
$sources += '"' + (Join-Path $testsDir 'HardwareTests.cpp') + '"'
if ($sources.Count -lt 8) {
    throw "Unexpected Hardware source count: $($sources.Count)"
}

# Build through vcvars64.bat so the script also works outside a Developer
# Command Prompt. Objects land in tests/build; nothing is written to Hardware/.
$batch = Join-Path $buildDir 'build-tests.cmd'
$lines = @(
    '@echo off',
    ('call "' + $vcvars + '" >nul 2>nul'),
    'if errorlevel 1 exit /b 1',
    ('cd /d "' + $buildDir + '"'),
    ('cl /nologo /std:c++20 /EHsc /W4 /WX /permissive- /utf-8 /DUNICODE /D_UNICODE /I"' + $hardwareDir + '" /Fe:"' + $exePath + '" ' + ($sources -join ' ')),
    'exit /b %errorlevel%'
)
Set-Content -LiteralPath $batch -Value $lines -Encoding ascii

Write-Host "Building HardwareTests.exe (x64) with $($sources.Count) sources..."
& cmd.exe /d /c $batch
if ($LASTEXITCODE -ne 0) {
    throw "HardwareTests build failed with exit code $LASTEXITCODE"
}

$argsList = @()
if ($SkipLive) {
    $argsList += '--skip-live'
}
Write-Host "Running HardwareTests.exe..."
& $exePath @argsList
$testExit = $LASTEXITCODE
if ($testExit -ne 0) {
    throw "HardwareTests failed with exit code $testExit"
}
Write-Host "All Hardware tests passed."
