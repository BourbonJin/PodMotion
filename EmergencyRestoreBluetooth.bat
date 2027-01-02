@echo off
setlocal
title PodMotion - Restore OEM Bluetooth
echo Restoring the OEM Bluetooth driver and disabling the PodMotion backend...
echo Approve the Windows administrator prompt to continue.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; function Test-TrustedScript([string]$Dir,[string]$File){ if(!(Test-Path -LiteralPath $Dir -PathType Container) -or !(Test-Path -LiteralPath $File -PathType Leaf)){ return $false }; foreach($p in $Dir,$File){ $it=Get-Item -LiteralPath $p -Force; if($it.Attributes -band [IO.FileAttributes]::ReparsePoint){ return $false }; $owner=(Get-Acl -LiteralPath $p).GetOwner([Security.Principal.SecurityIdentifier]).Value; if($owner -notin 'S-1-5-32-544','S-1-5-18'){ return $false } }; return $true }; try { $dir=Join-Path $env:ProgramFiles 'PodMotion Backend'; $script=Join-Path $dir 'Setup-PodMotionRadio.ps1'; if (!(Test-TrustedScript $dir $script)) { $dir=Join-Path $env:ProgramFiles 'AirPods DCS Backend'; $script=Join-Path $dir 'Setup-AirPodsDcsRadio.ps1' }; if (!(Test-TrustedScript $dir $script)) { throw 'No trusted installed recovery script found.' }; $quoted=[char]34+$script+[char]34; $p=Start-Process (Join-Path $PSHOME 'powershell.exe') -Verb RunAs -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-File',$quoted,'-Action','EmergencyRestore') -Wait -PassThru; exit $p.ExitCode } catch { Write-Host $_.Exception.Message; exit 1 }"
if "%ERRORLEVEL%"=="3010" (
    echo Restart Windows, then run recovery again to verify Bluetooth. Driver backups are retained.
) else if errorlevel 1 (
    echo Recovery did not complete. Run Setup-PodMotionRadio.ps1 -Action EmergencyRestore in administrator PowerShell to inspect the error.
) else (
    echo The previous Bluetooth driver is restored. Reconnect your Bluetooth devices when Windows finishes enumeration.
)
pause
