# Copyright (c) 2026 BourbonJin and PodMotion contributors.
# SPDX-License-Identifier: GPL-3.0-only

param(
    [string]$ToolchainDirectory = (Join-Path $PSScriptRoot 'build\driver-tools\llvm-mingw'),
    [string]$BinaryDirectory = (Join-Path $PSScriptRoot 'build\release-win64'),
    [string]$LicenseDirectory,
    [switch]$BuildInstaller
)

$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSEdition -eq 'Desktop') {
    foreach ($module in 'Microsoft.PowerShell.Utility','Microsoft.PowerShell.Security','Microsoft.PowerShell.Archive') {
        Import-Module (Join-Path $PSHOME "Modules\$module\$module.psd1")
    }
}

$build = Join-Path $PSScriptRoot 'build'
$stage = Join-Path $build ('package-' + [Guid]::NewGuid().ToString('N'))
$archive = Join-Path $build 'PodMotion-win64.zip'
$usbip = Import-PowerShellDataFile (Join-Path $PSScriptRoot 'UsbipWin2.psd1')
$cache = Join-Path $build 'usbip-win2'
$installer = Join-Path $cache $usbip.Installer
$binaries = @(
    'PodMotion.exe'
    'PodMotionProbe.exe'
    'PodMotionRadio.exe'
    'PodMotionRadioSetup.exe'
    'PodMotionRadioService.exe'
    'PodMotionRestore.exe'
)
$rootFiles = @(
    'Setup-PodMotionRadio.ps1'
    'EmergencyRestoreBluetooth.bat'
    'UsbipWin2.psd1'
    'Configure-OpenTrack.ps1'
    'LICENSE'
    'THIRD-PARTY-NOTICES.txt'
    'README.md'
    'CHANGELOG.md'
    'CONTRIBUTING.md'
    'SECURITY.md'
)
$nestedFiles = @(
    'config\sensor-axes.txt'
    'config\PodMotion Head Tracking.ini'
    'docs\HARDWARE-ACCEPTANCE.md'
    'docs\ADAPTERS.md'
    'docs\ARCHITECTURE.md'
    'docs\DEVELOPMENT.md'
    'docs\FAQ.md'
    'docs\zh-CN\README.md'
    'docs\zh-CN\FAQ.md'
    'docs\assets\logo.svg'
)

foreach ($exe in $binaries) {
    $path = Join-Path $BinaryDirectory $exe
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing binary $path" }
}
foreach ($file in ($rootFiles + $nestedFiles)) {
    if (!(Test-Path -LiteralPath (Join-Path $PSScriptRoot $file) -PathType Leaf)) { throw "Missing $file" }
}

if (!(Test-Path -LiteralPath $installer -PathType Leaf)) {
    New-Item -ItemType Directory -Path $cache -Force | Out-Null
    $download = Join-Path $cache ([Guid]::NewGuid().ToString('N') + '.download')
    try {
        Invoke-WebRequest -UseBasicParsing -Uri $usbip.Url -OutFile $download
        if ((Get-FileHash -LiteralPath $download).Hash -ne $usbip.InstallerSHA256) {
            throw 'The upstream usbip-win2 download does not match the pinned SHA-256.'
        }
        Move-Item -LiteralPath $download -Destination $installer -Force
    } finally {
        if (Test-Path -LiteralPath $download) { Remove-Item -LiteralPath $download }
    }
}
if ((Get-FileHash -LiteralPath $installer).Hash -ne $usbip.InstallerSHA256 -or
    (Get-AuthenticodeSignature -LiteralPath $installer).Status -ne 'Valid' -or
    (Get-Item -LiteralPath $installer).VersionInfo.FileVersion.Trim() -ne $usbip.Version) {
    throw 'The cached upstream x64 installer failed version, SHA-256 or Authenticode validation.'
}
Write-Output "usbip-win2 $($usbip.Version) installer signature Valid, SHA-256 $($usbip.InstallerSHA256)"

