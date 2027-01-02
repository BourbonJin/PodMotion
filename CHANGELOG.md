# Changelog

[Back to README](README.md) · [简体中文主页](docs/zh-CN/README.md)

---

## 0.3.9 — Deep Reliability Hardening, Signaling Reassembly, Rate Verification & Recovery State Machine (2027-01-02)

### Bluetooth & Recovery Hardening
- **Per-Handle Classic L2CAP Signaling Reassembly & ACL Framing (`U2`, `U4`)**: Reassemble fragmented Classic L2CAP signaling (`CID 0x0001`) by handle and direction, strip private AAP commands from compound responses, rewrite L2CAP lengths, drain filtered ACL frames within each Windows bulk IN URB capacity (`PB=1` continuations), track Windows dynamic CID allocations across outgoing fragments, reject invalid ACL budgets (`< 4`), oversized private reports, and short writes, defer conflicting Windows URBs across private credit gaps per handle, and serialize `HCI_Reset` with in-flight ACL submissions.
- **Cross-Thread WinUSB Cancellation, Control Faults & Bounded IPC (`U1`, `U3`, `I1–I3`, `C1`, `C5`)**: Capture the issuing worker's cancellation event by value before cross-thread stop (`CancelIoEx`), surface control queue faults and restart the relay on bounded 6-second disconnect expiry, replace unbounded `FlushFileBuffers` with cancellable bounded pipe teardown and per-pass drain limits, isolate `PODMOTION_TEST_RELAY` strictly to `radio_fixture.exe`, republish `ready` after brief `<15 s` radio losses, and track resume generations cleanly across sleep/wake.
- **Fast Startup (`Hiberboot`) / Power-Resume Recovery Re-Arming & High-Load A2DP Audio Pipeline**: Re-arm physical USB port reset (`startup_reset_available`) and idle `usbip2_ude` virtual-controller restart (`virtual_reset_available`) budgets on every Windows power-resume transition (fixing Bluetooth disappearing after Fast Startup shutdown/power-on cycles) without clobbering physical port-reset fallback after a `no-usb-transfers` recovery; reduce reserved Classic ACL controller credits from `2` to `1` on adapters with `< 8` total buffers (restoring `+50%` A2DP transmit headroom on 4-buffer Intel AX200/AX201/AX210 controllers); split USB/IP socket write serialization from URB queue dispatch with per-endpoint wakeups, `256`-URB queue depth, `256 KB` loopback socket buffers, and `HIGH_PRIORITY_CLASS` relay scheduling so CPU-saturated games cannot starve A2DP audio completions.
- **Pre-Activation Auto-Recovery & `PendingReboot` OEM Protection (`R1`, `R2`, `R3`)**: Arm `PodMotionRadio` automatic startup before first WinUSB activation so an interrupted `Installing` phase auto-recovers OEM Bluetooth on next boot; retain recovery journal (`RestoringPendingReboot`), service, and driver backups when OEM restore returns `3010` (`CheckUpgrade` exit `17` vs recoverable `16`), abort uninstall before deleting files until OEM health is verified post-reboot, and document keyboard-only (`Alt+Y`) confirmation in `PodMotionRestore.exe` and `EmergencyRestoreBluetooth.bat`.

