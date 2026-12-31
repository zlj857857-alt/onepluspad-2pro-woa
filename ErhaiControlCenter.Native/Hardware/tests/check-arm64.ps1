# Cross-compiles every production Hardware/*.cpp for ARM64 with /W4 /WX.
# This is a compile-only gate: it does not link the WinUI app and cannot run the
# ARM64 objects on an x64 host. Run run-tests.ps1 for the executable x64 tests.

$ErrorActionPreference = 'Stop'
$testsDir = $PSScriptRoot
$hardwareDir = Split-Path -Parent $testsDir
$buildDir = Join-Path $testsDir 'build\arm64'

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
if ($sources.Count -lt 8) {
    throw "Unexpected Hardware source count: $($sources.Count)"
}

$batch = Join-Path $buildDir 'compile-arm64.cmd'
$lines = @(
    '@echo off',
    ('call "' + $vcvarsall + '" amd64_arm64 >nul 2>nul'),
    'if errorlevel 1 exit /b 1',
    ('cd /d "' + $buildDir + '"'),
    ('cl /nologo /c /std:c++20 /EHsc /W4 /WX /permissive- /utf-8 /DUNICODE /D_UNICODE /I"' + $hardwareDir + '" ' + ($sources -join ' ')),
    'exit /b %errorlevel%'
)
Set-Content -LiteralPath $batch -Value $lines -Encoding ascii

Write-Host "Compiling $($sources.Count) Hardware sources for ARM64 (compile-only)..."
& cmd.exe /d /c $batch
if ($LASTEXITCODE -ne 0) {
    throw "ARM64 compile check failed with exit code $LASTEXITCODE"
}

$objects = @(Get-ChildItem -LiteralPath $buildDir -Filter '*.obj' -File)
if ($objects.Count -ne $sources.Count) {
    throw "Expected $($sources.Count) ARM64 objects, found $($objects.Count)"
}
Write-Host "ARM64 compile check passed: $($objects.Count) objects in $buildDir."
