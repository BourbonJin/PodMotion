# Copyright (c) 2026 BourbonJin and PodMotion contributors.
# SPDX-License-Identifier: GPL-3.0-only

$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSEdition -eq 'Desktop') {
    Import-Module (Join-Path $PSHOME 'Modules\Microsoft.PowerShell.Utility\Microsoft.PowerShell.Utility.psd1')
}

# Load only the functions under test. Service, device and journal calls below are mocks.
$setup = Join-Path (Split-Path -Parent $PSScriptRoot) 'Setup-PodMotionRadio.ps1'
$parseErrors = $null
$syntax = [Management.Automation.Language.Parser]::ParseFile($setup, [ref]$null, [ref]$parseErrors)
if ($parseErrors) { throw ($parseErrors | Out-String) }
$fnNames = @(
    'Undo-FailedInstall','Restore-OemState','Complete-BackendRemoval','Start-Backend',
    'Read-RuntimeStatus','Wait-Online','Test-UsbipKernelReady','Confirm-UsbipDriver','Invoke-InstallUsbip',
    'Wait-OriginalAdapter','Get-UpgradeDisposition','Test-OriginalDriverSource',
    'Save-OriginalDriver','Restore-Adapter','Test-PhysicalAdapter','Remove-ObsoleteOemBackups',
    'Confirm-BootPolicy'
)
$astFunctions = @{}
foreach ($name in $fnNames) {
    $definition = $syntax.Find({
        param($node)
        $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq $name
    }, $false)
    if (!$definition) { throw "Could not find $name in the setup script." }
    $astFunctions[$name] = $definition.Extent.Text
    . ([scriptblock]::Create($definition.Extent.Text))
}

function Get-Stage { $script:servicePresent }
function Stop-Backend { $script:steps.Add('stop') }
function Restore-Adapter($State) {
    $script:steps.Add('oem')
    if ($script:failAt -eq 'oem') { throw 'OEM driver recovery failed' }
    return 'Ready'
}
function Remove-BackendService {
    if (!$script:servicePresent) { return }
    $script:steps.Add('delete')
    $script:servicePresent = $false
}
function Restore-WPods($State) {
    $script:steps.Add('wpods')
    if ($script:failAt -eq 'wpods') { throw 'WPods restart failed' }
}
function Write-Journal($State) {
    $script:steps.Add($State.Phase)
    $script:journalPhase = $State.Phase
}

function Assert-Result([bool]$Pass, [string]$Message) {
    if (!$Pass) { throw $Message }
}

function Start-Service([string]$Name) {
    Assert-Result ($Name -eq $serviceName) 'Setup tried to start an unexpected service.'
    $script:steps.Add('start')
}
function Wait-Online($State) {
    $script:steps.Add('wait')
    return $State.Readiness
}
function Assert-WPodsIsolated { $script:steps.Add('isolate') }
function Invoke-TestServiceConfig([string]$Command, [string]$Name, [string]$Option, [string]$Mode) {
    Assert-Result ($Name -eq $serviceName) 'Setup tried to configure an unexpected service.'
    if ($Command -eq 'start') {
        Assert-Result ($Option -eq 'activate-winusb-online' -and !$Mode) 'First setup must pass the one-time WinUSB activation argument.'
        $script:steps.Add('start-online')
    } else {
        Assert-Result ($Command -eq 'config' -and $Option -eq 'start=' -and $Mode -eq 'auto') 'The backend must use immediate automatic startup.'
        $script:steps.Add($Mode)
    }
    $script:LASTEXITCODE = $script:scExit
}

function Reset-Case([bool]$ServicePresent, [string]$FailAt = '') {
    $script:servicePresent = $ServicePresent
    $script:failAt = $FailAt
    $script:journalPhase = 'Installing'
    $script:steps.Clear()
    Set-Content -LiteralPath $rebootPending -Value 'Pending reboot' -Encoding ASCII
    return [PSCustomObject]@{ Phase = 'Installing' }
}

