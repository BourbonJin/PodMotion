# Copyright (c) 2026 BourbonJin and PodMotion contributors.
# SPDX-License-Identifier: GPL-3.0-only

param(
    [ValidateSet('Status', 'CheckUpgrade', 'VerifyUsbip', 'InstallUsbip', 'DisableWPods', 'Install', 'Update', 'EmergencyRestore', 'Uninstall')]
    [string]$Action = 'Status',
    [switch]$ReplaceWPods,
    [switch]$ReplaceLegacy,
    [switch]$RecoverLatched,
    [string]$AdapterInstance,
    [string]$BackendSource
)

$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSEdition -eq 'Desktop') {
    foreach ($module in 'Microsoft.PowerShell.Utility','Microsoft.PowerShell.Security') {
        Import-Module (Join-Path $PSHOME "Modules\$module\$module.psd1") -ErrorAction SilentlyContinue
    }
}
$scriptRoot = $PSScriptRoot
$serviceName = 'PodMotionRadio'
$legacyServiceName = 'AirPodsDcsRadio'
$installRoot = Join-Path $env:ProgramFiles 'PodMotion Backend'
$legacyInstallRoot = Join-Path $env:ProgramFiles 'AirPods DCS Backend'
$journal = Join-Path $installRoot 'installation.json'
$log = Join-Path $installRoot 'radio-service.log'
$runtimeStatus = Join-Path $installRoot 'runtime-status.ini'
$rollback = Join-Path $installRoot 'rollback.flag'
$installing = Join-Path $installRoot 'installing.flag'
$rebootPending = Join-Path $installRoot 'reboot-required.flag'
$oemRebootPending = Join-Path $installRoot 'oem-reboot-required.flag'
$usbipRoot = Join-Path $env:ProgramFiles 'USBip'
$usbip = Join-Path $usbipRoot 'usbip.exe'
$usbInstancePattern = '^USB\\VID_[0-9A-F]{4}&PID_[0-9A-F]{4}(&MI_[0-9A-F]{2})?\\[^\\]+$'
$backendFiles = @('PodMotionRadioService.exe', 'PodMotionRadio.exe', 'PodMotionRadioSetup.exe', 'Setup-PodMotionRadio.ps1')
$runPath = 'Software\Microsoft\Windows\CurrentVersion\Run'
if (!$BackendSource) {
    if (Test-Path -LiteralPath (Join-Path $PSScriptRoot $backendFiles[0])) { $BackendSource = $PSScriptRoot }
    else { $BackendSource = Join-Path $PSScriptRoot 'build' }
}

function Get-Stage { Get-Service $serviceName -ErrorAction SilentlyContinue }

function Get-DeviceProperty([string]$Instance, [string]$Key) {
    (Get-PnpDeviceProperty -InstanceId $Instance -KeyName "DEVPKEY_Device_$Key").Data
}

function Test-PhysicalAdapter([string]$Instance) {
    $node = $Instance
    while ($node) {
        try {
            if ((Get-DeviceProperty $node 'Service') -eq 'usbip2_ude') { return $false }
        } catch {
            # A hardware node without a function service can still have a physical parent.
        }
        if ($node -like 'PCI\*' -or $node -like 'ACPI\*') { return $true }
        try { $parent = Get-DeviceProperty $node 'Parent' }
        catch { return $false }
        if ($node -eq $parent) { break }
        $node = $parent
    }
    return $false
}

function Get-TargetDevices {
    $driverTool = Join-Path $installRoot 'PodMotionRadioSetup.exe'
    if ($AdapterInstance) {
        if ($AdapterInstance -notmatch $usbInstancePattern) { throw 'Expected a USB Bluetooth device instance ID.' }
        $candidates = @(Get-PnpDevice -PresentOnly -InstanceId $AdapterInstance -ErrorAction SilentlyContinue)
    } else {
        $candidates = @(Get-PnpDevice -PresentOnly -Class Bluetooth -ErrorAction SilentlyContinue)
    }

    $mtk = @()
    $standard = @()
    foreach ($device in $candidates) {
        if ($device.InstanceId -notmatch $usbInstancePattern -or $device.Class -ne 'Bluetooth') { continue }
        if (!(Test-PhysicalAdapter $device.InstanceId)) { continue }
        $policy = & $driverTool adapter-policy $device.InstanceId.ToUpperInvariant()
        if ($LASTEXITCODE -ne 0) { continue }
        if ($policy -eq 'mediatek') {
            $mtk += $device
        } elseif ($policy -eq 'mediatek-experimental' -or
                  'USB\Class_E0&SubClass_01&Prot_01' -in @(Get-DeviceProperty $device.InstanceId 'CompatibleIds')) {
            $standard += $device
        }
    }

    if ($AdapterInstance) {
        return @($mtk + $standard)
    }
    if ($mtk.Count -ge 1) { return $mtk }
    if ($standard.Count -eq 1) { return $standard }
    return @()
}

function Get-LegacyBackendState {
    $legacySvc = Get-Service $legacyServiceName -ErrorAction SilentlyContinue
    $legacyJournalPath = Join-Path $legacyInstallRoot 'installation.json'
    $legacyScriptPath = Join-Path $legacyInstallRoot 'Setup-AirPodsDcsRadio.ps1'
    $legacyPhase = ''
    if (Test-Path -LiteralPath $legacyJournalPath -PathType Leaf) {
        try {
            $legacyPhase = [string]((Get-Content -LiteralPath $legacyJournalPath -Raw | ConvertFrom-Json).Phase)
        } catch {}
    }
    $active = [bool]($legacySvc -or ($legacyPhase -and $legacyPhase -ne 'Removed'))
    [PSCustomObject]@{
        Active = $active
        Service = [bool]$legacySvc
        Phase = $legacyPhase
        Script = $legacyScriptPath
    }
}

function Uninstall-LegacyBackend {
    $legacy = Get-LegacyBackendState
    if (!$legacy.Active) { return }
    foreach ($oldApp in @(
        (Join-Path $env:ProgramFiles 'AirPods DCS\AirPodsDcs.exe'),
        (Join-Path $PSScriptRoot 'dist\AirPodsDcs.exe')
    )) {
        if (Test-Path -LiteralPath $oldApp -PathType Leaf) {
            Start-Process -FilePath $oldApp -ArgumentList '--quit' -WindowStyle Hidden -Wait -ErrorAction SilentlyContinue
        }
    }
    if (!(Test-Path -LiteralPath $legacy.Script -PathType Leaf)) {
        throw "Legacy AirPodsDcsRadio installation detected without its uninstall script at $($legacy.Script)."
    }
    Write-Host 'Migrating from legacy AirPodsDcsRadio backend (restoring OEM driver before PodMotion setup)...'
    & "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $legacy.Script -Action Uninstall | Out-Host
    if ($LASTEXITCODE -ne 0) {
        throw "Legacy AirPodsDcsRadio uninstall failed with exit code $LASTEXITCODE."
    }
    Remove-ItemProperty -Path "HKCU:\$runPath" -Name 'AirPodsDCS' -ErrorAction SilentlyContinue
}

function Require-Administrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    if ($env:PROCESSOR_ARCHITECTURE -ne 'AMD64' -or $env:PROCESSOR_ARCHITEW6432 -or
        !$principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Open native Windows PowerShell on x64 Windows as administrator.'
    }
}

function Protect-BackendPath([string]$Path) {
    $item = Get-Item -LiteralPath $Path
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'A backend installation path is a reparse point.'
    }
    if ($item.PSIsContainer) {
        $acl = [Security.AccessControl.DirectorySecurity]::new()
        $inheritance = 'ContainerInherit, ObjectInherit'
    } else {
        $acl = [Security.AccessControl.FileSecurity]::new()
        $inheritance = 'None'
    }
    $acl.SetAccessRuleProtection($true, $false)
    $admins = [Security.Principal.SecurityIdentifier]::new('S-1-5-32-544')
    $system = [Security.Principal.SecurityIdentifier]::new('S-1-5-18')
    $users = [Security.Principal.SecurityIdentifier]::new('S-1-5-32-545')
    $acl.SetOwner($admins)
    foreach ($identity in @($admins, $system)) {
        $acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new(
            $identity, 'FullControl', $inheritance, 'None', 'Allow'))
    }
    $acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new(
        $users, 'ReadAndExecute', $inheritance, 'None', 'Allow'))
    Set-Acl -LiteralPath $Path -AclObject $acl
}

