# Changelog

**English** | [简体中文](CHANGELOG.zh-CN.md) · [Back to README](README.md)

---

## 0.3.0 — PodMotion Spatial Motion Hub, Multi-Protocol UDP Telemetry & Precision D2D Client (2026-12-02)

- **PodMotion Full-Stack Release**: Ships the `PodMotion.exe` desktop client, `PodMotionProbe.exe` CLI utility, `PodMotionRadio` Windows service, and bilingual `PodMotion-Setup-x64.exe` graphical installer with seamless in-place upgrades and transactional INI configuration persistence.
- **Zero-Allocation Multi-Protocol UDP Telemetry Engine**: Added `src/udp_telemetry.hpp` supporting runtime switching between **OpenTrack `double[6]` binary** (`127.0.0.1:4242`), **UTF-8 JSON sensor stream** (`127.0.0.1:4243`, including sequence, timestamp, calibrated Euler angles, relative quaternion, raw quaternion, AAP service ID, and battery levels), and **simultaneous dual-stream output** on custom ports. OpenTrack profile export (`Write Profile`) updates `PodMotion Head Tracking.ini` non-destructively without overwriting unrelated user profiles.
- **Direct2D + DirectWrite Precision Desktop Client**: Compact `540 × 440` DIP `PerMonitorV2` vector UI featuring **instant English / Simplified Chinese switching**, neutral **Zinc Dark / Paper Light / System** themes, orthographic wireframe gimbal reticle, **4-dot sequential quick pitch calibration (`Level → Up → Down → Center`, ~8 seconds with live pre-calibration pose preview)**, global keyboard + HID joystick/gamepad/HOTAS recenter hotkeys (tap-to-recenter & hold-to-center), one-click Python UDP listener snippet, and redacted diagnostic export.
- **Live Backend Status Contract & Fast Boot Enumeration**: Added PID-bound `runtime-status.ini` state synchronization, deferred named-pipe readiness until virtual USB configuration, fast post-reboot `usbip2_ude` enumeration recovery, startup zero-quaternion jump filtering, automatic USB Bluetooth controller discovery in Setup, and one-click OEM driver recovery (`PodMotionRestore.exe`).

## 0.2.0 — Signed User-Mode Relay Architecture, IPC Hardening & MediaTek Sleep Fix (2026-11-29)

- **Zero Unsigned Kernel Drivers**: Standardized exclusively on inbox Microsoft-signed `WinUSB` (`winusb.inf`) + Microsoft WHLK-signed `usbip-win2 0.9.8.1` with Secure Boot `ON` and TestSigning `OFF`.
- **Named-Pipe Impersonation Defense & AAP Uplink Whitelist**: Client opens `\\.\pipe\PodMotion.Radio.Aap` with `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` and verifies `SYSTEM` / `Administrators` pipe ownership; server enforces strict `aap::allowed_request` packet filtering and `PID 4` kernel-only loopback USB/IP attachment.
- **Event-Driven USB Relay & MediaTek `0xFC38` Guard**: Eliminated polling jitter with persistent overlapped reads, disabled WinUSB selective suspend, and intercepted vendor sleep command `HCI 0xFC38` on MediaTek controllers to prevent idle USB disconnects.