### Tracking, Calibration & Desktop Client
- **IMU Subframe Rate Verification & Source-Bound Commands (`M4`, `U5`)**: Separate `requested_interval_us`, `sent_interval_us`, and `observed_interval_us` (measured from decoded IMU `ts1` subframes); retry `60 / 100 Hz` once per generation after two sustained ~50 Hz windows and display a bilingual session notice if firmware remains near 50 Hz; bind rate/stop commands to the active `SensorDataWX` or `RemoteHID` source and reacquire neutral after confirmed `>45 deg` reference jumps or sustained bud handovers.
- **Pose Math, Calibration Diagnostics, Anti-Poisoning `12.0 s` Hann-WLS Drift Lock & Client Resilience (`M1–M3`, `C2–C4`, `G1–G2`)**: Preserve exact 3D rotation at `Pitch = ±90 deg` gimbal poles, drive `EquatorStabilizer` from elapsed sensor time `dt_s` across 50 / 60 / 100 Hz, upgrade `YawDriftCompensator` from `4.0 s` to `12.0 s` Hann-WLS with unweighted-rect / half-window uniformity checks and a `0.015 deg/s` deadband (eliminating `±0.27 deg/s` resting-breathing main-lobe leakage and false synthetic yaw drift on zero-drift headsets while preserving breathing-tolerant post-turn self-healing), report explicit bilingual diagnostics when calibration nods exceed `40 deg`, serialize INI read-modify-replace transactions, switch UDP output to nonblocking (`FIONBIO`), confine WinHTTP handle teardown to its worker thread, and rebuild lost Direct2D resources cleanly.

### Packaging, Metadata & Automated Gates
- **All-Six-Executable Versioning & Release Binary Gate**: Embed synchronized `VERSIONINFO` resources (`0.3.9.0`) across all six x64 executables (`PodMotion.exe`, `PodMotionProbe.exe`, `PodMotionRestore.exe`, `PodMotionRadio.exe`, `PodMotionRadioSetup.exe`, `PodMotionRadioService.exe`), add `tests/release_binaries_test.ps1` (PE32+ x64, version, and narrow/UTF-16LE test-relay isolation gate in packaging & CI), add `make clean`, and expand unit, concurrency, and rollback test suites.

## 0.3.8 — Breathing-Tolerant Self-Healing, Hann-WLS Drift Estimator, Default S-Curve Profile & GPLv3 Licensing (2026-12-30)

- **Fixed Post-Turn Straight-Ahead Self-Healing Under Natural Human Breathing**:
  - Decoupled `hud_bleed` stillness tracking from drift-learning windows in `src/yaw_drift.hpp`, replacing shared mid-window slope aborts (which natural `~0.4 Hz`, `+-0.3 deg` human breathing micro-sway reset every `~1.4 s` in `v0.3.7`) with an independent `1.20 deg` 3D anchor bounding sphere inside the narrow straight-ahead HUD sightline cone (`+-3.0 deg` Yaw, `+-2.5 deg` Pitch, `+-3.5 deg` Roll).
  - Reliably self-heals `1-2 deg` 6-axis post-turn dynamic IMU residuals at `0.15 deg/s` after `3.0 s` of normal forward gaze while re-anchoring immediately whenever deliberate slow aiming sweeps outside the `1.20 deg` envelope.
- **Upgraded Gyroscope Bias Estimator to `4.0 s` Hann-Windowed WLS & Hardware `ts1` Crystal Timebase**:
  - Replaced `2.2-2.5 s` rectangular OLS + mid-window truncation with full-window `4.0 s` Hann-tapered weighted least squares (`-32 dB` breathing sidelobe rejection, unbiased on linear thermal drift) and symmetric end-of-window rate gating (`0.38 deg/s` pre-EMA, `0.25 deg/s` physical MEMS ceiling).
  - Wired AirPods `3.913 MHz` hardware crystal timestamps (`ImuFrame::ts1`) into `YawDriftCompensator` to eliminate Bluetooth/USB-IP packet-arrival jitter, and maintained learned constant bias subtraction across brief (`< 1 s`) Bluetooth pauses.
- **Built-In Progressive S-Curve & Conflict-Free Default OpenTrack Profile**:
  - Upgraded the default `PodMotion Head Tracking.ini` template (`src/opentrack_setup.cpp`, `config/PodMotion Head Tracking.ini`) with flight-tested progressive S-curves (`3.0x` center precision zone, `2.5x` asymmetric look-down cockpit instrument slope, full `180 deg` / `-90 deg` edge authority), tuned `Accela` parameters (`0.85 deg` sensitivity, `0.15 deg` micro-deadzone), and explicit joystick center unbinding (`guid-center=`, `button-center=-1`) to prevent double-recenter conflicts (existing user profiles preserve custom curves on port updates).