function Confirm-BackendSources {
    foreach ($file in $backendFiles) {
        $source = if ($file -like '*.ps1') { $PSCommandPath } else { Join-Path $BackendSource $file }
        if (!(Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing backend file: $source" }
        $item = Get-Item -LiteralPath $source
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Refusing reparse-point backend source: $source"
        }
    }
}

function Copy-BackendFiles {
    if (!(Test-Path -LiteralPath $installRoot)) { New-Item -ItemType Directory -Path $installRoot | Out-Null }
    Protect-BackendPath $installRoot
    foreach ($file in $backendFiles) {
        $source = if ($file -like '*.ps1') { $PSCommandPath } else { Join-Path $BackendSource $file }
        $destination = Join-Path $installRoot $file
        if (Test-Path -LiteralPath $destination) { Protect-BackendPath $destination }
        if ((Resolve-Path -LiteralPath $source).Path -ne $destination) {
            Copy-Item -LiteralPath $source -Destination $destination -Force
        }
        Unblock-File -LiteralPath $destination
        Protect-BackendPath $destination
    }
}

function Test-KernelCodeIntegrity {
    if (!('PodMotionCodeIntegrity' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class PodMotionCodeIntegrity {
    [StructLayout(LayoutKind.Sequential)]
    private struct Info { public uint Length, Options; }
    [DllImport("ntdll.dll")]
    private static extern int NtQuerySystemInformation(int kind, ref Info info, int size, IntPtr length);
    public static bool Enforced() {
        var info = new Info { Length = 8 };
        return NtQuerySystemInformation(103, ref info, 8, IntPtr.Zero) == 0 && (info.Options & 3) == 1;
    }
}
'@
    }
    return [PodMotionCodeIntegrity]::Enforced()
}

function Confirm-BootPolicy {
    try {
        if (!(Confirm-SecureBootUEFI)) {
            Write-Host 'Note: UEFI Secure Boot is off; continuing because kernel code integrity is enforced.'
        }
    } catch {
        Write-Host "Note: UEFI Secure Boot check is unavailable on this firmware ($($_.Exception.Message)); continuing with kernel code integrity check."
    }
    $bcd = & "$env:SystemRoot\System32\bcdedit.exe" /enum '{current}'
    if ($LASTEXITCODE -ne 0) { throw 'Could not read the active Windows boot entry.' }
    $disabled = @('No', [string][char]0x5426)
    foreach ($entry in $bcd | Where-Object { $_ -match '^\s*(testsigning|nointegritychecks)\s+' }) {
        if (($entry.Trim() -split '\s+', 2)[1] -notin $disabled) { throw "Boot option must be off: $entry" }
    }
    if (!(Test-KernelCodeIntegrity)) {
        throw 'The running Windows kernel does not report production code integrity. Restart and check the boot policy.'
    }
}

function Confirm-PinnedFile([string]$Path, [string]$Hash) {
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Required file is missing: $Path"
    }
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Hash) {
        throw "SHA-256 mismatch: $Path"
    }
}

function Test-OriginalDriverSource($State) {
    if ($State.Original -eq 'bth.inf') {
        return [bool]$State.DriverSection -and
               (Test-Path -LiteralPath "$env:SystemRoot\INF\bth.inf" -PathType Leaf)
    }
    return $State.Backup -and $State.InfSHA256 -and
           (Test-Path -LiteralPath $State.Backup -PathType Leaf) -and
           ((Get-FileHash -LiteralPath $State.Backup -Algorithm SHA256).Hash -eq $State.InfSHA256)
}

function Remove-ObsoleteOemBackups([string]$KeepInf = '') {
    if (!$installRoot -or ($oemRebootPending -and (Test-Path -LiteralPath $oemRebootPending)) -or
        ($rebootPending -and (Test-Path -LiteralPath $rebootPending))) { return }
    $root = Get-Item -LiteralPath $installRoot -Force -ErrorAction SilentlyContinue
    if (!$root -or !$root.PSIsContainer -or ($root.Attributes -band [IO.FileAttributes]::ReparsePoint)) { return }
    $separator = [IO.Path]::DirectorySeparatorChar
    $rootPrefix = $root.FullName.TrimEnd($separator) + $separator
    $keepPath = if ($KeepInf) { [IO.Path]::GetFullPath($KeepInf) } else { '' }
    foreach ($backup in (Get-ChildItem -LiteralPath $root.FullName -Directory -Filter 'oem-backup-*' -Force)) {
        if ($backup.Name -notmatch '^oem-backup-[a-f0-9]{32}$' -or
            !$backup.FullName.StartsWith($rootPrefix, [StringComparison]::OrdinalIgnoreCase) -or
            $keepPath.StartsWith(($backup.FullName + $separator), [StringComparison]::OrdinalIgnoreCase)) { continue }
        try {
            # Walk one level at a time so reparse points are rejected before descent.
            $pending = [Collections.Generic.Stack[IO.DirectoryInfo]]::new()
            $pending.Push($backup)
            while ($pending.Count) {
                $dir = $pending.Pop()
                if ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Reparse-point backup directory.' }
                foreach ($entry in (Get-ChildItem -LiteralPath $dir.FullName -Force)) {
                    if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Reparse-point backup entry.' }
                    if ($entry.PSIsContainer) { $pending.Push($entry) }
                }
            }
            Remove-Item -LiteralPath $backup.FullName -Recurse -Force
        } catch { Write-Warning 'Could not remove an obsolete OEM driver backup.' }
    }
}

function Ensure-VolatileKeyType {
    if (!('PodMotionVolatileKey' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class PodMotionVolatileKey {
    private static readonly UIntPtr HKEY_LOCAL_MACHINE = new UIntPtr(0x80000002u);
    private const uint KEY_READ = 0x20019u;
    private const uint KEY_WRITE = 0x20006u;
    private const uint REG_OPTION_VOLATILE = 0x00000001u;
    private const uint REG_DWORD = 4u;
    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
    private static extern int RegCreateKeyExW(UIntPtr hKey, string lpSubKey, uint Reserved, string lpClass,
        uint dwOptions, uint samDesired, IntPtr lpSecurityAttributes, out IntPtr phkResult, out uint lpdwDisposition);
    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
    private static extern int RegOpenKeyExW(UIntPtr hKey, string lpSubKey, uint ulOptions, uint samDesired, out IntPtr phkResult);
    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
    private static extern int RegSetValueExW(IntPtr hKey, string lpValueName, uint Reserved, uint dwType, ref uint lpData, uint cbData);
    [DllImport("advapi32.dll", CharSet = CharSet.Unicode)]
    private static extern int RegQueryValueExW(IntPtr hKey, string lpValueName, IntPtr lpReserved, out uint lpType, out uint lpData, ref uint lpcbData);
    [DllImport("advapi32.dll")]
    private static extern int RegCloseKey(IntPtr hKey);
    public static void SetUsbipRebootPending() {
        IntPtr key; uint disp;
        if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, @"SYSTEM\CurrentControlSet\Control\PodMotion.Volatile",
            0, null, REG_OPTION_VOLATILE, KEY_WRITE, IntPtr.Zero, out key, out disp) == 0) {
            try { uint val = 1; RegSetValueExW(key, "UsbipRebootPending", 0, REG_DWORD, ref val, 4); }
            finally { RegCloseKey(key); }
        }
    }
    public static bool IsUsbipRebootPending() {
        IntPtr key;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, @"SYSTEM\CurrentControlSet\Control\PodMotion.Volatile", 0, KEY_READ, out key) != 0)
            return false;
        try {
            uint type = 0, data = 0, size = 4;
            return RegQueryValueExW(key, "UsbipRebootPending", IntPtr.Zero, out type, out data, ref size) == 0 &&
                   type == REG_DWORD && data != 0;
        } finally { RegCloseKey(key); }
    }
}
'@
    }
}

