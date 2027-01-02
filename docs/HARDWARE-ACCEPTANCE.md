# Hardware Acceptance, Hot-Update & Recovery Checklist

[Back to README](../README.md) · [简体中文主页](zh-CN/README.md)

---

This checklist covers physical USB Bluetooth controller handover, upgrades, reboot behavior, and OEM driver recovery on Windows 10 (2004 / build 19041+) and Windows 11 x64. Keep a wired keyboard and mouse connected during initial validation, keep kernel code integrity enabled and **TestSigning OFF**, and leave **Secure Boot ON** where available. Record OS build, adapter VID/PID, headset model, firmware, audio state, and package hash for each run.

---

## 1. Graphical Wizard Install & In-Place Upgrade (Recommended)

Before testing a clean install, record the baseline state of `PodMotionRadio`, the active Bluetooth driver, and `usbip-win2` (`Setup-PodMotionRadio.ps1 -Action Status` and `PodMotionRadioSetup.exe list-adapters`).

1. Run `PodMotion-Setup-x64.exe` (automatically matches English or Simplified Chinese).
2. Confirm that a single detected USB Bluetooth controller is selected automatically (skipping the chooser page), while multiple controllers display the dropdown chooser. When upgrading an existing PodMotion installation, confirm that Setup preserves the configured controller.
   - Disconnect Bluetooth audio devices beforehand on a first install to minimize the chance of Windows requiring a reboot for the driver switch.
   - If `usbip-win2` is not yet installed, verify that **Preparing Bluetooth** installs the verified base files and client driver in the background and prompts cleanly if Windows requires a reboot.
3. Launch `PodMotion.exe`, connect your paired AirPods, click **Start**, and verify simultaneous A2DP stereo audio and ~50 Hz 3-axis telemetry. Run the **4-Step Quick Pitch Calibration (`Level → Up → Down → Center`)** and record any cross-axis roll or pitch during horizontal turns. Keep nods within 15–35°.
4. Quit and relaunch `PodMotion.exe`; confirm that auto-start resumes cleanly when the remembered AirPods are connected.
5. Run `sc.exe qc PodMotionRadio` after fresh install and in-place upgrade to verify `START_TYPE : 2 AUTO_START`. Restart Windows and confirm that system Bluetooth enumerates promptly and `PodMotion.exe` streams pose frames immediately upon launch.
6. Launch Uninstall and cancel it — verify that `PodMotionRadio` and Bluetooth remain active. Run Uninstall to completion and confirm that your backed-up OEM Bluetooth driver is restored cleanly.

---

## 2. Portable ZIP CLI Deployment & Hot-Update

```powershell
# Inspect current service, OEM backup, and physical Bluetooth adapters (read-only)
powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action Status
.\PodMotionRadioSetup.exe list-adapters

# Verify/install signed usbip-win2 and commission the backend service
powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action InstallUsbip
if ($LASTEXITCODE -ne 0) { throw "InstallUsbip returned $LASTEXITCODE. Resolve it before continuing." }
powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action Install
```

For a separate upgrade test, use the new package after confirming the installed backend is ready.

```powershell
powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action CheckUpgrade
if ($LASTEXITCODE -ne 10) { throw "CheckUpgrade returned $LASTEXITCODE. See the table below." }
powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action Update
```

---

## 3. One-Click OEM Bluetooth Recovery & Full Uninstall

- **One-Click OEM Restore**: Launch **PodMotion - Restore OEM Bluetooth** (`PodMotionRestore.exe`) from the Start Menu or Desktop, or run `EmergencyRestoreBluetooth.bat` / `Setup-PodMotionRadio.ps1 -Action EmergencyRestore`.
- **Full Uninstall**: Uninstall `PodMotion` from Windows **Settings -> Apps -> Installed apps** (or run `Setup-PodMotionRadio.ps1 -Action Uninstall` in an elevated PowerShell prompt for portable installs).

Use **Alt+Y** or **Left Arrow, Enter** at the recovery confirmation. The default choice cancels recovery. Distinguish USB/IP prerequisite restart, WinUSB activation restart and OEM recovery restart. Only the last case requires retaining the recovery state and retrying recovery or uninstall after reboot.

| `CheckUpgrade` | Expected action |
| --- | --- |
| 0 | Fresh install. Confirm adapter selection. |
| 10 | In-place update with the configured adapter. |
| 11 / 12 | Stop for incomplete state or an adapter mismatch. Inspect the journal before retrying. |
| 13 | Migrate the legacy backend. |
| 14 / 15 | Exit the running WPods app or resolve the WPods isolation conflict. |
| 16 | Recover an interrupted or latched install from validated sources. Verify the OEM adapter before reinstalling. |
| 17 | Block changes until Windows restarts. A failed boot-time query must also keep the block. |

On a dedicated recovery test machine, exercise an interrupted first activation. Confirm automatic startup is armed before the binding changes. An ordinary boot with `installing.flag` must attempt OEM restoration. When OEM recovery returns 3010, check that `installation.json` records `RestoringPendingReboot`, the service and backups remain, the client is not offered for launch, and Uninstall aborts before deleting files. Repeating in the same boot must still block. Restart, reconnect the physical adapter and repeat the action. Confirm PnP health before `Removed` or fresh installation. Do not manually delete flags or driver backups.

## 4. Radio, rate and handover acceptance

1. Run `mingw32-make windows-test` and `mingw32-make installer` with the [pinned tools](DEVELOPMENT.md). Verify both SHA-256 entries, the six file versions and the two wizard languages. Run the release binary gate with the fixture as a positive control.
2. With A2DP active, exercise small ACLs and mixed signaling on a controlled HCI trace or fixture. Check that private responses never reach Windows, each IN completion fits its URB, continuation PB is 1, Windows CIDs remain distinct and completion counts balance. Include a pending read cancellation, a stalled pipe client and a Reset during traffic.
3. Switch 50 → 60 → 100 → 50 Hz. Hold each target for at least six seconds. Save redacted diagnostics with the requested, sent and observed intervals, generation and retry count. Compare with decoded IMU timestamps. UDP may deliver fewer datagrams than IMU subframes. For firmware staying near 50 Hz, expect one retry, then a translated status note and unchanged saved settings after relaunch.
4. Put each bud in the case in turn. Verify brief outliers leave the center intact. A sustained reference jump or genuine service change should show centering, interrupt active calibration and resume near neutral after holding still for one second. Check a late HID descriptor during WX tracking and rate/stop commands following migration in both directions.
5. Exercise a brief virtual-radio interruption and sleep/resume. Check the current PID in `%ProgramFiles%\PodMotion Backend\runtime-status.ini` and the transition `ready → enumerating → ready` after a short loss. Record time to first fresh UDP pose, audio continuity and any rollback. A headset-only pause may leave the virtual adapter ready.
