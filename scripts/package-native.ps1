#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string] $CoreBundlePath,
    [string] $ExecutablePath,
    [string] $OutputPath,
    [switch] $ValidateOnly
)

# This packages an already audited upstream bundle; it never downloads or runs it.
# It deliberately omits demo executables, proprietary runtime libraries, accounts,
# sessions and cached audio. Use a fresh stage per run so stale data cannot leak.
$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$expectedCoreCommit = 'f732912783bce13e49a4521af73cbe18356972ff'
$expectedCoreRepository = 'https://github.com/InkCitrus/apple-music-native-core'
$bundleRoot = [IO.Path]::GetFullPath($CoreBundlePath).TrimEnd([IO.Path]::DirectorySeparatorChar)
$bundlePrefix = $bundleRoot + [IO.Path]::DirectorySeparatorChar
$artifactRoot = Join-Path $repoRoot 'artifacts'
if (-not $ExecutablePath) { $ExecutablePath = Join-Path $artifactRoot 'native/QuietMusicNative.exe' }
if (-not $OutputPath) { $OutputPath = Join-Path $artifactRoot 'QuietMusic-native-experimental-win-x64.zip' }
$ExecutablePath = [IO.Path]::GetFullPath($ExecutablePath)
$OutputPath = [IO.Path]::GetFullPath($OutputPath)