- **License Transition to `GPL-3.0-only` With Commercial Dual-Licensing**:
  - Starting with `v0.3.8`, PodMotion is distributed under the **GNU General Public License v3.0 only (`GPL-3.0-only`)** alongside maintainer commercial dual-licensing and an inbound Contributor License Grant (`CONTRIBUTING.md`). Historical tags `<= v0.3.7` remain under their original published terms, and independent external applications installed separately by end users that consume localhost UDP telemetry (`127.0.0.1:4242` / `4243`) remain unaffected.

## 0.3.7 — Yaw Drift Compensator Overhaul & Quaternion Equator De-Jitter (2026-12-24)

- **Overhauled Online Yaw Drift Compensation Against Large-Turn Return Offset**:
  - Wired per-packet peak 3-axis hardware gyroscope magnitude (`ImuFrame::f26`) into `YawDriftCompensator` (`<= 12 deg/s` motion gate) alongside quaternion frame-step and stride checks.
  - Restricted stationary gyro-bias learning to the relaxed forward posture (`+-10 deg` Yaw, `+-12 deg` Pitch, `+-10 deg` Roll) after a `0.6 s` post-turn settling cooldown so muscular neck creep while checking 6 o'clock or looking steeply up/down never poisons the learned gyro bias.
  - Replaced 2-point window endpoint differencing with zero-allocation online ordinary least-squares (OLS) linear regression plus `rms_residual <= 0.28 deg` curvature rejection, and tightened the physical MEMS bias ceiling from `1.0 deg/s` to `0.25 deg/s`.
  - Narrowed the straight-ahead `hud_bleed` pitch cone from `+-8.0 deg` to `+-2.5 deg` (and roll to `+-3.5 deg`) so looking down at cockpit UFC/MFD panels never drags the center point.
- **Eliminated Intermittent Center/Equator Flicker (`w ~ 0` Q15 Quantization Cliff)**:
  - Root-caused intermittent `~0.9-1.2 deg` pose flicker/frame drops when the worn AirPods attitude sits near the 3-component Q15 quaternion equator (`x^2 + y^2 + z^2 ~ 1.0`, `w = sqrt(1 - x^2 - y^2 - z^2) -> 0`, where `dw/dx = -x/w` diverges on 1-LSB noise).
  - Relaxed the Q15 unit-norm guard in `src/motion.hpp` (`1.0002 -> 1.002`) so equator-rounded frames are never dropped, and added `head_pose::EquatorStabilizer` (`S^3` hemisphere unwrapping + gyro-gated equator `w` damping) reducing stationary equator flicker by `>8x` with zero turn latency.

## 0.3.6 — Realtek RTL8922AE Fix, Apple RemoteHID (`0x0800`) H1 Support & Ready-State Diagnostics (2026-12-15)

- **Fixed Realtek RTL8922AE (`13D3:3617`, `RtkBtFilter2`) & Non-MediaTek Bluetooth Startup Compatibility**:
  - Recognized OEM Realtek modules (`13D3:3617` RTL8922AE, `13D3:3570..3572`) in `src/adapter_quirks.hpp`.
  - Generalized `WinUsbRadio::reset_controller_state()` so pre-attach `HCI_Reset (0x0C03)` is sent only for MediaTek controllers, leaving firmware/RF initialization on Realtek, Intel, Qualcomm, CSR, and other adapters completely to their native Windows Bluetooth drivers.
  - Preserved physical `bcdUSB <= 0x0200` (such as `0x0100` on `RTL8922AE`) instead of rewriting it upward to `0x0200` (still capping USB `2.01+` to `0x0200`).
  - Community-verified on ASUS Realtek RTL8922AE (`13D3:3617`) + AirPods Pro 3.
