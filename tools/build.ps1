# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [ValidateSet('Release', 'Debug')][string]$Config = 'Release',
    [switch]$Clean
)
$ErrorActionPreference = 'Stop'

$repo = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$buildDir = Join-Path $repo "build\$Config"

$vs18Tools = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools"
$vs18 = "C:\Program Files\Microsoft Visual Studio\18\Community"
$cmake = "$vs18\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$ctest = "$vs18\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe"
$ninja = "$vs18\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
$vsDevCmd = "$vs18Tools\Common7\Tools\VsDevCmd.bat"
$prefixPath = "k:\Development\DovahPad\build\release\vcpkg_installed\x64-windows-static-md"

foreach ($tool in $cmake, $ctest, $ninja, $vsDevCmd, $prefixPath) {
    if (!(Test-Path -LiteralPath $tool)) {
        throw "[WayfarerAccess] Required path not found: $tool"
    }
}

if ($Clean -and (Test-Path -LiteralPath $buildDir)) {
    Write-Host "[WayfarerAccess] Cleaning $buildDir"
    Remove-Item -LiteralPath $buildDir -Recurse -Force
}

Write-Host "[WayfarerAccess] Loading VS 18 (MSVC 14.52) x64 developer environment"
$envLines = cmd /c "`"$vsDevCmd`" -arch=x64 -host_arch=x64 -no_logo 2>nul && set"
foreach ($line in $envLines) {
    if ($line -match '^([^=]+)=(.*)$') {
        [System.Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
    }
}
Write-Host "[WayfarerAccess] Compiler: MSVC $env:VCToolsVersion"

Write-Host "[WayfarerAccess] Configuring ($Config)"
& $cmake -S $repo -B $buildDir -G Ninja `
    "-DCMAKE_MAKE_PROGRAM=$ninja" `
    "-DCMAKE_PREFIX_PATH=$prefixPath" `
    "-DCMAKE_BUILD_TYPE=$Config" `
    "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded" `
    -DBUILD_TESTING=ON
if ($LASTEXITCODE -ne 0) {
    throw "[WayfarerAccess] Configure failed (exit $LASTEXITCODE)"
}

Write-Host "[WayfarerAccess] Building ($Config)"
& $cmake --build $buildDir --parallel
if ($LASTEXITCODE -ne 0) {
    throw "[WayfarerAccess] Build failed (exit $LASTEXITCODE)"
}

Write-Host "[WayfarerAccess] Running tests"
& $ctest --test-dir $buildDir --output-on-failure
if ($LASTEXITCODE -ne 0) {
    throw "[WayfarerAccess] Tests failed (exit $LASTEXITCODE)"
}

Write-Host "[WayfarerAccess] Done: $buildDir\WayfarerAccess.dll"