function Get-BundleFile([string] $Relative) {
    if ($Relative.Contains('\') -or $Relative.Contains(':') -or $Relative.StartsWith('/') -or
        @($Relative.Split('/') | Where-Object { $_ -in @('', '.', '..') }).Count -gt 0) {
        throw "Unsafe upstream file path: $Relative"
    }
    $fullPath = [IO.Path]::GetFullPath((Join-Path $bundleRoot $Relative))
    if (-not $fullPath.StartsWith($bundlePrefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Upstream path escapes the bundle: $Relative"
    }
    if (-not (Test-Path -LiteralPath $fullPath -PathType Leaf)) { throw "Missing upstream file: $Relative" }
    return $fullPath
}

if (-not (Test-Path -LiteralPath $bundleRoot -PathType Container)) { throw 'CoreBundlePath is not a directory.' }
if ((Get-Item -LiteralPath $bundleRoot).Attributes -band [IO.FileAttributes]::ReparsePoint) {
    throw 'CoreBundlePath must not be a link or junction.'
}
$allEntries = @(Get-ChildItem -LiteralPath $bundleRoot -Recurse -Force)
if ($allEntries | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }) {
    throw 'The upstream bundle contains a link or junction.'
}
$metadata = Get-Content -LiteralPath (Get-BundleFile 'build-info.json') -Raw | ConvertFrom-Json
if ($metadata.repository -ne $expectedCoreRepository -or $metadata.commit -ne $expectedCoreCommit -or
    $metadata.sourceDirty -ne $false -or $metadata.protocol -ne 1) {
    throw 'The bundle does not match the audited repository, commit and protocol.'
}
$hashes = @{}
foreach ($entry in $metadata.sha256.PSObject.Properties) {
    if ($entry.Value -notmatch '^[a-fA-F0-9]{64}$') { throw "Invalid upstream checksum: $($entry.Name)" }
    $file = Get-BundleFile $entry.Name
    if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $entry.Value) {
        throw "Upstream checksum mismatch: $($entry.Name)"
    }
    $hashes[$entry.Name] = $entry.Value
}
foreach ($file in ($allEntries | Where-Object { -not $_.PSIsContainer })) {
    $relative = [IO.Path]::GetRelativePath($bundleRoot, $file.FullName).Replace('\', '/')
    if ($relative -ne 'build-info.json' -and -not $hashes.ContainsKey($relative)) {
        throw "Unexpected unmanifested file in bundle: $relative"
    }
    if ($file.Name -match '^(MUSIC_TOKEN|DEVELOPER_TOKEN|STOREFRONT_ID|device-id|playback-plan\.json)$' -or
        $file.Extension -in @('.adi', '.wvd', '.sqlite', '.db', '.key', '.p12', '.pfx', '.p8', '.pem', '.pk8', '.jks', '.keystore')) {
        throw "Account or private runtime state is not allowed in a package: $relative"
    }
}

# This exact binary list is tied to the audited commit. In particular, do not
# accept arbitrary new DLLs just because a supplied manifest lists their hashes.
$coreBinaryFiles = @(
    'amcore.exe', 'libgcc_s_seh-1.dll', 'libstdc++-6.dll', 'libwinpthread-1.dll',
    'native/windows-amd64/native-helper.exe',
    'native/windows-amd64/libdrm_client.dll', 'native/windows-amd64/libhybris-core.dll',
    'native/windows-amd64/libgcc_s_seh-1.dll', 'native/windows-amd64/libstdc++-6.dll',
    'native/windows-amd64/libwinpthread-1.dll', 'native/windows-amd64/hybris-linker/q.so',
    'native/windows-amd64/rootfs/system/lib64/libandroid.so',
    'native/windows-amd64/rootfs/system/lib64/libOpenSLES.so',
    'native/windows-amd64/rootfs/system/lib64/libdl.so'
)
$selected = @('build-info.json')
foreach ($relative in $hashes.Keys) {
    $allowed = $relative -in $coreBinaryFiles -or
        $relative -in @('LICENSE', 'THIRD_PARTY.md', 'corresponding-source.tar.gz', 'native/windows-amd64/manifest.json') -or
        $relative -match '^licenses/.+'
    if ($allowed) { $selected += $relative }
}
foreach ($required in ($coreBinaryFiles + @('LICENSE', 'THIRD_PARTY.md', 'corresponding-source.tar.gz', 'native/windows-amd64/manifest.json'))) {
    if ($required -notin $selected) { throw "Required core package file is missing: $required" }
}
if (-not ($selected | Where-Object { $_.StartsWith('licenses/') })) { throw 'Upstream dependency license files are missing.' }
if ($ValidateOnly) {
    [pscustomobject]@{
        coreCommit = $expectedCoreCommit
        verifiedFiles = $hashes.Count
        selectedFiles = $selected.Count
        excludedFiles = @($hashes.Keys | Where-Object { $_ -notin $selected } | Sort-Object)
        proprietaryRuntimeIncluded = $false
        accountStateIncluded = $false
    } | ConvertTo-Json -Depth 3
    return
}
if (-not (Test-Path -LiteralPath $ExecutablePath -PathType Leaf)) { throw 'Build the native frontend first.' }
$jsonLicense = Join-Path $repoRoot 'native/third_party/LICENSE.json.MIT'
if (-not (Test-Path -LiteralPath $jsonLicense -PathType Leaf)) { throw 'The nlohmann JSON MIT notice is missing.' }

$stageParent = Join-Path $artifactRoot ('native-packages/' + [Guid]::NewGuid().ToString('N'))
$stage = Join-Path $stageParent 'QuietMusic-native-experimental-win-x64'
$backend = Join-Path $stage 'backend'
[IO.Directory]::CreateDirectory($backend) | Out-Null
Copy-Item -LiteralPath $ExecutablePath -Destination (Join-Path $stage 'QuietMusicNative.exe')
Copy-Item -LiteralPath (Join-Path $repoRoot 'LICENSE') -Destination (Join-Path $stage 'LICENSE')
Copy-Item -LiteralPath $jsonLicense -Destination (Join-Path $stage 'LICENSE.json.MIT')
Copy-Item -LiteralPath (Join-Path $repoRoot 'native/README.txt') -Destination (Join-Path $stage 'README.txt')
Copy-Item -LiteralPath (Join-Path $repoRoot 'native/VALIDATION.txt') -Destination (Join-Path $stage 'VALIDATION.txt')
foreach ($relative in ($selected | Sort-Object)) {
    $destination = Join-Path $backend $relative
    [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($destination)) | Out-Null
    Copy-Item -LiteralPath (Get-BundleFile $relative) -Destination $destination
}
$packageInfo = [ordered]@{
    status = 'experimental'
    frontendCommit = (& git -C $repoRoot rev-parse HEAD)
    frontendSourceDirty = [bool](& git -C $repoRoot status --porcelain -- native scripts/build-native.ps1 scripts/package-native.ps1)
    coreRepository = $expectedCoreRepository
    coreCommit = $expectedCoreCommit
    upstreamBuildInfo = 'backend/build-info.json'
    proprietaryRuntimeIncluded = $false
    accountStateIncluded = $false
    sha256 = [ordered]@{}
}
foreach ($file in (Get-ChildItem -LiteralPath $stage -File -Recurse | Sort-Object FullName)) {
    $relative = [IO.Path]::GetRelativePath($stage, $file.FullName).Replace('\', '/')
    $packageInfo.sha256[$relative] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
}
$manifest = $packageInfo | ConvertTo-Json -Depth 6
[IO.File]::WriteAllText((Join-Path $stage 'package-info.json'), $manifest, [Text.UTF8Encoding]::new($false))
[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($OutputPath)) | Out-Null
Compress-Archive -LiteralPath $stage -DestinationPath $OutputPath -Force
$checksum = (Get-FileHash -LiteralPath $OutputPath -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText(($OutputPath + '.sha256'), ($checksum + '  ' + [IO.Path]::GetFileName($OutputPath) + "`n"), [Text.UTF8Encoding]::new($false))
Write-Output "Created experimental package: $OutputPath"
Write-Output "Staging directory: $stage"
Write-Output "SHA256: $checksum"