function Test-UsbipRebootPending {
    Ensure-VolatileKeyType
    return [PodMotionVolatileKey]::IsUsbipRebootPending()
}

function Set-UsbipRebootPending {
    Ensure-VolatileKeyType
    [PodMotionVolatileKey]::SetUsbipRebootPending()
}

function Test-UsbipKernelReady {
    $ude = Get-Service 'usbip2_ude' -ErrorAction SilentlyContinue
    if (!$ude -or $ude.Status -ne 'Running') { return $false }
    $nodes = @(Get-CimInstance -ClassName Win32_PnPEntity -Filter "Service='usbip2_ude'" -ErrorAction SilentlyContinue)
    if ($nodes.Count -lt 1) { return $false }
    foreach ($n in $nodes) {
        if ($n.Status -ne 'OK') { return $false }
    }
    return $true
}

function Confirm-UsbipFiles {
    $pin = Import-PowerShellDataFile (Join-Path $scriptRoot 'UsbipWin2.psd1')
    try {
        foreach ($name in 'usbip.exe','libusbip.dll','resources.dll') {
            Confirm-PinnedFile (Join-Path $usbipRoot $name) $pin.PayloadSHA256[$name]
        }
        foreach ($name in 'usbip2_ude','usbip2_filter') {
            $image = Get-ItemPropertyValue "HKLM:\SYSTEM\CurrentControlSet\Services\$name" ImagePath
            $driver = [Environment]::ExpandEnvironmentVariables($image).Trim('"')
            $driver = $driver -replace '^\\\?\?\\', ''
            if ($driver -match '^\\SystemRoot\\(.+)$') { $driver = Join-Path $env:SystemRoot $Matches[1] }
            elseif ($driver -match '^System32\\') { $driver = Join-Path $env:SystemRoot $driver }
            foreach ($ext in 'sys','inf','cat') {
                $path = if ($ext -eq 'sys') { $driver } else { Join-Path (Split-Path $driver) "$name.$ext" }
                Confirm-PinnedFile $path $pin.PayloadSHA256["$name.$ext"]
                if ($ext -ne 'inf') {
                    $signature = Get-AuthenticodeSignature -LiteralPath $path
                    if ($signature.Status -ne 'Valid' -or
                        $signature.SignerCertificate.Subject -notmatch '^CN=Microsoft Windows Hardware Compatibility Publisher,') {
                        throw "Invalid Microsoft hardware signature: $path"
                    }
                }
            }
        }
    } catch {
        throw "The installed USB/IP dependency is not the pinned x64 $($pin.Version) release. Run usbip-win2\$($pin.Installer), then restart Windows if required. $($_.Exception.Message)"
    }
    return $pin
}

function Confirm-UsbipDriver {
    if (Test-UsbipRebootPending) {
        throw 'Restart Windows to finish activating the signed USB/IP driver before continuing.'
    }
    $pin = Confirm-UsbipFiles
    if (!(Test-UsbipKernelReady)) {
        throw 'The signed USB/IP driver is installed on disk, but the virtual USB controller is not running yet. Restart Windows and retry.'
    }
    Write-Host "Verified installed usbip-win2 $($pin.Version), driver $($pin.DriverVersion)."
}

function Invoke-InstallUsbip {
    if (Test-UsbipRebootPending) { return 3010 }
    $filesValid = $false
    try {
        $null = Confirm-UsbipFiles
        $filesValid = $true
    } catch {
        Write-Host $_.Exception.Message
    }
    if ($filesValid) {
        if (Test-UsbipKernelReady) {
            Confirm-UsbipDriver
            return 0
        }
        Set-UsbipRebootPending
        return 3010
    }
    Confirm-BootPolicy
    $pinned = Import-PowerShellDataFile (Join-Path $scriptRoot 'UsbipWin2.psd1')
    $installer = Join-Path $scriptRoot $pinned.Installer
    if (!(Test-Path -LiteralPath $installer -PathType Leaf)) {
        $installer = Join-Path (Join-Path $scriptRoot 'usbip-win2') $pinned.Installer
    }
    Confirm-PinnedFile $installer $pinned.InstallerSHA256
    if ((Get-AuthenticodeSignature -LiteralPath $installer).Status -ne 'Valid') {
        throw 'The bundled usbip-win2 installer signature is invalid.'
    }
    # The upstream compact type includes the required Main Files and Client components.
    $installArgs = @('/SP-', '/VERYSILENT', '/SUPPRESSMSGBOXES', '/TYPE=compact',
        '/MERGETASKS=!desktopicon', '/NORESTART', '/RESTARTEXITCODE=3010')
    $result = Start-Process -FilePath $installer -ArgumentList $installArgs -WindowStyle Hidden -Wait -PassThru
    if ($result.ExitCode -eq 3010) {
        Set-UsbipRebootPending
        return 3010
    }
    if ($result.ExitCode -ne 0) { throw "usbip-win2 installer returned $($result.ExitCode)." }
    $null = Confirm-UsbipFiles
    if (!(Test-UsbipKernelReady)) {
        Set-UsbipRebootPending
        return 3010
    }
    Confirm-UsbipDriver
    return 0
}

function Write-Journal($State) {
    $next = "$journal.new"
    $State | ConvertTo-Json -Depth 7 | Set-Content -LiteralPath $next -Encoding UTF8
    Protect-BackendPath $next
    if (Test-Path -LiteralPath $journal) {
        $previous = "$journal.previous"
        if (Test-Path -LiteralPath $previous) { Protect-BackendPath $previous }
        [IO.File]::Replace($next, $journal, $previous)
    } else {
        [IO.File]::Move($next, $journal)
    }
}

