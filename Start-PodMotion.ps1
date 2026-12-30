# Copyright (c) 2026 BourbonJin and PodMotion contributors.
# SPDX-License-Identifier: GPL-3.0-only

param(
    [string]$Address,
    [ValidateRange(1, 3600)] [int]$Seconds
)

$ErrorActionPreference = 'Stop'
$probe = if (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'PodMotionProbe.exe')) {
    Join-Path $PSScriptRoot 'PodMotionProbe.exe'
} elseif (Test-Path -LiteralPath (Join-Path $PSScriptRoot 'build\release-win64\PodMotionProbe.exe')) {
    Join-Path $PSScriptRoot 'build\release-win64\PodMotionProbe.exe'
} else {
    Join-Path $PSScriptRoot 'dist\PodMotionProbe.exe'
}
$candidates = @(
    Join-Path $env:LOCALAPPDATA 'PodMotion\Client\sensor-axes.txt'
    Join-Path $env:LOCALAPPDATA 'PodMotion\sensor-axes.txt'
    Join-Path $PSScriptRoot 'sensor-axes.txt'
    Join-Path $PSScriptRoot 'config\sensor-axes.txt'
)
$calibration = $candidates | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
if (!$calibration) {
    throw 'Missing calibration file. Run pitch calibration in PodMotion.exe or keep config\sensor-axes.txt.'
}

if (!$Address) {
    $allDevices = @(& $probe list)
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    $savedDevice = $null
    foreach ($ini in @(
        (Join-Path $env:LOCALAPPDATA 'PodMotion\Client\podmotion.ini'),
        (Join-Path $env:LOCALAPPDATA 'PodMotion\podmotion.ini')
    )) {
        if (Test-Path -LiteralPath $ini -PathType Leaf) {
            $match = Select-String -LiteralPath $ini -Pattern '^\s*device\s*=\s*([0-9A-Fa-f]{12})\s*$' | Select-Object -First 1
            if ($match) { $savedDevice = $match.Matches[0].Groups[1].Value.ToUpperInvariant(); break }
        }
    }
    if ($savedDevice) {
        $remembered = @($allDevices | Where-Object { $_ -match "^$savedDevice\s+connected\s+" })
        if ($remembered.Count -eq 1) { $Address = $savedDevice }
    }
    if (!$Address) {
        $devices = @($allDevices | Where-Object { $_ -match '^[0-9A-F]{12}\s+connected\s+.*AirPods' })
        if ($devices.Count -ne 1) {
            throw 'Expected one connected remembered headset or AirPods device. Run the probe with list and pass -Address explicitly.'
        }
        $Address = ($devices[0] -split '\s+', 2)[0]
    }
}

$bridgeArguments = @('bridge', $Address, $calibration)
if ($PSBoundParameters.ContainsKey('Seconds')) { $bridgeArguments += $Seconds }
& $probe @bridgeArguments
exit $LASTEXITCODE
