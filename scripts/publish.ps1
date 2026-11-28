[CmdletBinding()]
param(
    [ValidateSet('win-x64', 'win-arm64')]
    [string] $Runtime = 'win-x64'
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$project = Join-Path $repoRoot 'src/QuietMusic/QuietMusic.csproj'
$artifactRoot = Join-Path $repoRoot 'artifacts'
$publishDirectory = Join-Path $artifactRoot "QuietMusic-$Runtime"
$zipPath = Join-Path $artifactRoot "QuietMusic-$Runtime.zip"

if (-not (Test-Path -LiteralPath $project -PathType Leaf)) {
    throw "Project not found: $project"
}

# All output stays inside this checkout. No runtime or browser installation is modified.
New-Item -ItemType Directory -Path $publishDirectory -Force | Out-Null
& dotnet publish $project `
    --configuration Release `
    --runtime $Runtime `
    --self-contained true `
    --output $publishDirectory `
    -p:PublishSingleFile=true `
    -p:IncludeNativeLibrariesForSelfExtract=true `
    -p:EnableCompressionInSingleFile=true `
    -p:DebugType=None `
    -p:DebugSymbols=false
if ($LASTEXITCODE -ne 0) {
    throw "dotnet publish failed with exit code $LASTEXITCODE"
}

$executable = Join-Path $publishDirectory 'QuietMusic.exe'
if (-not (Test-Path -LiteralPath $executable -PathType Leaf)) {
    throw "Expected executable was not produced: $executable"
}
Copy-Item -LiteralPath (Join-Path $repoRoot 'README.md') -Destination $publishDirectory -Force
Copy-Item -LiteralPath (Join-Path $repoRoot 'LICENSE') -Destination $publishDirectory -Force
# Archive only the shipping files, never an older build's extra files.
Compress-Archive -LiteralPath $executable, (Join-Path $publishDirectory 'README.md'), (Join-Path $publishDirectory 'LICENSE') `
    -DestinationPath $zipPath -Force
$hash = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  QuietMusic-$Runtime.zip" | Set-Content -LiteralPath "$zipPath.sha256" -Encoding ascii
Write-Output "Created: $zipPath"
Write-Output "SHA256: $hash"
