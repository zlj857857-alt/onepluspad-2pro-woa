[CmdletBinding()]
param(
    [ValidateSet('ARM64', 'x64')]
    [string] $Platform = 'ARM64'
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$project = Join-Path $PSScriptRoot 'ErhaiControlCenter.Native.vcxproj'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$msbuild = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -find 'MSBuild\Current\Bin\MSBuild.exe' |
    Select-Object -First 1
if (!$msbuild) { throw 'Visual Studio 2022 MSBuild was not found.' }

& $msbuild $project /restore /m /nologo /v:minimal /p:Configuration=Release "/p:Platform=$Platform"
if ($LASTEXITCODE -ne 0) { throw "MSBuild failed with exit code $LASTEXITCODE." }

$binary = Join-Path $PSScriptRoot "bin\$Platform\Release"
$files = @(
    'ErhaiControlCenter.Native.exe'
    'Microsoft.WindowsAppRuntime.Bootstrap.dll'
)
foreach ($file in $files) {
    if (!(Test-Path -LiteralPath (Join-Path $binary $file) -PathType Leaf)) {
        throw "The build did not produce $file."
    }
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
$output = Join-Path $repo 'out'
[void][IO.Directory]::CreateDirectory($output)
$name = "ErhaiControlCenter.Native-0.5.6-win-$($Platform.ToLowerInvariant())"
$archive = Join-Path $output "$name.zip"
$temporaryArchive = Join-Path $output "$name.$([guid]::NewGuid().ToString('N')).zip"
$temporaryFolder = Join-Path $output "$name.$([guid]::NewGuid().ToString('N'))"
try {
    [void][IO.Directory]::CreateDirectory($temporaryFolder)
    foreach ($file in $files) {
        Copy-Item -LiteralPath (Join-Path $binary $file) -Destination $temporaryFolder
    }
    $resources = Join-Path $binary 'resources.pri'
    if (Test-Path -LiteralPath $resources -PathType Leaf) {
        Copy-Item -LiteralPath $resources -Destination $temporaryFolder
    }
    foreach ($child in 'Assets', 'UI') {
        $folder = Join-Path $binary $child
        if (Test-Path -LiteralPath $folder -PathType Container) {
            Copy-Item -LiteralPath $folder -Destination $temporaryFolder -Recurse
        }
    }
    $xaml = Get-ChildItem -LiteralPath $binary -File -Filter '*.xbf'
    foreach ($file in $xaml) {
        Copy-Item -LiteralPath $file.FullName -Destination $temporaryFolder
    }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'README.md') -Destination $temporaryFolder
    [IO.Compression.ZipFile]::CreateFromDirectory($temporaryFolder, $temporaryArchive)
    Move-Item -LiteralPath $temporaryArchive -Destination $archive -Force

    [pscustomobject]@{
        Architecture = $Platform
        Archive = $archive
        ArchiveBytes = (Get-Item -LiteralPath $archive).Length
        ExtractedBytes = (Get-ChildItem -LiteralPath $temporaryFolder -Recurse -File |
            Measure-Object -Property Length -Sum).Sum
    }
}
finally {
    if (Test-Path -LiteralPath $temporaryFolder -PathType Container) {
        $resolvedOutput = (Resolve-Path -LiteralPath $output).Path.TrimEnd('\') + '\'
        $resolvedFolder = (Resolve-Path -LiteralPath $temporaryFolder).Path
        if ($resolvedFolder.StartsWith($resolvedOutput, [StringComparison]::OrdinalIgnoreCase) -and
            [IO.Path]::GetFileName($resolvedFolder) -eq [IO.Path]::GetFileName($temporaryFolder)) {
            Remove-Item -LiteralPath $resolvedFolder -Recurse -Force
        }
    }
    if (Test-Path -LiteralPath $temporaryArchive -PathType Leaf) {
        Remove-Item -LiteralPath $temporaryArchive -Force
    }
}