New-Item -ItemType Directory -Path $stage | Out-Null
try {
    foreach ($exe in $binaries) { Copy-Item -LiteralPath (Join-Path $BinaryDirectory $exe) -Destination $stage }
    & (Join-Path $PSScriptRoot 'tests/release_binaries_test.ps1') -BinaryDirectory $stage -RadioDirectory $stage
    foreach ($file in $rootFiles) { Copy-Item -LiteralPath (Join-Path $PSScriptRoot $file) -Destination $stage }
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'config\sensor-axes.txt') -Destination $stage
    foreach ($file in $nestedFiles) {
        $destination = Join-Path $stage $file
        New-Item -ItemType Directory -Path (Split-Path $destination -Parent) -Force | Out-Null
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot $file) -Destination $destination
    }
    $dependency = (New-Item -ItemType Directory -Path (Join-Path $stage 'usbip-win2')).FullName
    Copy-Item -LiteralPath $installer -Destination $dependency
    $licenses = (New-Item -ItemType Directory -Path (Join-Path $stage 'licenses')).FullName
    if ($LicenseDirectory) {
        foreach ($notice in 'LLVM-LICENSE.txt','COPYING.MinGW-w64-runtime.txt','COPYING.winpthreads.txt') {
            $sourceNotice = Join-Path $LicenseDirectory $notice
            if (!(Test-Path -LiteralPath $sourceNotice -PathType Leaf)) { throw "Missing license file $sourceNotice" }
            Copy-Item -LiteralPath $sourceNotice -Destination $licenses
        }
    } else {
        Copy-Item -LiteralPath (Join-Path $ToolchainDirectory 'LICENSE.TXT') -Destination (Join-Path $licenses 'LLVM-LICENSE.txt')
        $mingw = Join-Path $ToolchainDirectory 'x86_64-w64-mingw32\share\mingw32'
        foreach ($notice in 'COPYING.MinGW-w64-runtime.txt','COPYING.winpthreads.txt') {
            Copy-Item -LiteralPath (Join-Path $mingw $notice) -Destination $licenses
        }
    }
    Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $archive -Force
    Write-Output $archive
    if ($BuildInstaller) {
        $compiler = (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source
        if (!$compiler) {
            foreach ($root in @(${env:ProgramFiles(x86)}, $env:ProgramFiles, (Join-Path $env:LOCALAPPDATA 'Programs')) | Where-Object { $_ }) {
                foreach ($version in 6,7) {
                    $candidate = Join-Path $root "Inno Setup $version\ISCC.exe"
                    if (Test-Path -LiteralPath $candidate) { $compiler = $candidate; break }
                }
                if ($compiler) { break }
            }
        }
        if (!$compiler) { throw 'Inno Setup 6.5.2 or newer is required. Install it or put ISCC.exe on PATH.' }

        # Copy installer scripts with explicit UTF-8 BOM into temp folder so ISCC parses UTF-8 regardless of host locale.
        $issStage = Join-Path $build ('iss-' + [Guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Path $issStage | Out-Null
        try {
            $utf8Bom = [Text.UTF8Encoding]::new($true)
            foreach ($issFile in 'PodMotion.iss','ChineseSimplified.isl') {
                $rawText = [IO.File]::ReadAllText((Join-Path $PSScriptRoot "installer\$issFile"), [Text.Encoding]::UTF8)
                [IO.File]::WriteAllText((Join-Path $issStage $issFile), $rawText, $utf8Bom)
            }
            $repoRoot = (Resolve-Path -LiteralPath $PSScriptRoot).Path
            & $compiler "/DPayloadDir=$stage" "/DRepoRoot=$repoRoot" (Join-Path $issStage 'PodMotion.iss')
            if ($LASTEXITCODE -ne 0) { throw 'Inno Setup compilation failed.' }
        } finally {
            if (Test-Path -LiteralPath $issStage) { Remove-Item -LiteralPath $issStage -Recurse -Force }
        }
    }
} finally {
    $resolved = (Get-Item -LiteralPath $stage).FullName
    $parent = (Get-Item -LiteralPath $build).FullName
    if ((Split-Path $resolved -Parent) -eq $parent -and (Split-Path $resolved -Leaf) -match '^package-[0-9a-f]{32}$') {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}

$manifestCandidates = @()
if ($BuildInstaller) {
    if (!(Test-Path -LiteralPath (Join-Path $build 'PodMotion-Setup-x64.exe') -PathType Leaf)) {
        throw 'Inno Setup did not produce the requested installer.'
    }
    $manifestCandidates += 'PodMotion-Setup-x64.exe'
}
if (!(Test-Path -LiteralPath $archive -PathType Leaf)) { throw 'Missing release ZIP.' }
$manifestCandidates += 'PodMotion-win64.zip'
if ($manifestCandidates.Count -gt 0) {
    $manifestLines = foreach ($assetName in $manifestCandidates) {
        $assetPath = Join-Path $build $assetName
        $digest = (Get-FileHash -LiteralPath $assetPath -Algorithm SHA256).Hash.ToLowerInvariant()
        "$digest  $assetName"
    }
    $utf8NoBom = [System.Text.UTF8Encoding]::new($false)
    $sumsPath = Join-Path (Resolve-Path -LiteralPath $build).Path 'PodMotion-SHA256SUMS.txt'
    [System.IO.File]::WriteAllLines($sumsPath, $manifestLines, $utf8NoBom)
    Write-Output $sumsPath
}