- **Added Apple `RemoteHID (0x00000800)` Protocol Support for AirPods 3 / H1-Chip AirPods (Experimental)**:
  - Raised L2CAP `preferred_mtu` and named-pipe receive buffer to iOS-native `2582` bytes so full `RemoteHID` `DeviceConnect` descriptors (e.g., 833-byte `devmotion6`) arrive without truncation.
  - Added automatic `DeviceConnect` discovery of `devmotion6`, `HostConnect` fallback, `SetReport` interval start/live-rate-change/stop commands, 58-byte `InputReport` IMU block decoding (with or without `u64` timestamps), and strict server-side `aap::allowed_request` whitelisting.
- **Upgraded Ready-State Redacted Diagnostics**:
  - `WinUSB radio:` now logs physical USB class/subclass/protocol and full interface topology (`cls=... ifaces=phys->exp [...]`).
  - Startup and runtime failed URBs (`URB ep=... setup=... op=... status=... win32=...`) plus redacted HCI version/error events (`HCI_VER`, `HCI_ERR`, `HCI_STAT`, `HCI_CONN`) are flushed directly to `radio-service.log` when the adapter becomes ready and during operation.

## 0.3.5 — Composite `&MI_00` WinUSB Interface Fix, OEM MediaTek Support, Legacy BIOS Fix & Update Check (2026-12-13)

- **Fixed WinUSB Interface Discovery on Clean Systems With Composite (`&MI_00`) Bluetooth Adapters**:
  - Root-caused `winusb_if=missing usb_dev_if=missing` on composite Bluetooth USB nodes (such as MediaTek MT7921/MT7922/MT7925, AzureWave/IMC `13D3:*`, and composite Realtek controllers) on clean Windows installations: Microsoft's inbox `winusb.inf` has an empty `[WINUSB.NT.HW]` section and `usbccgp.sys` does not publish `GUID_DEVINTERFACE_USB_DEVICE` on `&MI_00` child PDOs.
  - `PodMotionRadioSetup.exe` now registers PodMotion's dedicated `DeviceInterfaceGUIDs` entry (`{6A2F9B41-4C7E-48D3-9A56-1E8C3F20B7D4}`) under `Device Parameters` before binding `winusb.inf` (and before port resets), preserves any pre-existing third-party GUIDs, and cleanly removes PodMotion's entry when restoring OEM Bluetooth.
  - `PodMotionRadioService.exe` now discovers WinUSB interfaces in priority order (`pm_if -> winusb_if -> usb_dev_if`) and logs all three states in redacted diagnostics.
- **Expanded OEM MediaTek Recognition & Dynamic HCI `0x0046` Fallback**:
  - Added verified IMC Networks / AzureWave (`0x13D3`, including `0x3563` MT7921 and MT7922/MT7925 modules) and Lite-On (`0x04CA`) MediaTek Bluetooth PIDs in `src/adapter_quirks.hpp`.
  - Added runtime fallback in `PodMotionRadio.exe` observing `HCI_Read_Local_Version_Information (0x1001)` for Bluetooth SIG Company ID `0x0046` (MediaTek) so any OEM-rebranded MediaTek adapter automatically receives `HCI 0xFC38` selective-suspend protection.
- **Fixed Legacy BIOS / Secure Boot Off Installation Error (`0xC0000002`)**:
  - Updated `Setup-PodMotionRadio.ps1` (`Confirm-BootPolicy`) so `Confirm-SecureBootUEFI` throwing `0xC0000002` on Legacy BIOS (MBR) systems or reporting Secure Boot off logs a non-blocking note instead of aborting installation, while continuing to strictly require `testsigning=No`, `nointegritychecks=No`, and enforced Windows kernel code integrity.
- **Added Optional On-Demand Update Check in Preferences**:
  - Added a manual **Updates / 检查更新** button in **Preferences** (zero background network traffic; uses Windows `WinHTTP` with system proxy support and strict TLS to compare against GitHub Releases and opens the pinned official release page in the default browser).

## 0.3.4 — Windows 10 Support, OEM Recovery Hardening & Z-Axis 6-DOF Lean Presets (2026-12-12)