function Get-WPodsRunEntries {
    $roots = @('Registry::HKEY_LOCAL_MACHINE')
    $userHives = @(Get-ChildItem Registry::HKEY_USERS -ErrorAction SilentlyContinue | Where-Object PSChildName -match '^S-1-5-21-(\d+-){3}\d+$' |
        ForEach-Object { "Registry::HKEY_USERS\$($_.PSChildName)" })
    if ($userHives.Count) { $roots += $userHives }
    elseif (Test-Path -LiteralPath 'Registry::HKEY_CURRENT_USER' -ErrorAction SilentlyContinue) { $roots += 'Registry::HKEY_CURRENT_USER' }
    foreach ($root in $roots) {
        foreach ($key in @("$root\$runPath", "$root\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Run")) {
            if (!(Test-Path -LiteralPath $key -ErrorAction SilentlyContinue)) { continue }
            $item = Get-Item -LiteralPath $key -ErrorAction SilentlyContinue
            if (!$item) { continue }
            foreach ($name in $item.GetValueNames()) {
                $value = $item.GetValue($name, $null, [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
                if ($name -eq 'WPods' -or $value -match '(?i)[\\/]WPods(?:\.Service)?\.exe(?:"|\s|$)') {
                    [PSCustomObject]@{ Key = $key; Name = $name; Value = $value; Kind = [string]$item.GetValueKind($name) }
                }
            }
        }
    }
}

function Get-WPodsState {
    $service = Get-Service WPodsService -ErrorAction SilentlyContinue
    $registered = @(Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*',
        'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*' -ErrorAction SilentlyContinue |
        Where-Object DisplayName -Match '^WPods(\s|$)')
    $app = @(Get-Process WPods -ErrorAction SilentlyContinue)
    $startup = @(Get-WPodsRunEntries)
    $registry = if ($service) { Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Services\WPodsService' }
    [PSCustomObject]@{
        Present = [bool]($service -or $app.Count -or $startup.Count)
        Service = [bool]$service
        Start = $registry.Start
        Delayed = [bool]$registry.DelayedAutoStart
        Running = [bool]($service -and $service.Status -eq 'Running')
        Status = if ($service) { [string]$service.Status } else { 'Not installed' }
        AppRunning = [bool]$app.Count
        Startup = $startup
    }
}

function Suspend-WPods($State) {
    if ($State.WPods.Service) {
        Set-Service WPodsService -StartupType Disabled
        if ((Get-Service WPodsService).Status -ne 'Stopped') {
            Stop-Service WPodsService -NoWait
            (Get-Service WPodsService).WaitForStatus('Stopped', [TimeSpan]::FromMinutes(4))
        }
    }
    foreach ($entry in $State.WPods.Startup) {
        $key = Get-Item -LiteralPath $entry.Key
        if ($key.GetValueNames() -contains $entry.Name) { Remove-ItemProperty -LiteralPath $entry.Key -Name $entry.Name }
    }
    Assert-WPodsIsolated
}

function Assert-WPodsIsolated {
    $actual = Get-WPodsState
    if ($actual.AppRunning -or $actual.Startup.Count -or
        ($actual.Service -and ($actual.Start -ne 4 -or $actual.Status -ne 'Stopped'))) {
        throw 'WPods was detected active; both services cannot share the Bluetooth adapter. Exit WPods from the tray and keep WPodsService disabled and stopped.'
    }
}

function Set-WPodsStartup([string]$Mode) {
    & "$env:SystemRoot\System32\sc.exe" config WPodsService 'start=' $Mode | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'Windows could not restore the previous WPods startup mode.' }
}

function Start-SavedWPodsService {
    $status = (Get-Service WPodsService).Status
    if ($status -eq 'Running') { return }
    if ($status -eq 'StopPending') { throw 'WPods is still stopping. Its startup mode is restored; restart Windows to resume it.' }
    Start-Service WPodsService
}

function Restore-WPods($State) {
    if (!$State.WPods) { return }
    foreach ($entry in $State.WPods.Startup) {
        if (!(Test-Path -LiteralPath $entry.Key)) { throw "Sign in to the original WPods user and retry. Missing registry key $($entry.Key)." }
        $key = Get-Item -LiteralPath $entry.Key
        if ($key.GetValueNames() -notcontains $entry.Name) {
            $key.SetValue($entry.Name, $entry.Value, [Microsoft.Win32.RegistryValueKind]$entry.Kind)
        }
    }
    if (!$State.WPods.Service -and $State.Schema -eq 2) { return }
    $startup = switch ([int]$State.WPods.Start) {
        2 { if ($State.WPods.Delayed) { 'delayed-auto' } else { 'auto' } }
        3 { 'demand' }
        4 { 'disabled' }
        default { throw 'The previous WPods startup mode could not be restored.' }
    }
    if ($State.WPods.Running -and $startup -eq 'disabled') {
        Set-WPodsStartup 'demand'
        try { Start-SavedWPodsService }
        finally { Set-WPodsStartup 'disabled' }
    } else {
        Set-WPodsStartup $startup
        if ($State.WPods.Running) { Start-SavedWPodsService }
    }
}

function Save-OriginalDriver($State) {
    $deadline = (Get-Date).AddSeconds(35)
    do {
        $devices = @(Get-TargetDevices)
        if ($devices.Count -eq 1 -and $devices[0].Status -eq 'OK') {
            $instance = $devices[0].InstanceId.ToUpperInvariant()
            $original = Get-DeviceProperty $instance 'DriverInfPath'
            if ($original -match '^(oem\d+|bth)\.inf$') { break }
        }
        Start-Sleep -Milliseconds 600
    } until ((Get-Date) -gt $deadline)
    if ($devices.Count -ne 1 -or $devices[0].Status -ne 'OK' -or $original -notmatch '^(oem\d+|bth)\.inf$') {
        throw 'Expected one physical USB Bluetooth controller with an active OEM or inbox Bluetooth driver. Check the selected controller in Device Manager.'
    }

    $original = $original.ToLowerInvariant()
    $section = ([string](Get-DeviceProperty $instance 'DriverInfSection')).Trim()
    if (!$section) { throw 'Windows did not report the OEM driver INF section.' }
    $source = Join-Path "$env:SystemRoot\INF" $original
    if (!(Test-Path -LiteralPath $source -PathType Leaf)) {
        throw "Windows reports active Bluetooth driver '$original', but '$source' is missing on disk. PodMotion requires a restorable driver backup before takeover. Re-select or reinstall your Bluetooth adapter driver in Device Manager, then run setup again."
    }
    $hash = (Get-FileHash -LiteralPath $source).Hash
    $backupInf = ''
    if ($original -ne 'bth.inf') {
        $backup = (New-Item -ItemType Directory -Path (Join-Path $installRoot ("oem-backup-" + [Guid]::NewGuid().ToString('N')))).FullName
        & "$env:SystemRoot\System32\pnputil.exe" /export-driver $original $backup | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "PnPUtil could not export $original. No takeover was attempted." }
        $exported = @(Get-ChildItem -LiteralPath $backup -Filter '*.inf' -Recurse |
            Where-Object { (Get-FileHash -LiteralPath $_.FullName).Hash -eq $hash })
        if ($exported.Count -ne 1) { throw 'The backed up OEM INF does not uniquely match the current installed INF.' }
        $backupInf = $exported[0].FullName
    }
    $State.Instance = $instance
    $State.Original = $original
    $State.DriverSection = $section
    $State.InfSHA256 = $hash
    $State.Backup = $backupInf
    $State.HardwareIds = @(Get-DeviceProperty $instance 'HardwareIds')
    $State.LocationPaths = @(Get-DeviceProperty $instance 'LocationPaths')
    $State.DriverVersion = Get-DeviceProperty $instance 'DriverVersion'
    $State.DriverProvider = Get-DeviceProperty $instance 'DriverProvider'
    Write-Journal $State
    $inspection = & (Join-Path $installRoot 'PodMotionRadioSetup.exe') inspect $instance $source $section 2>&1
    $toolExit = $LASTEXITCODE
    $inspection | Out-Host
    if ($toolExit -ne 0) { throw "OEM driver inspection failed for $original section $section (exit $toolExit). $inspection" }
    $State.Phase = 'Prepared'
    Write-Journal $State
    Remove-ObsoleteOemBackups $State.Backup
}

function Test-DeviceNeedsRestart([string]$Instance) {
    try {
        $prob = Get-DeviceProperty $Instance 'ProblemCode'
        if ($prob -eq 14) { return $true }
    } catch {}
    try {
        $devStatus = [uint32](Get-DeviceProperty $Instance 'DevNodeStatus')
        if (($devStatus -band 0x0100) -ne 0) { return $true }
    } catch {}
    return $false
}

function Test-OemRestartPending {
    if (!$oemRebootPending -or !(Test-Path -LiteralPath $oemRebootPending)) { return $false }
    # PnP can report OK in the same boot that returned 3010. A stale marker
    # only permits revalidation, never cleanup without checking the device.
    try {
        $boot = (Get-CimInstance Win32_OperatingSystem -Property LastBootUpTime -ErrorAction Stop).LastBootUpTime
        return !$boot -or (Get-Item -LiteralPath $oemRebootPending).LastWriteTimeUtc -ge $boot.ToUniversalTime()
    } catch { return $true }
}

function Wait-OriginalAdapter([string]$Instance, [bool]$RebootRequested = $false) {
    if (Test-OemRestartPending) { return 'PendingReboot' }
    $deadline = (Get-Date).AddSeconds(25)
    $needRestart = $RebootRequested
    do {
        $device = Get-PnpDevice -PresentOnly -InstanceId $Instance -ErrorAction SilentlyContinue
        if ($device) {
            if (Test-DeviceNeedsRestart $Instance) {
                $needRestart = $true
                break
            }
            if ($device.Status -eq 'OK' -and !$RebootRequested) {
                if ($oemRebootPending -and (Test-Path -LiteralPath $oemRebootPending)) {
                    Remove-Item -LiteralPath $oemRebootPending -Force
                }
                return 'Ready'
            }
        }
        if ($needRestart) { break }
        Start-Sleep -Milliseconds 500
    } until ((Get-Date) -gt $deadline)
    if ($needRestart) {
        if ($oemRebootPending) {
            Set-Content -LiteralPath $oemRebootPending -Value 'Windows requested a restart to finish restoring the original Bluetooth driver' -Encoding ASCII
        }
        Write-Warning 'The original Bluetooth driver is selected, but Windows requires a restart before Bluetooth resumes.'
        return 'PendingReboot'
    }
    throw 'The OEM driver is selected but the physical Bluetooth adapter is not ready. Reconnect it or restart Windows and retry recovery.'
}

function Test-NativeBluetoothDriver([string]$Instance) {
    $inf = Get-DeviceProperty $Instance 'DriverInfPath'
    $service = Get-DeviceProperty $Instance 'Service'
    $classGuid = Get-DeviceProperty $Instance 'ClassGuid'
    return ($inf -match '^(oem\d+|bth)\.inf$') -and
           ($service -eq 'BTHUSB') -and
           ($classGuid -eq '{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}')
}

function Restore-Adapter($State) {
    if (!$State.Instance) { return 'Ready' }
    if ($State.Instance -notmatch $usbInstancePattern -or $State.Original -notmatch '^(oem\d+|bth)\.inf$') {
        throw 'The saved Bluetooth adapter identity is invalid.'
    }
    $actual = Get-DeviceProperty $State.Instance 'DriverInfPath'
    $driverTool = Join-Path $installRoot 'PodMotionRadioSetup.exe'
    $infDirectory = Join-Path $env:SystemRoot 'INF'
    $inf = Join-Path $infDirectory $State.Original
    $rebootRequested = $false
    if ($State.Original -eq 'bth.inf') {
        if ($actual -eq 'bth.inf' -or ($actual -ne 'winusb.inf' -and (Test-NativeBluetoothDriver $State.Instance))) {
            return (Wait-OriginalAdapter $State.Instance)
        }
        if ($actual -ne 'winusb.inf' -and $actual) { throw "An unrelated driver is active for this device: $actual." }
        if (!(Test-OriginalDriverSource $State)) { throw 'The inbox Bluetooth INF or its recorded section is unavailable.' }
        & $driverTool bind $State.Instance $inf $State.DriverSection | Out-Host
        if ($LASTEXITCODE -notin 0,3010) { throw 'Inbox Bluetooth driver recovery failed.' }
        $rebootRequested = ($LASTEXITCODE -eq 3010)
        if ($rebootRequested) { return (Wait-OriginalAdapter $State.Instance $true) }
        $after = Get-DeviceProperty $State.Instance 'DriverInfPath'
        if ($after -ne 'bth.inf' -and !(Test-NativeBluetoothDriver $State.Instance)) {
            throw 'The inbox Bluetooth driver was not selected after recovery.'
        }
        return (Wait-OriginalAdapter $State.Instance $rebootRequested)
    }
    if ($State.InfSHA256) {
        if ($actual -match '^oem\d+\.inf$' -and
            (Get-FileHash -LiteralPath (Join-Path $infDirectory $actual)).Hash -eq $State.InfSHA256) {
            return (Wait-OriginalAdapter $State.Instance $false)
        }
        if ($actual -ne 'winusb.inf' -and (Test-NativeBluetoothDriver $State.Instance)) {
            return (Wait-OriginalAdapter $State.Instance $false)
        }
        if ($actual -ne 'winusb.inf' -and $actual) { throw "An unrelated driver is active for this device: $actual." }
        if (!(Test-Path -LiteralPath $inf) -or (Get-FileHash -LiteralPath $inf).Hash -ne $State.InfSHA256) {
            Confirm-PinnedFile $State.Backup $State.InfSHA256
            & "$env:SystemRoot\System32\pnputil.exe" /add-driver $State.Backup | Out-Host
            if ($LASTEXITCODE -notin 0,3010) { throw 'PnPUtil could not stage the saved OEM package.' }
            if ($LASTEXITCODE -eq 3010) { return (Wait-OriginalAdapter $State.Instance $true) }
            $inf = Get-ChildItem -LiteralPath $infDirectory -Filter 'oem*.inf' |
                Where-Object { (Get-FileHash -LiteralPath $_.FullName).Hash -eq $State.InfSHA256 } |
                Select-Object -First 1 -ExpandProperty FullName
            if (!$inf) { throw 'The original INF could not be located after staging the backup.' }
        }
        & $driverTool bind $State.Instance $inf $State.DriverSection | Out-Host
        if ($LASTEXITCODE -notin 0,3010) { throw 'OEM driver recovery did not complete. Check the output and retry after any requested restart.' }
        $rebootRequested = ($LASTEXITCODE -eq 3010)
        if ($rebootRequested) { return (Wait-OriginalAdapter $State.Instance $true) }
        $actual = Get-DeviceProperty $State.Instance 'DriverInfPath'
        if ($actual -notmatch '^oem\d+\.inf$') {
            if (Test-NativeBluetoothDriver $State.Instance) { return (Wait-OriginalAdapter $State.Instance $rebootRequested) }
            throw "Expected the original OEM driver, found $actual."
        }
        if ((Get-FileHash -LiteralPath (Join-Path $infDirectory $actual)).Hash -ne $State.InfSHA256) {
            if (!(Test-NativeBluetoothDriver $State.Instance)) {
                Confirm-PinnedFile (Join-Path $infDirectory $actual) $State.InfSHA256
            }
        }
    } else {
        if ($actual -eq 'winusb.inf') {
            & $driverTool restore $State.Instance | Out-Host
            if ($LASTEXITCODE -notin 0,3010) { throw 'Legacy OEM driver recovery did not complete.' }
            $rebootRequested = ($LASTEXITCODE -eq 3010)
            if ($rebootRequested) { return (Wait-OriginalAdapter $State.Instance $true) }
            $actual = Get-DeviceProperty $State.Instance 'DriverInfPath'
        }
        if ($actual -ne $State.Original -and !(Test-NativeBluetoothDriver $State.Instance)) {
            throw "Expected $($State.Original), found $actual."
        }
    }
    return (Wait-OriginalAdapter $State.Instance $rebootRequested)
}

function Stop-Backend([switch]$KeepAdapter) {
    $service = Get-Stage
    if (!$service) { return }
    if (!$KeepAdapter) { Set-Service $serviceName -StartupType Disabled }
    if ($service.Status -ne 'Stopped') {
        if ($KeepAdapter -and $service.Status -eq 'Running') {
            & "$env:SystemRoot\System32\sc.exe" control $serviceName 128 | Out-Null
            $probeDeadline = (Get-Date).AddSeconds(4)
            do {
                $current = Get-Stage
                if ($current.Status -in 'StopPending','Stopped') { break }
                Start-Sleep -Milliseconds 250
            } until ((Get-Date) -gt $probeDeadline)
            if ((Get-Stage).Status -eq 'Running') {
                Write-Host 'Installed service predates fast-update control; stopping via standard service control once.'
                Stop-Service $serviceName -NoWait
            }
        } else {
            Stop-Service $serviceName -NoWait
        }
        (Get-Stage).WaitForStatus('Stopped', [TimeSpan]::FromSeconds(85))
    }
}

function Remove-BackendService {
    if (!(Get-Stage)) { return }
    & "$env:SystemRoot\System32\sc.exe" delete $serviceName | Out-Host
    if ($LASTEXITCODE -notin 0,1060,1072) { throw 'Windows could not remove the PodMotion service.' }
    $deadline = (Get-Date).AddSeconds(5)
    while (Get-Stage) {
        if ((Get-Date) -ge $deadline) { throw 'Windows still holds the PodMotion service. Retry uninstall after restarting Windows.' }
        Start-Sleep -Milliseconds 250
    }
}

function Restore-OemState($State) {
    $oemResult = if (Test-OemRestartPending) { 'PendingReboot' } else { Restore-Adapter $State }
    if ($rebootPending -and (Test-Path -LiteralPath $rebootPending)) { Remove-Item -LiteralPath $rebootPending }
    if ($oemResult -eq 'PendingReboot' -or (Test-Path -LiteralPath $oemRebootPending)) {
        if (!(Test-Path -LiteralPath $oemRebootPending)) {
            Set-Content -LiteralPath $oemRebootPending -Value 'Restart Windows to complete OEM recovery' -Encoding ASCII
        }
        $State.Phase = 'RestoringPendingReboot'
        $oemResult = 'PendingReboot'
    } elseif ($oemResult -eq 'Ready') {
        $State.Phase = 'Restored'
    } else {
        throw 'OEM Bluetooth recovery could not be verified.'
    }
    Write-Journal $State
    return $oemResult
}

function Request-OemRestart {
    [Console]::Out.WriteLine('PODMOTION_ERR: Restart Windows to finish OEM Bluetooth recovery, then retry recovery or uninstall. Backups have been retained.')
    exit 3010
}

function Complete-BackendRemoval($State) {
    if ($State.Phase -ne 'Restored' -or (Test-Path -LiteralPath $oemRebootPending)) {
        throw 'Verify OEM Bluetooth recovery before removing the service or backups.'
    }
    Remove-BackendService
    Restore-WPods $State
    if ($rollback -and (Test-Path -LiteralPath $rollback)) { Remove-Item -LiteralPath $rollback }
    if ($installing -and (Test-Path -LiteralPath $installing)) { Remove-Item -LiteralPath $installing }
    if ($runtimeStatus -and (Test-Path -LiteralPath $runtimeStatus)) { Remove-Item -LiteralPath $runtimeStatus }
    $State.Phase = 'Removed'
    Write-Journal $State
    Remove-ObsoleteOemBackups
}

function Undo-FailedInstall($State, [bool]$ServiceCreated) {
    if (!$ServiceCreated -and (Get-Stage)) { throw 'A PodMotion service appeared during setup. Use uninstall to recover its state.' }
    Set-Content -LiteralPath $rollback -Value 'Installation failed' -Encoding ASCII
    if ($ServiceCreated) { Stop-Backend }
    if ((Restore-OemState $State) -eq 'PendingReboot') { return }
    Complete-BackendRemoval $State
}

function Undo-FailedUpdate($State) {
    Set-Content -LiteralPath $rollback -Value 'Update failed' -Encoding ASCII
    Stop-Backend
    return (Restore-OemState $State)
}

function Get-ServiceProcessId {
    $svc = Get-CimInstance Win32_Service -Filter "Name='$serviceName'" -ErrorAction SilentlyContinue
    if ($svc -and $svc.ProcessId) { return [uint32]$svc.ProcessId }
    return [uint32]0
}

function Read-RuntimeStatus {
    if (!$runtimeStatus -or !(Test-Path -LiteralPath $runtimeStatus -PathType Leaf)) { return $null }
    $lines = Get-Content -LiteralPath $runtimeStatus -Encoding UTF8 -ErrorAction SilentlyContinue
    if (!$lines) { return $null }
    $map = @{}
    foreach ($raw in $lines) {
        $line = $raw.Trim()
        if (!$line -or $line.StartsWith('[') -or $line.StartsWith('#') -or $line.StartsWith(';')) { continue }
        $eq = $line.IndexOf('=')
        if ($eq -lt 1) { continue }
        $map[$line.Substring(0, $eq).Trim()] = $line.Substring($eq + 1).Trim()
    }
    $parsedPid = [uint32]0
    if ($map['version'] -ne '1' -or ![uint32]::TryParse([string]$map['pid'], [ref]$parsedPid) -or !$parsedPid -or !$map['phase']) {
        return $null
    }
    return [PSCustomObject]@{
        Pid = $parsedPid
        Phase = [string]$map['phase']
        Stage = [string]$map['stage']
    }
}

function Wait-Online($State) {
    $deadline = (Get-Date).AddSeconds(190)
    do {
        $service = Get-Stage
        if (!$service -or $service.Status -eq 'Stopped' -or (Test-Path -LiteralPath $rollback)) { break }
        $livePid = Get-ServiceProcessId
        $rt = Read-RuntimeStatus
        if ((Test-Path -LiteralPath $rebootPending) -or
            ($rt -and $livePid -and $rt.Pid -eq $livePid -and $rt.Phase -eq 'winusb_reboot_required')) {
            return 'PendingReboot'
        }
        if ($rt -and $livePid -and $rt.Pid -eq $livePid -and $rt.Phase -eq 'ready' -and
            (Get-DeviceProperty $State.Instance 'DriverInfPath') -eq 'winusb.inf') {
            return 'Ready'
        }
        Start-Sleep -Milliseconds 500
    } until ((Get-Date) -gt $deadline)
    Get-Content -LiteralPath $log -Tail 15 -ErrorAction SilentlyContinue | Write-Host
    throw 'The backend did not finish enumerating the virtual Bluetooth adapter.'
}

function Register-Backend($State) {
    $State.Phase = 'Installing'
    Write-Journal $State
    # A boot without the one-time activation argument must restore OEM until
    # the Installed journal has committed. The service reads this protected marker.
    Set-Content -LiteralPath $installing -Value 'Installing' -Encoding ASCII
    $serviceExe = Join-Path $installRoot 'PodMotionRadioService.exe'
    New-Service -Name $serviceName -DisplayName 'PodMotion Bluetooth Sensor Backend' -BinaryPathName ('"' + $serviceExe + '"') -StartupType Automatic | Out-Null
}

function Start-Backend($State, [switch]$ActivateWinUsbOnline) {
    # Also repair older installations before any new driver binding.
    & "$env:SystemRoot\System32\sc.exe" config $serviceName 'start=' 'auto' | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'Windows could not configure automatic PodMotion startup.' }
    if ($ActivateWinUsbOnline) {
        & "$env:SystemRoot\System32\sc.exe" start $serviceName 'activate-winusb-online' | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'Windows could not start the PodMotion backend.' }
    } else {
        Start-Service $serviceName
    }
    $readiness = Wait-Online $State
    Assert-WPodsIsolated
    return $readiness
}

