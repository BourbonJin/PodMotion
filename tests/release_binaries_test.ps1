# Copyright (c) 2026 BourbonJin and PodMotion contributors.
# SPDX-License-Identifier: GPL-3.0-only

param(
    [string]$BinaryDirectory = 'dist',
    [string]$RadioDirectory = 'build',
    [string]$Fixture
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$meta = [IO.File]::ReadAllText((Join-Path $root 'src/app_metadata.hpp'))
if ($meta -notmatch 'version_string\[\] = L"(\d+\.\d+\.\d+)"') { throw 'Missing application version' }
$version = $Matches[1]
$iss = [IO.File]::ReadAllText((Join-Path $root 'installer/PodMotion.iss'))
foreach ($line in "AppVersion=$version","VersionInfoVersion=$version.0","VersionInfoProductVersion=$version.0") {
    if ($iss -notmatch "(?m)^$([regex]::Escape($line))\r?$") { throw "Expected installer setting $line" }
}
foreach ($manifest in 'app.manifest','restore.manifest') {
    $xml = [xml][IO.File]::ReadAllText((Join-Path $root "resources/$manifest"))
    if ($xml.assembly.assemblyIdentity.version -ne "$version.0") { throw "Version mismatch in $manifest" }
}

# A one-byte mapping preserves both byte alignments of UTF-16LE constants in stripped images.
$latin = [Text.Encoding]::GetEncoding(28591)
function Wide-Bytes([string]$Value) {
    return $latin.GetString([Text.Encoding]::Unicode.GetBytes($Value))
}
function Read-PeImage([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $Path).Path)
    $offset = [BitConverter]::ToUInt32($bytes, 60)
    if ([BitConverter]::ToUInt16($bytes, 0) -ne 0x5A4D -or $offset + 26 -gt $bytes.Length -or
        [BitConverter]::ToUInt32($bytes, $offset) -ne 0x4550 -or
        [BitConverter]::ToUInt16($bytes, $offset + 4) -ne 0x8664 -or
        [BitConverter]::ToUInt16($bytes, $offset + 24) -ne 0x20B) {
        throw "Expected an x64 PE32+ image at $Path"
    }
    return $latin.GetString($bytes)
}

$forbidden = 'PODMOTION_ALLOW_USER_RELAY','PODMOTION_PIPE_NAME','PODMOTION_BACKEND_DIR','PODMOTION_TEST_RELAY'
foreach ($exe in 'PodMotion.exe','PodMotionProbe.exe','PodMotionRestore.exe',
                 'PodMotionRadio.exe','PodMotionRadioSetup.exe','PodMotionRadioService.exe') {
    $dir = if ($exe -like 'PodMotionRadio*') { $RadioDirectory } else { $BinaryDirectory }
    $image = Read-PeImage (Join-Path $dir $exe)
    foreach ($key in $forbidden) {
        if ($image.Contains($key) -or $image.Contains((Wide-Bytes $key))) { throw "Test override $key found in $exe" }
    }
    if (!$image.Contains((Wide-Bytes "$version.0")) -or !$image.Contains((Wide-Bytes $exe))) {
        throw "Missing or inconsistent version resource in $exe"
    }
    Write-Output "$exe PE32+ x64 $version.0, no test overrides"
}

if ($Fixture) {
    $testImage = Read-PeImage $Fixture
    foreach ($key in 'PODMOTION_ALLOW_USER_RELAY','PODMOTION_PIPE_NAME') {
        if (!$testImage.Contains((Wide-Bytes $key))) { throw "Expected positive control $key in $Fixture" }
    }
    Write-Output 'Isolated relay fixture positive control passed.'
}