$script:steps = [Collections.Generic.List[string]]::new()
$tempRoot = Join-Path ([IO.Path]::GetTempPath()) ("PodMotion.SetupTest." + $PID)
New-Item -ItemType Directory -Path $tempRoot -Force | Out-Null
$rollback = Join-Path $tempRoot 'rollback.flag'
$rebootPending = Join-Path $tempRoot 'reboot-required.flag'
$oemRebootPending = Join-Path $tempRoot 'oem-reboot-required.flag'
$runtimeStatus = Join-Path $tempRoot 'runtime-status.ini'
$log = Join-Path $tempRoot 'radio-service.log'
$journal = Join-Path $tempRoot 'installation.json'
try {
    $state = Reset-Case $true
    Undo-FailedInstall $state $true
    Assert-Result (($steps -join ',') -eq 'stop,oem,Restored,delete,wpods,Removed') 'Expected OEM recovery before removing the service and restarting WPods.'
    Assert-Result ($journalPhase -eq 'Removed' -and !$servicePresent) 'Setup must be retryable after successful rollback.'
    Assert-Result (!(Test-Path -LiteralPath $rollback) -and !(Test-Path -LiteralPath $rebootPending)) 'Successful rollback left a recovery marker behind.'

    $state = Reset-Case $false
    Undo-FailedInstall $state $false
    Assert-Result (($steps -join ',') -eq 'oem,Restored,wpods,Removed') 'Failure before service registration must still restore WPods.'

    $state = Reset-Case $true 'oem'
    try { Undo-FailedInstall $state $true } catch {
        if ($_.Exception.Message -ne 'OEM driver recovery failed') { throw }
    }
    Assert-Result (($steps -join ',') -eq 'stop,oem' -and $journalPhase -eq 'Installing' -and $servicePresent) 'Incomplete driver recovery must retain the journal and leave WPods isolated.'
    Assert-Result (Test-Path -LiteralPath $rollback) 'Incomplete driver recovery lost its marker.'

    $state = Reset-Case $true 'wpods'
    try { Undo-FailedInstall $state $true } catch {
        if ($_.Exception.Message -ne 'WPods restart failed') { throw }
    }
    Assert-Result ($journalPhase -eq 'Restored' -and !$servicePresent) 'Incomplete WPods recovery must keep the OEM recovery checkpoint.'
    Assert-Result (Test-Path -LiteralPath $rollback) 'Incomplete WPods recovery lost its marker.'
    $script:failAt = ''
    $script:steps.Clear()
    Complete-BackendRemoval $state
    Assert-Result (($steps -join ',') -eq 'wpods,Removed') 'Retry should only finish coexistence cleanup.'
    Assert-Result (!(Test-Path -LiteralPath $rollback)) 'Successful retry left the rollback marker behind.'
    Write-Output 'First-install rollback and recovery retry checks passed.'

    $serviceName = 'PodMotionSetupFixture'
    $sc = "$env:SystemRoot\System32\sc.exe"
    Set-Alias -Name $sc -Value Invoke-TestServiceConfig -Scope Script
    $mock = Get-Command -Name $sc
    Assert-Result ($mock.CommandType -eq 'Alias' -and $mock.Definition -eq 'Invoke-TestServiceConfig') 'The service config command is not mocked.'
    $script:scExit = 0
    foreach ($readiness in 'Ready', 'PendingReboot') {
        $steps.Clear()
        $result = Start-Backend ([PSCustomObject]@{ Readiness = $readiness })
        Assert-Result ($result -eq $readiness) 'Setup must preserve the driver restart result.'
        Assert-Result (($steps -join ',') -eq 'start,wait,isolate,auto') 'Setup must configure automatic startup after checking readiness and WPods isolation.'

        $steps.Clear()
        $result = Start-Backend ([PSCustomObject]@{ Readiness = $readiness }) -ActivateWinUsbOnline
        Assert-Result ($result -eq $readiness) 'First setup must preserve the restart result after online activation.'
        Assert-Result (($steps -join ',') -eq 'start-online,wait,isolate,auto') 'First setup must try online activation before waiting for readiness.'
    }
    $script:scExit = 5
    $reported = $false
    try {
        Start-Backend ([PSCustomObject]@{ Readiness = 'Ready' }) | Out-Null
    } catch {
        if ($_.Exception.Message -ne 'Windows could not configure automatic PodMotion startup.') { throw }
        $reported = $true
    }
    Assert-Result $reported 'Setup silently ignored a service config failure.'
    Write-Output 'Online activation, automatic startup and driver restart checks passed.'

    # Restore real functions under test after Start-Backend mock checks
    foreach ($name in 'Read-RuntimeStatus','Wait-Online','Confirm-UsbipDriver','Invoke-InstallUsbip','Wait-OriginalAdapter','Get-UpgradeDisposition') {
        . ([scriptblock]::Create($astFunctions[$name]))
    }

    # --- PM-002: Real Wait-Online must ignore historical ready logs & stale PIDs ---
    Set-Content -LiteralPath $log -Value @('Bluetooth adapter is ready', 'Bluetooth relay disconnected.') -Encoding UTF8
    $script:waitTicks = 0
    function Get-Stage { [PSCustomObject]@{ Status = 'Running' } }
    function Get-ServiceProcessId { [uint32]4242 }
    function Get-DeviceProperty([string]$Instance, [string]$Key) { 'winusb.inf' }
    function Start-Sleep {
        param([int]$Milliseconds)
        ++$script:waitTicks
        if ($script:waitTicks -eq 1) {
            # Stale PID ready snapshot must still be ignored
            Set-Content -LiteralPath $runtimeStatus -Value "[runtime]`nversion=1`npid=1111`nphase=ready`nstage=bluetooth-ready" -Encoding UTF8
        } elseif ($script:waitTicks -eq 2) {
            # Matching PID but retrying after disconnect must still be ignored
            Set-Content -LiteralPath $runtimeStatus -Value "[runtime]`nversion=1`npid=4242`nphase=retrying`nstage=relay-disconnected" -Encoding UTF8
        } else {
            # Matching PID and live ready phase
            Set-Content -LiteralPath $runtimeStatus -Value "[runtime]`nversion=1`npid=4242`nphase=ready`nstage=bluetooth-ready" -Encoding UTF8
        }
    }
    Set-Content -LiteralPath $runtimeStatus -Value "[runtime]`nversion=1`npid=4242`nphase=enumerating`nstage=usbip-attached" -Encoding UTF8
    $onlineRes = Wait-Online ([PSCustomObject]@{ Instance = 'USB\VID_0489&PID_E111&MI_00\AABBCCDDEEFF' })
    Assert-Result ($onlineRes -eq 'Ready' -and $script:waitTicks -eq 3) 'Wait-Online accepted stale log or non-ready runtime snapshot prematurely.'
    Write-Output 'PM-002 live runtime-status readiness check passed.'

    # --- PM-003: Same-boot retry preserves usbip-win2 3010 reboot-pending state ---
    $script:volatileReboot = $false
    $script:usbipFilesOk = $false
    $script:usbipKernelOk = $false
    function Test-UsbipRebootPending { $script:volatileReboot }
    function Set-UsbipRebootPending { $script:volatileReboot = $true }
    function Confirm-UsbipFiles {
        if (!$script:usbipFilesOk) { throw 'USB/IP files not installed yet' }
        return @{ Version = '0.9.8.1'; DriverVersion = '0.9.8.1' }
    }
    function Test-UsbipKernelReady { $script:usbipKernelOk }
    function Confirm-BootPolicy {}
    function Confirm-PinnedFile([string]$Path, [string]$Hash) {}
    function Get-AuthenticodeSignature([string]$LiteralPath) { [PSCustomObject]@{ Status = 'Valid' } }
    function Import-PowerShellDataFile([string]$Path) { @{ Installer = 'dummy.exe'; InstallerSHA256 = '00' } }
    $scriptRoot = $tempRoot
    Set-Content -LiteralPath (Join-Path $tempRoot 'dummy.exe') -Value 'stub' -Encoding ASCII
    function Start-Process { [PSCustomObject]@{ ExitCode = 3010 } }

    # 1st attempt: sub-installer returns 3010 and lays down files on disk
    $code1 = Invoke-InstallUsbip
    $script:usbipFilesOk = $true
    Assert-Result ($code1 -eq 3010 -and $script:volatileReboot) 'First usbip-win2 install returning 3010 must latch reboot-pending.'
    # 2nd attempt in same boot: files now pass hash/sig checks, must STILL return 3010!
    $code2 = Invoke-InstallUsbip
    Assert-Result ($code2 -eq 3010) 'Same-boot retry lost the usbip-win2 3010 pending-reboot state.'
    $verifyBlocked = $false
    try { Confirm-UsbipDriver } catch { $verifyBlocked = $true }
    Assert-Result $verifyBlocked 'Confirm-UsbipDriver allowed physical driver takeover while USB/IP reboot was pending.'

    # Simulate reboot: volatile marker cleared, kernel stack running
    $script:volatileReboot = $false
    $script:usbipKernelOk = $true
    Assert-Result ((Invoke-InstallUsbip) -eq 0) 'Post-reboot ready USB/IP stack must return 0.'
    # Also verify real Test-UsbipKernelReady body uses valid Get-CimInstance parameters
    . ([scriptblock]::Create($astFunctions['Test-UsbipKernelReady']))
    function Get-Service([string]$Name, [string]$ErrorAction) { [PSCustomObject]@{ Status = 'Running' } }
    function Get-CimInstance([string]$ClassName, [string]$Filter, [string]$ErrorAction) {
        Assert-Result ($ClassName -eq 'Win32_PnPEntity' -and $Filter -eq "Service='usbip2_ude'") 'Test-UsbipKernelReady must query Win32_PnPEntity by Service.'
        [PSCustomObject]@{ Status = 'OK' }
    }
    Assert-Result (Test-UsbipKernelReady) 'Real Test-UsbipKernelReady failed when usbip2_ude service and PnP entity are OK.'

    Write-Output 'PM-003 USB/IP same-boot reboot persistence check passed.'

    # --- PM-005: OEM driver recovery distinguishes Ready vs PendingReboot ---
    function Test-DeviceNeedsRestart([string]$Instance) { $script:oemNeedsRestart }
    function Get-PnpDevice { [PSCustomObject]@{ Status = $script:oemPnpStatus } }
    $script:oemNeedsRestart = $true
    $script:oemPnpStatus = 'Error'
    $oemRes1 = Wait-OriginalAdapter 'USB\VID_0489&PID_E111&MI_00\AABBCCDDEEFF' $true
    Assert-Result ($oemRes1 -eq 'PendingReboot' -and (Test-Path -LiteralPath $oemRebootPending)) 'OEM pending reboot must record oem-reboot-required.flag.'

    $script:oemNeedsRestart = $false
    $script:oemPnpStatus = 'OK'
    $oemRes2 = Wait-OriginalAdapter 'USB\VID_0489&PID_E111&MI_00\AABBCCDDEEFF' $false
    Assert-Result ($oemRes2 -eq 'Ready' -and !(Test-Path -LiteralPath $oemRebootPending)) 'Started OEM device must clear oem-reboot-required.flag.'
    Write-Output 'PM-005 OEM recovery pending-reboot check passed.'

    # --- PM-007: CheckUpgrade distinguishes oem-reboot (17) and latched rollback recovery (16) ---
    $fakeInf = Join-Path $tempRoot 'mtkbtfilter.inf'
    Set-Content -LiteralPath $fakeInf -Value '[Version]' -Encoding ASCII
    $fakeHash = (Get-FileHash -LiteralPath $fakeInf -Algorithm SHA256).Hash
    function Get-WPodsState { [PSCustomObject]@{ AppRunning = $false; Present = $false } }
    function Get-LegacyBackendState { [PSCustomObject]@{ Active = $false } }
    function Get-Stage { [PSCustomObject]@{ Status = 'Stopped' } }
    @{
        Phase = 'Installed'
        Instance = 'USB\VID_0489&PID_E111&MI_00\AABBCCDDEEFF'
        Backup = $fakeInf
        InfSHA256 = $fakeHash
    } | ConvertTo-Json | Set-Content -LiteralPath $journal -Encoding UTF8
    Set-Content -LiteralPath $rollback -Value 'Repeated failures' -Encoding ASCII
    Assert-Result ((Get-UpgradeDisposition) -eq 16) 'Latched rollback with valid backup must return 16 for installer recovery.'
    Set-Content -LiteralPath $oemRebootPending -Value 'Reboot needed' -Encoding ASCII
    Assert-Result ((Get-UpgradeDisposition) -eq 17) 'Pending OEM reboot must return 17 so setup prompts for Windows restart.'
    Write-Output 'PM-007 CheckUpgrade recovery disposition checks passed.'

    . ([scriptblock]::Create($astFunctions['Restore-Adapter']))
    $installRoot = Join-Path $tempRoot 'backend'
    $fakeWindows = Join-Path $tempRoot 'WinFixture'
    $driverTool = Join-Path $installRoot 'PodMotionRadioSetup.exe'
    $fakeBth = Join-Path $fakeWindows 'INF\bth.inf'
    New-Item -ItemType Directory -Path $installRoot, (Split-Path -Parent $fakeBth) | Out-Null
    Set-Content -LiteralPath $fakeBth -Value '[Version]' -Encoding ASCII
    $fixtureBthHash = (Get-FileHash -LiteralPath $fakeBth).Hash
    $usbInstancePattern = '^USB\\VID_[0-9A-F]{4}&PID_[0-9A-F]{4}(&MI_[0-9A-F]{2})?\\[^\\]+$'
    $fixtureInstance = 'USB\VID_8087&PID_0026\AABBCCDDEEFF'
    $script:fixtureInf = 'bth.inf'
    $script:fixtureController = 'USB\ROOT_HUB30\FIXTURE'
    $script:fixtureService = 'USBHUB3'
    $script:fixtureBindCode = 0
    function Get-TargetDevices { [PSCustomObject]@{ Status = 'OK'; InstanceId = $fixtureInstance } }
    function Get-FileHash([string]$LiteralPath) {
        Assert-Result ($LiteralPath -eq $fakeBth) 'Inbox fixture must hash the staged Windows INF.'
        [PSCustomObject]@{ Hash = $fixtureBthHash }
    }
    function Get-DeviceProperty([string]$Instance, [string]$Key) {
        switch ($Key) {
            'DriverInfPath' { $script:fixtureInf }
            'DriverInfSection' { 'BthUsbGeneric' }
            'Parent' {
                if ($Instance -eq $fixtureInstance) { $script:fixtureController }
                else { 'PCI\FIXTURE' }
            }
            'Service' { if ($Instance -eq $script:fixtureController) { $script:fixtureService } }
        }
    }
    function Invoke-FixtureDriverTool([string]$Action, [string]$Instance, [string]$Inf, [string]$Section) {
        Assert-Result ($Instance -eq $fixtureInstance -and $Inf -eq $fakeBth -and $Section -eq 'BthUsbGeneric') 'Unexpected inbox INF, adapter, or section.'
        $script:steps.Add($Action)
        if ($Action -eq 'bind') { $script:fixtureInf = 'bth.inf' }
        $script:LASTEXITCODE = $script:fixtureBindCode
    }
    Set-Alias -Name $driverTool -Value Invoke-FixtureDriverTool
    Assert-Result (Test-PhysicalAdapter $fixtureInstance) 'Physical USB radio under PCI must be eligible.'
    $script:fixtureService = 'usbip2_ude'
    Assert-Result (!(Test-PhysicalAdapter $fixtureInstance)) 'A USB/IP child must be rejected by its parent service.'
    $script:fixtureService = 'USBHUB3'

    $previousSystemRoot = $env:SystemRoot
    try {
        $env:SystemRoot = $fakeWindows
        $state = [PSCustomObject]@{ Phase = 'Preparing'; Instance = ''; Original = ''; DriverSection = '';
            InfSHA256 = ''; Backup = ''; HardwareIds = @(); LocationPaths = @(); DriverVersion = ''; DriverProvider = '' }
        $steps.Clear()
        Save-OriginalDriver $state
        Assert-Result ($state.Phase -eq 'Prepared' -and $state.Original -eq 'bth.inf' -and
            !$state.Backup -and (Test-OriginalDriverSource $state)) 'Inbox driver must be prepared without an exported package.'
        Assert-Result (($steps -join ',') -eq 'Preparing,inspect,Prepared') 'Expected read-only inspection before marking the inbox driver prepared.'

        $steps.Clear()
        $script:fixtureInf = 'winusb.inf'
        $script:fixtureBindCode = 3010
        $script:oemNeedsRestart = $true
        $script:oemPnpStatus = 'Error'
        Assert-Result ((Restore-Adapter $state) -eq 'PendingReboot' -and ($steps -join ',') -eq 'bind' -and
            (Test-Path -LiteralPath $oemRebootPending)) 'Inbox recovery must bind the saved section and retain a pending reboot.'

        $keepBackup = Join-Path $installRoot 'oem-backup-01010101010101010101010101010101'
        $oldBackup = Join-Path $installRoot 'oem-backup-02020202020202020202020202020202'
        New-Item -ItemType Directory -Path $keepBackup, $oldBackup | Out-Null
        Remove-ObsoleteOemBackups
        Assert-Result (Test-Path -LiteralPath $oldBackup) 'Reboot-pending recovery must retain the backups.'

        $steps.Clear()
        $script:oemNeedsRestart = $false
        $script:oemPnpStatus = 'OK'
        Assert-Result ((Restore-Adapter $state) -eq 'Ready' -and $steps.Count -eq 0 -and
            !(Test-Path -LiteralPath $oemRebootPending)) 'Started inbox driver must be accepted without another bind.'
        Remove-ObsoleteOemBackups (Join-Path $keepBackup 'saved.inf')
        Assert-Result ((Test-Path -LiteralPath $keepBackup) -and
            !(Test-Path -LiteralPath $oldBackup)) 'Cleanup must keep the active OEM backup and remove obsolete backups.'

        Remove-Item -LiteralPath $rollback
        $state.Phase = 'Installed'
        $state | ConvertTo-Json | Set-Content -LiteralPath $journal -Encoding UTF8
        Assert-Result ((Get-UpgradeDisposition) -eq 10) 'An inbox-backed installation must support normal upgrades.'
        Set-Content -LiteralPath $rollback -Value 'Repeated failures' -Encoding ASCII
        Assert-Result ((Get-UpgradeDisposition) -eq 16) 'Inbox-backed latched recovery must be retryable.'
        Write-Output 'Inbox Bluetooth preparation, recovery, and upgrade checks passed.'
    } finally { $env:SystemRoot = $previousSystemRoot }

    # --- Legacy BIOS / Secure Boot off boot-policy compatibility check ---
    . ([scriptblock]::Create($astFunctions['Confirm-BootPolicy']))
    $fakeBcdPath = Join-Path $env:SystemRoot 'System32\bcdedit.exe'
    $script:fakeBcdLines = @('identifier              {current}', 'testsigning             No')
    $script:fakeCodeIntegrity = $true
    function Invoke-FakeBcdEdit { $script:LASTEXITCODE = 0; $script:fakeBcdLines }
    function Test-KernelCodeIntegrity { $script:fakeCodeIntegrity }
    Set-Alias -Name $fakeBcdPath -Value Invoke-FakeBcdEdit
    try {
        function Confirm-SecureBootUEFI { throw [System.PlatformNotSupportedException]::new('Cmdlet not supported on this platform: 0xC0000002') }
        Confirm-BootPolicy
        function Confirm-SecureBootUEFI { $false }
        Confirm-BootPolicy
        $script:fakeBcdLines = @('identifier              {current}', 'testsigning             Yes')
        $rejected = $false
        try { Confirm-BootPolicy } catch { $rejected = $true }
        Assert-Result $rejected 'Confirm-BootPolicy must still reject testsigning=Yes when Secure Boot is off.'
        $script:fakeBcdLines = @('identifier              {current}', 'testsigning             No')
        $script:fakeCodeIntegrity = $false
        $ciRejected = $false
        try { Confirm-BootPolicy } catch { $ciRejected = $true }
        Assert-Result $ciRejected 'Confirm-BootPolicy must still reject unenforced kernel code integrity.'
        Write-Output 'Legacy BIOS / Secure Boot off boot-policy checks passed.'
    } finally {
        Remove-Item "Alias:$fakeBcdPath" -ErrorAction SilentlyContinue
    }
} finally {
    if (Test-Path -LiteralPath $tempRoot) { Remove-Item -LiteralPath $tempRoot -Recurse -Force }
}