function Restore-LegacyOemAfterWPods($State) {
    if ($AdapterInstance -notmatch $usbInstancePattern) { return }

    $device = Get-PnpDevice -PresentOnly -InstanceId $AdapterInstance -ErrorAction SilentlyContinue
    if (!$device -or !(Test-PhysicalAdapter $device.InstanceId) -or
        (Get-DeviceProperty $device.InstanceId 'DriverInfPath') -ne 'winusb.inf') { return }

    $legacyJournal = Join-Path $legacyInstallRoot 'installation.json'
    if (!(Test-Path -LiteralPath $legacyJournal -PathType Leaf)) { return }
    $privileged = @('S-1-5-32-544', 'S-1-5-18')
    $readAccess = [int][Security.AccessControl.FileSystemRights]::ReadAndExecute -bor
        [int][Security.AccessControl.FileSystemRights]::Synchronize
    foreach ($path in $legacyInstallRoot, $legacyJournal) {
        if ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { return }
        $acl = Get-Acl -LiteralPath $path
        if ($acl.GetOwner([Security.Principal.SecurityIdentifier]).Value -notin $privileged) { return }
        foreach ($rule in $acl.GetAccessRules($true, $true, [Security.Principal.SecurityIdentifier])) {
            if ($rule.AccessControlType -eq 'Allow' -and $rule.IdentityReference.Value -notin $privileged -and
                ([int]$rule.FileSystemRights -band (-bnot $readAccess))) { return }
        }
    }

    $saved = Get-Content -LiteralPath $legacyJournal -Raw | ConvertFrom-Json
    if ($saved.Phase -ne 'Removed' -or $saved.Instance -ne $device.InstanceId -or
        $saved.Original -notmatch '^oem\d+\.inf$' -or $saved.InfSHA256 -notmatch '^[0-9a-f]{64}$' -or
        !$saved.DriverSection) { return }

    # Use the installed OEM INF. The legacy journal supplies its identity and digest.
    $inf = Join-Path "$env:SystemRoot\INF" $saved.Original
    if (!(Test-Path -LiteralPath $inf -PathType Leaf) -or (Get-FileHash -LiteralPath $inf).Hash -ne $saved.InfSHA256) { return }
    $State.Instance = $device.InstanceId
    $State.Original = $saved.Original
    $State.DriverSection = $saved.DriverSection
    $State.InfSHA256 = $saved.InfSHA256
    $State.Backup = $inf
    Write-Journal $State
    Write-Host 'Restoring the verified OEM driver left bound to WinUSB after WPods stopped.'
    if ((Restore-OemState $State) -eq 'PendingReboot') { Request-OemRestart }
}

