#requires -Version 7.0
[CmdletBinding()]
param(
    [ValidateSet('Release', 'Debug')]
    [string] $Configuration = 'Release',
    [string] $CMakePath,
    [string] $Generator,
    [switch] $RunTests
)

# Build only our Win32 frontend. No native-core download, login or runtime setup.
$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$sourceDirectory = Join-Path $repoRoot 'native'
$buildDirectory = Join-Path $repoRoot 'artifacts/native-build'
$outputDirectory = Join-Path $repoRoot 'artifacts/native'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) {
    throw 'Visual Studio Installer is required. Install Visual Studio C++ Desktop development tools.'
}
$installations = @(& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json | ConvertFrom-Json)
if ($LASTEXITCODE -ne 0 -or $installations.Count -eq 0) {
    throw 'No Visual Studio installation with the x64 C++ compiler was found.'
}
$installation = $installations[0]
if (-not $CMakePath) {
    $bundledCMake = Join-Path $installation.installationPath 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
    if (Test-Path -LiteralPath $bundledCMake -PathType Leaf) {
        $CMakePath = $bundledCMake
    }
    else {
        $cmakeCommand = Get-Command cmake.exe -ErrorAction SilentlyContinue
        if (-not $cmakeCommand) { throw 'CMake was not found. Install the Visual Studio C++ CMake tools.' }
        $CMakePath = $cmakeCommand.Source
    }
}
if (-not $Generator) {
    $majorVersion = ([Version]$installation.installationVersion).Major
    $Generator = switch ($majorVersion) {
        18 { 'Visual Studio 18 2026' }
        17 { 'Visual Studio 17 2022' }
        default { throw "Select a supported -Generator for Visual Studio $majorVersion." }
    }
}
foreach ($required in @('CMakeLists.txt', 'QuietMusic/main.cpp', 'QuietMusic/backend.cpp', 'QuietMusic/app.manifest', 'third_party/json.hpp')) {
    if (-not (Test-Path -LiteralPath (Join-Path $sourceDirectory $required) -PathType Leaf)) {
        throw "Missing native build source: $required"
    }
}

& $CMakePath -S $sourceDirectory -B $buildDirectory -G $Generator -A x64 `
    "-DCMAKE_GENERATOR_INSTANCE=$($installation.installationPath)" `
    "-DQUIET_MUSIC_OUTPUT_DIRECTORY=$outputDirectory"
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed with exit code $LASTEXITCODE." }
& $CMakePath --build $buildDirectory --config $Configuration --parallel 2
if ($LASTEXITCODE -ne 0) { throw "Native build failed with exit code $LASTEXITCODE." }
$executable = Join-Path $outputDirectory 'QuietMusicNative.exe'
if (-not (Test-Path -LiteralPath $executable -PathType Leaf)) { throw 'The native executable was not produced.' }
Write-Output "Built: $executable"
Write-Output "Size: $((Get-Item -LiteralPath $executable).Length) bytes"
if ($RunTests) {
    # Visual Studio's bundled CMake is not necessarily on PATH. Use its matching
    # CTest rather than assuming that a separate system installation exists.
    $ctest = Join-Path (Split-Path -Parent $CMakePath) 'ctest.exe'
    if (-not (Test-Path -LiteralPath $ctest -PathType Leaf)) { throw 'CTest was not found beside the selected CMake.' }
    & $ctest --test-dir $buildDirectory -C $Configuration --output-on-failure
    if ($LASTEXITCODE -ne 0) { throw "Native tests failed with exit code $LASTEXITCODE." }
}
