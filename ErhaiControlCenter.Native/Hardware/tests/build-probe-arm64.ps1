# Builds a standalone ARM64 console probe using the same Hardware production
# sources as the app. It links no WinUI/Windows App SDK.
#
# Default: READ-ONLY probe (never calls SetTorch).
# -ControlledTorchWrite: builds the separately authorized bounded SET probe
# (20 mA, 3 second driver timeout, immediate readback/OFF/confirmation). Only
# use this variant with explicit permission and with the target initially off.

param(
    [switch]$ControlledTorchWrite
)

$ErrorActionPreference = 'Stop'
$testsDir = $PSScriptRoot
$hardwareDir = Split-Path -Parent $testsDir
$probeSource = if ($ControlledTorchWrite) { 'ControlledTorchProbe.cpp' } else { 'ReadOnlyProbe.cpp' }
$exeName = if ($ControlledTorchWrite) { 'ErhaiTorchControlledProbe.exe' } else { 'ErhaiHardwareProbe.exe' }
$buildSubdir = if ($ControlledTorchWrite) { 'build\probe-write-arm64' } else { 'build\probe-arm64' }
$buildDir = Join-Path $testsDir $buildSubdir
$exePath = Join-Path $buildDir $exeName

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) {
    throw 'Visual Studio Installer was not found.'
}
$vsRoot = & $vswhere -products '*' -property installationPath | Where-Object {
    Test-Path (Join-Path $_ 'VC\Tools\MSVC\*\bin\Hostx64\arm64\cl.exe') -PathType Leaf
} | Select-Object -First 1
if (-not $vsRoot) {
    throw 'Install the Visual Studio C++ ARM64 build tools.'
}

$vcvarsall = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvarsall.bat'
if (-not (Test-Path -LiteralPath $vcvarsall)) {
    throw "vcvarsall.bat not found under $vsRoot"
}

New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

$sources = @(Get-ChildItem -LiteralPath $hardwareDir -Filter '*.cpp' -File | Sort-Object Name | ForEach-Object {
    '"' + $_.FullName + '"'
})
$sources += '"' + (Join-Path $testsDir $probeSource) + '"'

$batch = Join-Path $buildDir 'build-probe-arm64.cmd'
$lines = @(
    '@echo off',
    ('call "' + $vcvarsall + '" amd64_arm64 >nul 2>nul'),
    'if errorlevel 1 exit /b 1',
    ('cd /d "' + $buildDir + '"'),
    ('cl /nologo /std:c++20 /EHsc /W4 /WX /permissive- /utf-8 /DUNICODE /D_UNICODE /I"' + $hardwareDir + '" /Fe:"' + $exePath + '" ' + ($sources -join ' ')),
    'exit /b %errorlevel%'
)
Set-Content -LiteralPath $batch -Value $lines -Encoding ascii

Write-Host "Building $probeSource -> $exeName with $($sources.Count) sources..."
& cmd.exe /d /c $batch
if ($LASTEXITCODE -ne 0) {
    throw "ARM64 probe build failed with exit code $LASTEXITCODE"
}
if (-not (Test-Path -LiteralPath $exePath)) {
    throw "Probe executable was not produced: $exePath"
}
$size = (Get-Item -LiteralPath $exePath).Length
Write-Host "Built $exePath ($size bytes)."