function Prepare-Install {
    if (Get-Stage) { throw 'The PodMotion service already exists. Run -Action Uninstall first.' }
    $preWPods = Get-WPodsState
    if ($preWPods.AppRunning) { throw 'Exit WPods from its tray menu, then run this command again.' }
    $legacy = Get-LegacyBackendState
    $legacyHadWPods = $false
    if ($legacy.Active) {
        if (!$ReplaceLegacy) {
            throw 'A legacy AirPodsDcsRadio installation was detected. Pass -ReplaceLegacy to migrate cleanly.'
        }
        $legacyJournalPath = Join-Path $legacyInstallRoot 'installation.json'
        if (Test-Path -LiteralPath $legacyJournalPath -PathType Leaf) {
            try {
                $lj = Get-Content -LiteralPath $legacyJournalPath -Raw | ConvertFrom-Json
                if ($lj.WPods -and ($lj.WPods.Service -or $lj.WPods.Present)) { $legacyHadWPods = $true }
            } catch {}
        }
        if ($preWPods.Present -and !$ReplaceWPods -and !$legacyHadWPods) {
            throw 'WPods was detected; both services cannot share the adapter. Exit the tray app and pass -ReplaceWPods to authorize isolation.'
        }
        Uninstall-LegacyBackend
    }
    $previous = Get-WPodsState
    if ($previous.Present -and !$ReplaceWPods -and !$legacyHadWPods) { throw 'WPods was detected; both services cannot share the adapter. Exit the tray app and pass -ReplaceWPods to authorize isolation.' }
    if ($previous.AppRunning) { throw 'Exit WPods from its tray menu, then run this command again.' }
    if ($previous.Service -and ($previous.Start -notin 2,3,4 -or $previous.Status -notin 'Running','Stopped')) {
        throw 'WPods is changing state or has an unexpected startup mode. Retry after it settles.'
    }
    Confirm-BackendSources
    Copy-BackendFiles
    $state = [PSCustomObject]@{ Schema = 2; Phase = 'Preparing'; Instance = ''; Original = '';
        DriverSection = ''; InfSHA256 = ''; Backup = ''; HardwareIds = @(); LocationPaths = @();
        DriverVersion = ''; DriverProvider = ''; WPods = $previous }
    Write-Journal $state
    try {
        Suspend-WPods $state
        if ($state.WPods.Service) { Restore-LegacyOemAfterWPods $state }
        Save-OriginalDriver $state
    } catch {
        $failure = $_
        if (Test-Path -LiteralPath $oemRebootPending) { throw $failure }
        try {
            Restore-WPods $state
            $state.Phase = 'Removed'
            Write-Journal $state
        } catch { Write-Warning "WPods recovery needs attention: $($_.Exception.Message)" }
        throw $failure
    }
    return $state
}

