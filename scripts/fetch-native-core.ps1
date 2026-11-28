#requires -Version 7.0
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$download = Join-Path $repoRoot 'artifacts/native-core-bundle'
$expanded = Join-Path $repoRoot 'artifacts/native-core-extracted'
$zip = Join-Path $download 'amcore-0.2.0-windows-amd64.zip'
$expectedHash = 'aeb540d2b98093cb967b8285249c16448f67a3978d263bb5c84b2830a494f8ab'
# Reject linked cache/extraction roots before writing or recursively inspecting them.
# Check the shared artifacts parent too: a safe-looking child may sit below a junction.
foreach ($directory in @((Join-Path $repoRoot 'artifacts'), $download, $expanded)) {
    if (Test-Path -LiteralPath $directory) {
        $item = Get-Item -LiteralPath $directory -Force
        if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Cache and extraction directories must be ordinary directories: $directory"
        }
    }
}
if ((Test-Path -LiteralPath $zip) -and
    ((Get-Item -LiteralPath $zip -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
    throw 'The cached core archive must not be a link.'
}
[IO.Directory]::CreateDirectory($download) | Out-Null
if (-not (Test-Path -LiteralPath $zip)) {
    & gh run download 44324601156 --repo InkCitrus/apple-music-native-core `
        --name amcore-release-windows-amd64 --dir $download
    if ($LASTEXITCODE -ne 0) { throw 'Unable to download the pinned public CI artifact. Check gh login/network or build the pinned upstream source.' }
}
if ((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ine $expectedHash) { throw 'Pinned core archive checksum mismatch.' }
# Reject path traversal and links before unpacking third-party archives.
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
try {
    foreach ($entry in $archive.Entries) {
        $name = $entry.FullName.Replace('\', '/')
        $parts = $name.TrimEnd('/').Split('/')
        if ($name.StartsWith('/') -or $name.Contains(':') -or $parts -contains '..' -or $parts -contains '.' -or
            (($entry.ExternalAttributes -shr 16) -band 0xF000) -eq 0xA000) { throw 'Unsafe core archive entry.' }
    }
} finally { $archive.Dispose() }
if (Test-Path -LiteralPath $expanded) {
    if (Get-ChildItem -LiteralPath $expanded -Recurse -Force | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }) { throw 'Extraction target contains links.' }
}
Expand-Archive -LiteralPath $zip -DestinationPath $expanded -Force
& (Join-Path $PSScriptRoot 'package-native.ps1') -CoreBundlePath (Join-Path $expanded 'apple-music-native-core') -ValidateOnly
if (-not $?) { throw 'Core validation failed.' }
Write-Output "Pinned core ready at $expanded. No proprietary runtime was installed and no account was accessed."
