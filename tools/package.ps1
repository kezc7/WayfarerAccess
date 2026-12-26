# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [string]$Version = '1.0.0',
    [string]$Config = 'Release'
)
$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$buildDir = Join-Path $repo "build\$Config"
$stageDir = Join-Path $repo "releases\_stage_WayfarerAccess-$Version"
$zipPath = Join-Path $repo "releases\WayfarerAccess-$Version.zip"

$dll = Join-Path $buildDir "WayfarerAccess.dll"
$pdb = Join-Path $buildDir "WayfarerAccess.pdb"
$cli = Join-Path $buildDir "WayfarerAccessTest.exe"
$ini = Join-Path $repo "config\WayfarerAccess.ini"
$readme = Join-Path $repo "README.md"
$license = Join-Path $repo "LICENSE"

foreach ($f in $dll, $cli, $ini, $readme, $license) {
    if (!(Test-Path -LiteralPath $f)) {
        throw "[WayfarerAccess] Missing artifact: $f"
    }
}

if (Test-Path -LiteralPath $stageDir) {
    Remove-Item -LiteralPath $stageDir -Recurse -Force
}
if (Test-Path -LiteralPath $zipPath) {
    Remove-Item -LiteralPath $zipPath -Force
}

$pluginDest = Join-Path $stageDir "SKSE\Plugins"
$toolsDest = Join-Path $stageDir "Tools"
New-Item -ItemType Directory -Force -Path $pluginDest, $toolsDest | Out-Null

Copy-Item -LiteralPath $dll -Destination $pluginDest -Force
if (Test-Path -LiteralPath $pdb) {
    Copy-Item -LiteralPath $pdb -Destination $pluginDest -Force
}
Copy-Item -LiteralPath $ini -Destination $pluginDest -Force
Copy-Item -LiteralPath $cli -Destination $toolsDest -Force
Copy-Item -LiteralPath $readme -Destination $stageDir -Force
Copy-Item -LiteralPath $license -Destination $stageDir -Force

Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory($stageDir, $zipPath, [System.IO.Compression.CompressionLevel]::Optimal, $false)
Remove-Item -LiteralPath $stageDir -Recurse -Force

Write-Host "[WayfarerAccess] Packaged: $zipPath"
