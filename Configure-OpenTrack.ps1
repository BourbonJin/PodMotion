# Copyright (c) 2026 BourbonJin and PodMotion contributors.
# SPDX-License-Identifier: GPL-3.0-only

param(
    [string]$OpenTrackExe,
    [string]$ClientDirectory,
    [ValidateRange(1024, 65535)] [int]$UdpPort
)

$ErrorActionPreference = 'Stop'
if ($OpenTrackExe) {
    $exe = Get-Item -LiteralPath $OpenTrackExe
    if ($exe.PSIsContainer -or $exe.Name -ne 'opentrack.exe') { throw 'Choose the installed opentrack.exe.' }
    if (Test-Path -LiteralPath (Join-Path $exe.DirectoryName 'portable.txt')) {
        throw 'This command writes the installed OpenTrack profile. For portable OpenTrack, copy the profile to its ini folder.'
    }
}

$client = if ($ClientDirectory) {
    Join-Path $ClientDirectory 'PodMotion.exe'
} elseif (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'PodMotion.exe')) {
    Join-Path $PSScriptRoot 'PodMotion.exe'
} else {
    Join-Path $PSScriptRoot 'dist\PodMotion.exe'
}
$client = (Resolve-Path -LiteralPath $client).Path
$arguments = @('--configure-opentrack')
if ($PSBoundParameters.ContainsKey('UdpPort')) { $arguments += [string]$UdpPort }
$result = Start-Process -FilePath $client -ArgumentList $arguments -WindowStyle Hidden -Wait -PassThru
if ($result.ExitCode -ne 0) { throw "Could not write the OpenTrack UDP profile (exit $($result.ExitCode))." }
Write-Output 'OpenTrack profile saved. Open OpenTrack and start tracking with PodMotion Head Tracking.'