- **Windows 10 x64 (2004 / 22H2+, Build 19041+) Support**:
  - Lowered the installer minimum version from `10.0.22000` to `10.0.19041` (matching `usbip-win2 0.9.8.1` and `app.manifest` requirements; community-tested on Windows 10, hardware-verified on Windows 11).
  - Updated redacted diagnostics (`Copy Diagnostics`) to accurately distinguish `Windows 10 x64` vs. `Windows 11 x64` by OS build number and report the active 6-DOF lean mode (`lean=off|pitch|latch|hybrid`).
- **Fixed OEM Bluetooth Recovery After Windows Update Driver Upgrades (`oem-inf-mismatch`)**:
  - Added strict native Windows Bluetooth driver verification (`ClassGuid == Bluetooth`, `Service == BTHUSB`, `oem*.inf` or `bth.inf`, rejecting `winusb.inf`) in `PodMotionRadioService.exe` and `Setup-PodMotionRadio.ps1`.
  - Prevents rollback and `EmergencyRestore` / `Uninstall` from falsely failing with `oem-inf-mismatch` when Windows Update upgrades the OEM Bluetooth package (e.g., `oem218.inf` -> `oem287.inf`).
- **Z-Axis 6-DOF Cockpit Lean Presets (Default Off) & JSON `pos_cm` Telemetry**:
  - Added a 4-mode Z-axis lean selector (**Off / Pitch / Latch / Hybrid**) in **Preferences** (default **Off**, zero change to 3-DOF users): unilateral look-down pitch lean, bi-stable forward/back pulse latch with yaw/roll turn gating and braking-lobe cooldown, and hybrid pitch + latch boost, with duplicate `ts1` frame rejection and smooth mode transitions.
  - Added backward-compatible `"pos_cm":{"x":...,"y":...,"z":...}` to JSON UDP telemetry (`127.0.0.1:4243`) and `PodMotionProbe.exe imu-csv` capture support.

## 0.3.3 — BSOD Hotfix (`0x4E/0x9A`), Active-Audio Pose Decoding & Relay Latency Fix (2026-12-09)

- **Mitigated `PFN_LIST_CORRUPT` (`0x4E`, param 1 `0x9A`) Kernel Crash Under Concurrent Audio + Head-Tracking Load**:
  - Root-caused `usbip2_ude.sys 0.9.8.1` default `--receive-mode zero-copy` (`drivers/ude/wsk_receive_irp.cpp`, upstream `vadimgrn/usbip-win2#209`) completing IN URBs via `WdfDpcEnqueue` before calling `ctx.mdl_buf.reset()` (`MmUnlockPages`) on the next loop iteration, allowing `BTHport.sys` to free the URB `TransferBuffer` pool page while its MDL lock was still held.
  - Switched `PodMotionRadioService.exe` (`usbip.exe attach`) to **`--receive-mode low-latency`**, routing loopback receive traffic through `usbip2_ude.sys`'s `WskReceiveEvent` + `NonPagedPoolNx` ring-buffer path (`wsk_receive_events.cpp`) and eliminating per-URB `MmProbeAndLockPages` on IN transfers while keeping the upstream Microsoft WHLK-signed `usbip-win2 0.9.8.1` driver unchanged.
- **Fixed Pose Stream Loss During Active A2DP Audio Playback (Compact `SensorDataWX` `field 3`)**:
  - Added compact top-level `field 3` (`uint16_le service ID + 58..128-byte IMU block`) decoding in `src/motion.hpp` alongside standard nested `field 7` reports, fixing zero-pose decoding when AirPods Pro 3 (`PID 0x2027`) switches to compact framing during active stereo audio playback.
- **USB/IP Loopback `TCP_NODELAY` & Stable Sensor Rate Readout**:
  - Enabled `TCP_NODELAY` on the `PodMotionRadio.exe` loopback USB/IP socket to match `usbip2_ude.sys`'s `WSK_FLAG_NODELAY` and prevent delayed-ACK stalls on small HCI/ACL completions.
  - Switched displayed stream rate calculation in `src/tracker.cpp` from a 250 ms UDP packet window to a 1-second sliding window of decoded sensor frames (while continuing to emit only the newest frame per batched AAP packet over UDP).