function Test-RecoverableInstall($State) {
    return ($State.Phase -in 'Restored','RestoringPendingReboot','Installing') -or
        ($State.Phase -eq 'Installed' -and ((Test-Path -LiteralPath $rollback) -or
            (Test-Path -LiteralPath $oemRebootPending) -or (Test-Path -LiteralPath $installing)))
}

function Get-UpgradeDisposition {
    # A same-boot OEM restart always takes precedence over probing other tools.
    if (Test-OemRestartPending) { return 17 }
    $service = Get-Stage
    $hasJournal = Test-Path -LiteralPath $journal -PathType Leaf
    $wpodsNow = Get-WPodsState
    if ($wpodsNow.AppRunning) { return 14 }
    if (!$service -and !$hasJournal) {
        if (Test-Path -LiteralPath $oemRebootPending) { return 11 }
        if ($wpodsNow.Present -and !$ReplaceWPods) { return 15 }
        if ((Get-LegacyBackendState).Active) { return 13 }
        return 0
    }
    if (!$hasJournal) { return 11 }
    $state = Get-Content -LiteralPath $journal -Raw | ConvertFrom-Json
    if ($state.Phase -eq 'Removed' -and !$service) {
        if (Test-Path -LiteralPath $oemRebootPending) { return 11 }
        if ($wpodsNow.Present -and !$ReplaceWPods) { return 15 }
        if ((Get-LegacyBackendState).Active) { return 13 }
        return 0
    }
    $validBackup = $state.Instance -and (Test-OriginalDriverSource $state)
    if ($validBackup -and (Test-RecoverableInstall $state)) { return 16 }
    if (!$service -or $state.Phase -ne 'Installed' -or (Test-Path -LiteralPath $rollback) -or !$validBackup) {
        return 11
    }
    if ($AdapterInstance -and $AdapterInstance.Trim() -and
        $AdapterInstance.Trim().ToUpperInvariant() -ne $state.Instance.ToUpperInvariant()) {
        return 12
    }
    return 10
}

if ($Action -eq 'Status') {
    $service = Get-Stage
    if ($service) { $service | Select-Object Name, Status, StartType | Format-Table -AutoSize | Out-Host }
    else { Write-Output 'The PodMotion backend service is not installed.' }
    $legacy = Get-LegacyBackendState
    if ($legacy.Active) { Write-Warning "Legacy AirPodsDcsRadio installation detected (Phase=$($legacy.Phase))." }
    Get-WPodsState | Select-Object Present, Status, Start, AppRunning, @{n='StartupEntries';e={@($_.Startup).Count}} | Format-Table -AutoSize | Out-Host
    if (Test-Path -LiteralPath $journal) {
        Get-Content -LiteralPath $journal -Raw | ConvertFrom-Json | Select-Object Phase, Instance, Original, DriverVersion, Backup | Format-List | Out-Host
    }
    if (Test-Path -LiteralPath $runtimeStatus) {
        Get-Content -LiteralPath $runtimeStatus -ErrorAction SilentlyContinue | Out-Host
    }
    if (Test-Path -LiteralPath $oemRebootPending) { Write-Warning 'Restart Windows to finish restoring the original OEM Bluetooth driver.' }
    elseif (Test-Path -LiteralPath $rollback) { Write-Warning 'The backend is latched in Bluetooth recovery mode.' }
    elseif (Test-Path -LiteralPath $rebootPending) { Write-Warning 'Restart Windows to finish activating the WinUSB adapter.' }
    if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log -Tail 15 }
    return
}

if ($Action -eq 'CheckUpgrade') {
    exit (Get-UpgradeDisposition)
}

