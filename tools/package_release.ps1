# Package the already tested binaries. Never collect settings, logs or game files.
param([Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$root = Split-Path $PSScriptRoot
$release = Join-Path $root 'out\release'
[void][IO.Directory]::CreateDirectory($release)
if (!(Select-String -SimpleMatch -Quiet -LiteralPath "$root\src\game\game_info.cpp" -Pattern ".modVersion = ""$Version""")) {
    throw 'Game descriptor version mismatch'
}
foreach ($document in 'release-readme.txt','server-readme.txt') {
    $header = Get-Content -LiteralPath (Join-Path $PSScriptRoot $document) -TotalCount 1
    if (!$header.Contains($Version)) { throw "Version mismatch in $document" }
}
$packages = [ordered]@{
    "MafiaCoop-$Version" = [ordered]@{
        'MafiaCoop.exe' = 'out\MafiaCoop.exe'
        'mafiacoop.dll' = 'out\mafiacoop.dll'
        'mafiacoop_proxy.dll' = 'out\mafiacoop_proxy.dll'
        'README.txt' = 'tools\release-readme.txt'
        'licenses/MinHook-LICENSE.txt' = 'external\core\third_party\minhook\LICENSE.txt'
    }
    "MafiaServer-$Version" = [ordered]@{
        'MafiaServer.exe' = 'out\MafiaServer.exe'
        'README.txt' = 'tools\server-readme.txt'
    }
    "MafiaCoop-$Version-symbols" = [ordered]@{
        'MafiaCoop-launcher.pdb' = 'out\MafiaCoop-launcher.pdb'
        'mafiacoop.pdb' = 'out\mafiacoop.pdb'
        'mafiacoop_proxy.pdb' = 'out\mafiacoop_proxy.pdb'
        'MafiaServer.pdb' = 'out\MafiaServer.pdb'
    }
}
$checksums = foreach ($name in $packages.Keys) {
    $path = Join-Path $release "$name.zip"
    $temp = "$path.$([guid]::NewGuid()).tmp"
    $zip = [IO.Compression.ZipFile]::Open($temp, 'Create')
    try {
        foreach ($entry in $packages[$name].GetEnumerator()) {
            $file = Join-Path $root $entry.Value
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $file, "$name/$($entry.Key)")
        }
    } finally { $zip.Dispose() }
    [IO.File]::Copy($temp, $path, $true)
    Remove-Item -LiteralPath $temp
    "$((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant())  $name.zip"
}
$checksums | Set-Content -LiteralPath "$release\SHA256SUMS-$Version.txt" -Encoding ASCII
$checksums