## 0.3.2 — Intel AX201 & AirPods 5 Support, 60 Hz Balanced Tier & Adapter Compatibility (2026-12-08)

- **Intel AX201 (`USB\VID_8087&PID_0026`) Verified & Broad Single-Node Bluetooth Adapter Support**:
  - Added dual-GUID WinUSB discovery (`{dee824ef-729b-4a0e-9c14-b7117d33a817}` composite + `GUID_DEVINTERFACE_USB_DEVICE` `{a5dcbf10-6530-11d2-901f-00c04fb951ed}` for single-node USB controllers) guarded by strict PnP `DN_STARTED`, `!DN_NEED_RESTART`, `problem == 0`, `winusb.inf`, `Service=WINUSB`, and non-USB/IP ancestry checks, unlocking Intel (`AX200/AX201/AX210/AX211/BE200`), single-function Realtek, and standalone USB Bluetooth dongles (including online WinUSB activation without reboot).
  - Fixed `WinUsb_QueryDeviceInformation(DEVICE_SPEED)` mapping (`0..2 -> USB_SPEED_FULL (2)`, `3+ -> USB_SPEED_HIGH (3)`) so Full-Speed 12 Mbps Bluetooth controllers no longer fail `usbhub3` enumeration as Low-Speed devices.
  - Preserved complete Bluetooth SCO `Interface 1` alternate-setting tables (supporting both 0-endpoint and standard 2 zero-bandwidth isochronous-endpoint `Alt 0` plus `Alt 1..N` normalized 7-byte USB 2.0 descriptors, with remote wakeup cleared) so `BTHUSB.SYS` + `ibtusb.sys` start cleanly while runtime SCO stays idle at `Alt 0`.
  - Added Intel bootloader startup protection (leaving pre-attach HCI reset to Windows Bluetooth, deferring startup port cycling until the second failure, verifying `0xFC09` bulk firmware passthrough), Windows inbox `bth.inf` backup/recovery support, and runtime descriptor-based MediaTek composite detection.
- **AirPods 5 (`PID 0x2030`) Verified (`SensorDataWX` Service `15`)**:
  - Verified end-to-end on Apple AirPods 5 (`PID 0x2030`) over Intel AX201 (`8087:0026`) at ~50 Hz alongside stereo A2DP audio and battery notifications.
  - Extended automatic AAP `SensorDataWX` service probing and per-headset MAC caching to **`16 -> 15 -> 14 -> 6`**, and added privacy-redacted `PodMotionProbe.exe inspect` and `scan` subcommands.
- **60 Hz Balanced Tier, UDP Freshness & Richer Redacted Diagnostics**:
  - Replaced the binary 50/100 Hz toggle with a 3-way **`50 Hz / 60 Hz / 100 Hz`** (`20,000 / 16,667 / 10,000 μs`) refresh selector in **Preferences** and deduplicated multi-frame AAP packets to emit only the newest orientation frame over UDP (reducing OpenTrack `Accela` micro-burst jitter).
  - Fixed live pose preview and countdown updates during 4-step pitch calibration, isolated local UDP `sendto` errors from Bluetooth drops, added automatic fallback for corrupted `sensor-axes.txt`, cleared stale `reboot-required.flag` on OEM restore, and embedded redacted `radio-service.log` tail + USB/HCI startup trace into one-click **Copy Diagnostics**.

## 0.3.1 — Live 100 Hz High Refresh Mode, AirPods 4 (ANC) Verification & Flight-Sim FAQ (2026-12-04)