try {
Require-Administrator
if ($Action -eq 'VerifyUsbip') { Confirm-UsbipDriver; return }
if ($Action -eq 'InstallUsbip') {
    $usbipCode = Invoke-InstallUsbip
    if ($usbipCode -ne 0) { exit $usbipCode }
    return
}
$lock = [Threading.Mutex]::new($false, 'Global\PodMotionRadio.Installation')
$locked = $false
try {
    try { $locked = $lock.WaitOne(0) }
    catch [Threading.AbandonedMutexException] { $locked = $true }
    if (!$locked) { throw 'PodMotion setup is already running.' }
    $state = if (Test-Path -LiteralPath $journal -PathType Leaf) {
        Protect-BackendPath $installRoot
        Protect-BackendPath $journal
        Get-Content -LiteralPath $journal -Raw | ConvertFrom-Json
    }

    if ($Action -in 'EmergencyRestore','Uninstall') {
        if (!$state) { throw 'No PodMotion recovery journal exists. If setup never ran, no PodMotion takeover occurred.' }
        if ($state.Phase -eq 'Removed') { Write-Output 'This installation was already removed.'; return }
        if ($Action -eq 'EmergencyRestore' -and !$state.Instance) {
            throw 'Setup did not record an OEM device or take it over. Use -Action Uninstall to restore any saved coexistence settings.'
        }
        # After the OEM driver is restored and PodMotion is removed, WPods may
        # already have restarted before the final journal write could complete.
        $resumeRemoval = $state.Phase -eq 'Restored' -and !(Get-Stage) -and !(Test-Path -LiteralPath $oemRebootPending)
        if (!$resumeRemoval) {
            Set-Content -LiteralPath $rollback -Value 'Manual recovery' -Encoding ASCII
            Stop-Backend
            $wpods = Get-Service WPodsService -ErrorAction SilentlyContinue
            if ($wpods -and ($wpods.Status -ne 'Stopped' -or $wpods.StartType -ne 'Disabled') -and $state.Instance) {
                throw 'WPodsService was re-enabled. Stop and disable it before retrying OEM Bluetooth recovery.'
            }
            if ((Restore-OemState $state) -eq 'PendingReboot') { Request-OemRestart }
            Write-Host 'The original adapter driver is restored. Allow Windows time to reconnect Bluetooth devices.'
        }
        if ($Action -eq 'EmergencyRestore') {
            Write-Host 'PodMotion remains disabled. Use -Action Uninstall to finish cleanup.'
            return
        }
        Complete-BackendRemoval $state
        Write-Host 'PodMotion backend removed.'
        return
    }

    Confirm-BootPolicy

    if ($Action -eq 'Update') {
        if (Test-OemRestartPending) { Request-OemRestart }
        if ($state -and (Test-RecoverableInstall $state)) {
            throw 'Finish OEM recovery or run Install -RecoverLatched before updating the backend.'
        }
        if (!$state -or $state.Phase -ne 'Installed' -or !(Get-Stage)) {
            throw 'The PodMotion backend is not currently in the Installed state. Run -Action Install first.'
        }
        Confirm-UsbipDriver
        Assert-WPodsIsolated
        Confirm-BackendSources
        if (!(Test-OriginalDriverSource $state)) { throw 'The original Bluetooth driver source is unavailable.' }
        try {
            Stop-Backend -KeepAdapter
            if (Test-Path -LiteralPath $oemRebootPending) { throw 'OEM recovery requires a restart.' }
            Copy-BackendFiles
            if (Test-Path -LiteralPath $runtimeStatus) { Remove-Item -LiteralPath $runtimeStatus }
            if (Test-Path -LiteralPath $rollback) { Remove-Item -LiteralPath $rollback }
            Set-Content -LiteralPath $log -Value ''
            Protect-BackendPath $log
            $readiness = Start-Backend $state
            if ($readiness -eq 'PendingReboot') {
                Write-Output 'Backend binaries updated. Restart Windows to finish activating the WinUSB adapter.'
            } else {
                Write-Output 'PodMotion backend updated and ready.'
            }
            return
        } catch {
            $failure = $_
            try {
                if ((Undo-FailedUpdate $state) -eq 'PendingReboot') { Request-OemRestart }
            } catch { Write-Warning "Automatic recovery needs attention. Run PodMotionRestore.exe or EmergencyRestoreBluetooth.bat. $($_.Exception.Message)" }
            throw $failure
        }
    }

    if ($Action -eq 'Install' -and $RecoverLatched -and $state -and (Test-RecoverableInstall $state)) {
        $savedInstance = $state.Instance
        $savedHadWPods = [bool]($state.WPods -and ($state.WPods.Service -or $state.WPods.Present))
        Set-Content -LiteralPath $rollback -Value 'Recovering latched installation' -Encoding ASCII
        Stop-Backend
        $oemState = Restore-OemState $state
        if ($oemState -eq 'PendingReboot') { Request-OemRestart }
        Complete-BackendRemoval $state
        if (!$AdapterInstance -and $savedInstance) { $AdapterInstance = $savedInstance }
        if ($savedHadWPods) { $ReplaceWPods = $true }
    }
    if (Test-Path -LiteralPath $oemRebootPending) { throw 'Finish OEM recovery before installing the backend.' }
    if ($state -and $state.Phase -notin 'Removed','Prepared') { throw 'Recover the previous installation with -Action Uninstall first.' }
    if ($Action -eq 'Install') { Confirm-UsbipDriver }
    if (!$state -or $state.Phase -eq 'Removed') { $state = Prepare-Install }
    if ($AdapterInstance -and $AdapterInstance.ToUpperInvariant() -ne $state.Instance.ToUpperInvariant()) {
        throw 'A different adapter is already prepared. Uninstall before selecting another controller.'
    }
    Assert-WPodsIsolated
    if ($Action -eq 'DisableWPods') {
        Write-Output 'Coexistence checks passed and the OEM driver backup is ready. No WinUSB takeover has occurred.'
        return
    }
    if (Get-Stage) { throw 'The PodMotion service already exists.' }
    if ((Get-DeviceProperty $state.Instance 'DriverInfPath') -ne $state.Original) { throw 'The backed-up physical driver has changed. Uninstall and prepare the adapter again.' }
    $activeOriginalInf = Join-Path "$env:SystemRoot\INF" $state.Original
    if (!(Test-Path -LiteralPath $activeOriginalInf -PathType Leaf)) {
        throw "The backed-up Bluetooth driver '$($state.Original)' is no longer present at '$activeOriginalInf'. Re-select or reinstall your Bluetooth adapter driver in Device Manager, then run setup again."
    }
    Confirm-PinnedFile $activeOriginalInf $state.InfSHA256
    if ($state.Original -ne 'bth.inf') { Confirm-PinnedFile $state.Backup $state.InfSHA256 }
    $serviceCreated = $false
    try {
        $settings = Join-Path $installRoot 'radio.ini'
        Set-Content -LiteralPath $settings -Encoding Unicode -Value @(
            '[radio]'
            "instance=$($state.Instance)"
            "original-inf=$($state.Original)"
            "original-section=$($state.DriverSection)"
            "usbip=$usbip"
        )
        Protect-BackendPath $settings
        Set-Content -LiteralPath $log -Value ''
        Protect-BackendPath $log
        if (Test-Path -LiteralPath $runtimeStatus) { Remove-Item -LiteralPath $runtimeStatus }
        if (Test-Path -LiteralPath $rollback) { Remove-Item -LiteralPath $rollback }
        if (Test-Path -LiteralPath $rebootPending) { Remove-Item -LiteralPath $rebootPending }
        Register-Backend $state
        $serviceCreated = $true
        $readiness = Start-Backend $state -ActivateWinUsbOnline
        $state.Phase = 'Installed'
        Write-Journal $state
        Remove-Item -LiteralPath $installing
        if ($readiness -eq 'PendingReboot') {
            Write-Output 'The backend is installed. Restart Windows to finish activating the WinUSB adapter.'
        } else {
            Write-Output 'The PodMotion backend is running and will start with Windows.'
        }
    } catch {
        $failure = $_.Exception.Message
        try {
            Undo-FailedInstall $state $serviceCreated
            if ($state.Phase -eq 'RestoringPendingReboot') { Request-OemRestart }
        } catch {
            throw "$failure Automatic recovery needs attention. Use PodMotionRestore.exe or uninstall to finish recovery. $($_.Exception.Message)"
        }
        throw "$failure The OEM driver and prior WPods settings were restored. Run setup again to retry."
    }
} finally {
    if ($locked) { $lock.ReleaseMutex() }
    $lock.Dispose()
}
} catch {
    [Console]::Out.WriteLine('PODMOTION_ERR: ' + ($_.Exception.Message -replace '[\r\n]+', ' '))
    throw
}
