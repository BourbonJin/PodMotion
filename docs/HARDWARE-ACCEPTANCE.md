# Hardware Acceptance, Hot-Update & Recovery Checklist

**English** | [简体中文](HARDWARE-ACCEPTANCE.zh-CN.md) · [Back to README](../README.md)

---

This checklist covers physical USB Bluetooth controller handover, upgrades, reboot behavior, and OEM driver recovery on Windows 11 x64. Keep a wired keyboard and mouse connected during initial validation, and confirm **Secure Boot is ON** and **TestSigning is OFF**.

---

## 1. Graphical Wizard Install & In-Place Upgrade (Recommended)

Before testing a clean install, record the baseline state of `PodMotionRadio`, the active Bluetooth driver, and `usbip-win2` (`Setup-PodMotionRadio.ps1 -Action Status` and `PodMotionRadioSetup.exe list-adapters`).

1. Run `PodMotion-Setup-x64.exe` (automatically matches English or Simplified Chinese).
2. Confirm that a single detected USB Bluetooth controller is selected automatically (skipping the chooser page), while multiple controllers display the dropdown chooser. When upgrading an existing PodMotion installation, confirm that Setup preserves the configured controller.
   - Disconnect Bluetooth audio devices beforehand on a first install to minimize the chance of Windows requiring a reboot for the driver switch.
   - If `usbip-win2` is not yet installed, verify that **Preparing Bluetooth** installs the verified base files and client driver in the background and prompts cleanly if Windows requires a reboot.
3. Launch `PodMotion.exe`, connect your paired AirPods, click **Start**, and verify simultaneous A2DP stereo audio and ~50 Hz 3-axis telemetry. Run the **4-Step Quick Pitch Calibration (`Level → Up → Down → Center`)** and confirm zero cross-axis roll/pitch drift during horizontal head turns.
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
powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action Install

# Fast in-place backend hot-update preserving WinUSB binding (control code 128)
powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action Update
```

---

## 3. One-Click OEM Bluetooth Recovery & Full Uninstall

- **One-Click OEM Restore**: Launch **PodMotion - Restore OEM Bluetooth** (`PodMotionRestore.exe`) from the Start Menu or Desktop, or run `EmergencyRestoreBluetooth.bat` / `Setup-PodMotionRadio.ps1 -Action EmergencyRestore`.
- **Full Uninstall**: Uninstall `PodMotion` from Windows **Settings -> Apps -> Installed apps** (or run `Setup-PodMotionRadio.ps1 -Action Uninstall` in an elevated PowerShell prompt for portable installs).