- **Live 50 Hz / 100 Hz High Refresh Toggle**: Added a **100 Hz High Refresh (`100 Hz 高刷新率`)** toggle in **Preferences** (persisted atomically in `podmotion.ini`, default `50 Hz`) that dynamically switches the AAP `SensorDataWX` request interval between `20,000 μs` (50 Hz) and `10,000 μs` (100 Hz) on the active stream without reconnecting Bluetooth.
- **AirPods 4 (ANC, `A3057`) Promoted to Hardware-Verified**: End-to-end verified on AAP service `16` at both `50.0 Hz` and native **`99.5 Hz`** (`9.9 ms` median frame interval, `15.0 ms` P95, non-batched single-frame packets with half-step onboard IMU timestamps).
- **DCS / Flight-Sim Accuracy FAQ**: Added an objective comparison table and guidance in `docs/FAQ.md` and `docs/zh-CN/FAQ.md` detailing PodMotion's Q15 angular resolution, 3-DOF vs. 6-DOF trade-offs, 50/100 Hz refresh rate, and yaw-drift mitigation compared with TrackIR 5, IR clips, and webcam AI trackers.

## 0.3.0 — PodMotion Spatial Motion Hub, Multi-Protocol UDP Telemetry & Precision D2D Client (2026-12-02)

- **PodMotion Full-Stack Release**: Ships the `PodMotion.exe` desktop client, `PodMotionProbe.exe` CLI utility, `PodMotionRadio` Windows service, and bilingual `PodMotion-Setup-x64.exe` graphical installer with seamless in-place upgrades and transactional INI configuration persistence.
- **Zero-Allocation Multi-Protocol UDP Telemetry Engine**: Added `src/udp_telemetry.hpp` supporting runtime switching between **OpenTrack `double[6]` binary** (`127.0.0.1:4242`), **UTF-8 JSON sensor stream** (`127.0.0.1:4243`, including sequence, timestamp, calibrated Euler angles, relative quaternion, raw quaternion, AAP service ID, and battery levels), and **simultaneous dual-stream output** on custom ports. OpenTrack profile export (`Write Profile`) updates `PodMotion Head Tracking.ini` non-destructively without overwriting unrelated user profiles.
- **Direct2D + DirectWrite Precision Desktop Client**: Compact `540 × 440` DIP `PerMonitorV2` vector UI featuring **instant English / Simplified Chinese switching**, neutral **Zinc Dark / Paper Light / System** themes, orthographic wireframe gimbal reticle, **4-dot sequential quick pitch calibration (`Level → Up → Down → Center`, ~8 seconds with live pre-calibration pose preview)**, global keyboard + HID joystick/gamepad/HOTAS recenter hotkeys (tap-to-recenter & hold-to-center), one-click Python UDP listener snippet, and redacted diagnostic export.
- **Live Backend Status Contract & Fast Boot Enumeration**: Added PID-bound `runtime-status.ini` state synchronization, deferred named-pipe readiness until virtual USB configuration, fast post-reboot `usbip2_ude` enumeration recovery, startup zero-quaternion jump filtering, automatic USB Bluetooth controller discovery in Setup, and one-click OEM driver recovery (`PodMotionRestore.exe`).

## 0.2.0 — Signed User-Mode Relay Architecture, IPC Hardening & MediaTek Sleep Fix (2026-11-29)

- **Zero Unsigned Kernel Drivers**: Standardized exclusively on inbox Microsoft-signed `WinUSB` (`winusb.inf`) + Microsoft WHLK-signed `usbip-win2 0.9.8.1` with Secure Boot `ON` and TestSigning `OFF`.
- **Named-Pipe Impersonation Defense & AAP Uplink Whitelist**: Client opens `\\.\pipe\PodMotion.Radio.Aap` with `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` and verifies `SYSTEM` / `Administrators` pipe ownership; server enforces strict `aap::allowed_request` packet filtering and `PID 4` kernel-only loopback USB/IP attachment.
- **Event-Driven USB Relay & MediaTek `0xFC38` Guard**: Eliminated polling jitter with persistent overlapped reads, disabled WinUSB selective suspend, and intercepted vendor sleep command `HCI 0xFC38` on MediaTek controllers to prevent idle USB disconnects.
