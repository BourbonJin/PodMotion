<img src="docs/assets/logo.svg" alt="PodMotion Logo" width="76" align="left" />

# PodMotion

**Real-Time Spatial Motion Sensor & Multi-Protocol UDP Telemetry Hub for AirPods on Windows 10 / 11 x64**

<br clear="left" />

[![Build and Test](https://github.com/BourbonJin/PodMotion/actions/workflows/ci.yml/badge.svg)](https://github.com/BourbonJin/PodMotion/actions/workflows/ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/BourbonJin/PodMotion?label=release)](https://github.com/BourbonJin/PodMotion/releases/latest)
[![Platform](https://img.shields.io/badge/platform-Windows%2010%20%2F%2011%20x64-0B0B0D)](https://github.com/BourbonJin/PodMotion/releases/latest)
[![Kernel Security](https://img.shields.io/badge/TestSigning-OFF%20%7C%20Signed%20Drivers%20Only-10B981)](#security--driver-model)
[![License: GPL-3.0-only](https://img.shields.io/badge/license-GPL--3.0--only-blue.svg)](LICENSE)

**English** | [简体中文](docs/zh-CN/README.md) · [FAQ](docs/FAQ.md) · [Hardware Compatibility](docs/ADAPTERS.md) · [Architecture](docs/ARCHITECTURE.md) · [Releases](https://github.com/BourbonJin/PodMotion/releases)

---

**PodMotion** turns a pair of Apple AirPods connected directly to a Windows 10 (2004+) / Windows 11 x64 PC into a **50 / 60 / 100 Hz 3-DOF spatial orientation sensor** (with optional Z-axis cockpit lean presets), while **simultaneously maintaining normal Windows stereo audio playback**. It decodes real-time head/device motion (`SensorDataWX` & H1 `RemoteHID 0x0800` over Bluetooth Classic L2CAP `PSM 0x1001` / Apple Accessory Protocol) and battery telemetry, streaming gravity-aligned Euler angles (`Yaw / Pitch / Roll`), optional Z-axis lean (`pos_cm`), calibrated relative quaternions, and raw sensor quaternions over localhost UDP.

- **Zero External Relay Devices**: Runs natively on a single Windows 10/11 PC — no iPhone, iPad, or Mac network bridge required.
- **Zero Unsigned Kernel Drivers (`TestSigning OFF`, Secure Boot Compatible)**: Physical USB Bluetooth interfaces bind exclusively to inbox Microsoft-signed `WinUSB` (`winusb.inf`), and virtual radio attachment uses Microsoft WHLK-signed open-source [`usbip-win2 0.9.8.1`](https://github.com/vadimgrn/usbip-win2) (`--receive-mode low-latency`) verified against pinned SHA-256 digests and Authenticode signatures.
- **Precision Drift Suppression & Built-In OpenTrack S-Curve**: Includes quaternion equator de-jitter (`w ~ 0`), `12.0 s` Hann-windowed WLS gyroscope bias estimation clocked by AirPods' hardware `ts1` crystal, breathing-tolerant straight-ahead self-healing, and a flight-tested progressive S-curve OpenTrack profile.
- **Dual UDP Protocols & Optional OpenTrack Bridge**: Stream 48-byte little-endian `double[6]` binary packets (`127.0.0.1:4242`), structured UTF-8 JSON datagrams (`127.0.0.1:4243`), or both simultaneously. OpenTrack is completely optional and only needed when translating UDP pose into TrackIR / FreeTrack for games.
- **Bilingual Installer & Transparent Background Service**: `PodMotion-Setup-x64.exe` (English & Simplified Chinese) automatically selects a single detected USB Bluetooth controller and shows a chooser when several are available. Once installed, closing `PodMotion.exe` (`×`) leaves normal Windows Bluetooth working transparently without needing to restore drivers.

---

## Use Cases

1. **PC Flight, Racing & Sim Head Tracking (700+ TrackIR / FreeTrack Titles)**: Microsoft Flight Simulator 2020/2024, Euro Truck Simulator 2, DCS World, Star Citizen, Elite Dangerous, War Thunder, Arma Reforger / Arma 3, Assetto Corsa, and more via OpenTrack.
2. **Spatial Audio & Binaural DAW Monitoring**: Low-latency head-rotation telemetry for Reaper, Cubase, Nuendo, Waves Nx, DearVR, and custom binaural renderers.
3. **VTuber Motion Capture, Accessibility & Creative Hardware**: Subscribe directly to `127.0.0.1:4243` JSON telemetry from Python, Node.js, Rust, C#, Unity, Unreal Engine, TouchDesigner, or VTube Studio plugins in ~10 lines of standard-library code.

---

## Hardware Compatibility Status (`v0.3.9`)

PodMotion separates hardware support into **Verified** (hardware-tested end-to-end) and **Experimental** (supported by the standard HCI transport engine, actively collecting community reports):

| Component | Tier | Hardware / Models | Notes |
| --- | --- | --- | --- |
| **USB Bluetooth Controller** | **Verified** | MediaTek Composite (`0489:E111&MI_00`, AzureWave MT7921 `13D3:3563&MI_00`), Intel AX201 (`8087:0026`), Realtek RTL8922AE Wi-Fi 7 (`13D3:3617`) | End-to-end verified (online WinUSB activation, cold-boot startup, `50 / 60 / 100 Hz` AAP pose + A2DP stereo, automatic `&MI_00` `DeviceInterfaceGUIDs` registration, MediaTek `0xFC38` sleep guard, Intel/Realtek full SCO descriptor export & driver-managed startup, hot-update, OEM restore). |
| **USB Bluetooth Controller** | **Experimental** | Other Intel (`8087:*`, incl. AX200/AX210/AX211/BE200), Realtek (`0BDA:*`), MediaTek (`0E8D:*`, `04CA:*`, `13D3:*`), CSR/Broadcom/Qualcomm (`Class E0 / SubClass 01 / Prot 01`) | Supports both composite `&MI_xx` and single-node USB controllers, dynamic Bluetooth SIG `0x0046` MediaTek fallback, Windows inbox `bth.inf` recovery, and Windows 10 (2004+) / Windows 11 x64. Keep a wired mouse/keyboard handy during initial setup. |
| **AirPods / Headsets** | **Verified** | AirPods 5 (`PID 0x2030`), AirPods Pro 3 (`PID 0x2027`), AirPods 4 (ANC, `A3057`) | AirPods 5 uses `SensorDataWX` service `15`; AirPods Pro 3 (incl. compact active-audio `field 3` framing) and AirPods 4 (ANC) use service `16` (AirPods 4 ANC verified at `50.0 Hz`, `~66.7 Hz` in `60 Hz` tier, and `99.5 Hz` in `100 Hz` mode). |
| **AirPods / Headsets** | **Experimental** | AirPods 3rd Gen / AirPods Pro 1st Gen / AirPods Max (`RemoteHID 0x0800`), AirPods Pro 2nd Gen, AirPods 4th Gen non-ANC, Beats Fit Pro | Automatic AAP `SensorDataWX` service fallback (`16 -> 15 -> 14 -> 6`) cached per device MAC, plus Apple `RemoteHID (0x0800)` `devmotion6` discovery (`2582`-byte L2CAP MTU) for H1-chip AirPods. |

Tested another USB Bluetooth adapter or AirPods model? Submit a redacted report via the [Hardware Compatibility Issue Template](https://github.com/BourbonJin/PodMotion/issues/new?template=adapter-report.yml) — see [docs/ADAPTERS.md](docs/ADAPTERS.md).

---

## Quick Start

### 1. Install with the Graphical Wizard (Recommended)

1. Download **`PodMotion-Setup-x64.exe`** from [Releases](https://github.com/BourbonJin/PodMotion/releases/latest) (verify checksums against `PodMotion-SHA256SUMS.txt` if desired).
2. Run the installer (English & Simplified Chinese). If it finds several USB Bluetooth controllers, choose the one to use. If none are detected, check Windows Bluetooth and click **Scan again**.
   - *Upgrading from an earlier install?* The wizard automatically preserves your saved axis calibration and hot-updates the backend service in place.
3. Launch **`PodMotion.exe`** (Direct2D precision UI with **English / Simplified Chinese** instant switching, **Zinc Dark / Paper Light / System** themes; minimize `-` hides to the system tray, while close `×` stops sampling and exits cleanly by default).
4. Put on your paired AirPods and click **Start Sampling (`开始采样`)** to view live 3-axis orientation and begin UDP streaming. After a successful session, PodMotion remembers the headset and can automatically start when it reconnects.
5. **Recenter, Refresh Rate, Calibration & Optional Z-Axis Lean**:
   - Trigger instant recenter from the UI, a custom **global keyboard hotkey** (default `Ctrl+Shift+F11`), or any **HID joystick / gamepad / HOTAS / racing wheel button** (supports both tap-to-recenter and **hold-to-center**), with an optional subtle stereo chime.
   - Run the **4-Step Quick Pitch Calibration (`俯仰校准`, ~8 seconds: `Level → Up → Down → Center`)** once with live pose preview to eliminate cross-axis coupling caused by natural ear-canal wearing angle.
   - In **Preferences (`偏好`)**, optionally switch refresh rate live (**`50 / 60 / 100 Hz`**, default `50 Hz`), enable optional **Z-Axis Cockpit Lean (`Off / Pitch / Latch / Hybrid`**, default `Off`), or run an on-demand **Updates (`检查更新`)** check.
6. **(Optional) OpenTrack Game Head Tracking**:
   - In PodMotion's **Output (`输出`)** tab, select **Binary** or **Dual** mode and click **Write Profile (`写入配置`)** (writes a flight-tested progressive S-curve profile with Accela tuning and unbinds OpenTrack's joystick center button to avoid double-recenter conflicts; preserves your existing custom curves on port updates).
   - Open (or restart) [OpenTrack](https://github.com/opentrack/opentrack/releases/latest), select the **`PodMotion Head Tracking`** profile, and click **Start**.
   - *Note for OpenTrack 2026.1.0*: Click **Stop** before closing the OpenTrack window when using UDP input to avoid upstream exit assertion [opentrack#2130](https://github.com/opentrack/opentrack/issues/2130).

> **Microphone & Audio Note**: Windows can enumerate the SCO interface descriptors, but the USB relay forwards Control, HCI Event, and Bulk ACL pipes and intentionally does not forward isochronous HFP voice transfers (guaranteeing uninterrupted stereo A2DP playback and low-latency AAP sensor packets, while preventing Windows from degrading AirPods audio into mono Hands-Free Telephony mode). If a game or voice app opens the AirPods Hands-Free microphone, Windows may mute stereo output — disable **AirPods Hands-Free** under Windows Sound Recording settings and select a standalone desk, headset, or webcam microphone instead.

---

## Localhost UDP Telemetry Specification (10-Second Integration)

Switch protocols or edit ports inline on the **Output (`输出`)** tab — changes apply atomically at runtime without reconnecting Bluetooth.

### Mode A · UTF-8 JSON Telemetry Stream (Default `127.0.0.1:4243`)

The latest accepted pose per AAP packet produces a single-line UTF-8 JSON datagram (~250 bytes, zero heap allocation in the hot path; a packet can carry multiple IMU subframes). For `50`, `60`, or `100 Hz` requests, compare `requested_interval_us`, `sent_interval_us`, and `observed_interval_us` in **Copy Diagnostics** — see the [sampling and handover FAQ](docs/FAQ.md#4-calibration-yaw-drift--tracking-behavior):

```json
{"app":"PodMotion","seq":1042,"t_ms":20840,"service":16,"euler_deg":{"yaw":12.45,"pitch":0.00,"roll":0.00},"pos_cm":{"x":0.00,"y":0.00,"z":0.00},"quat_rel":[0.00000,0.00000,-0.10843,0.99410],"quat_raw":[0.14210,0.05120,-0.69100,0.70680],"battery":{"left":85,"right":85,"case":null}}
```

- `euler_deg` and `quat_rel` represent the same calibrated head pose (incorporating pitch cross-axis calibration, quaternion equator de-jitter, `12.0 s` Hann-WLS yaw-drift suppression, breathing-tolerant straight-ahead self-healing, gravity-aligned recenter, and optional roll inversion).
- `pos_cm` reports the translational offset in centimeters (`x` and `y` remain `0.00`; `z` is `0.00` when Z-Axis Lean is `Off`, or the active cockpit lean offset when `Pitch / Latch / Hybrid` is enabled).
- Quaternions are ordered `[x, y, z, w]`. `quat_rel` uses the recentered **Forward (`+X`), Left (`+Y`), Up (`+Z`)** frame with intrinsic rotation composition `Rz(-yaw) · Ry(-pitch) · Rx(roll)`.
- `quat_raw` exposes the decoded sensor orientation prior to relative recentering. `t_ms` is elapsed milliseconds in the current sampling session.

**Zero-Dependency Python Listener** (also available via one-click copy inside the client):

```python
import json, socket

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(("127.0.0.1", 4243))

while True:
    frame = json.loads(sock.recv(2048).decode("utf-8"))
    e = frame["euler_deg"]
    print(f"seq={frame['seq']} yaw={e['yaw']:+.1f} pitch={e['pitch']:+.1f} roll={e['roll']:+.1f}")
```

### Mode B · OpenTrack Binary Protocol (Default `127.0.0.1:4242`)

Each output contains 48 bytes of little-endian IEEE-754 `double[6]`. Optional forward lean controls Z, which defaults to zero.

```text
[ 0.0, 0.0, z_cm, yaw_deg, pitch_deg, roll_deg ]
```

(`z_cm` is `0.0` when Z-Axis Lean is `Off`, or the active Z-axis lean offset in centimeters when enabled.)

---

## Security & Driver Model

- **Inbox & WHLK-Signed Drivers Only**: Physical USB interfaces bind to Microsoft `winusb.inf`; virtual USB attachment uses Microsoft WHLK-signed `usbip-win2 0.9.8.1` (`--receive-mode low-latency`). TestSigning remains **OFF**, Windows kernel code integrity stays enforced, and UEFI Secure Boot stays **ON** (Legacy BIOS / MBR systems are also supported).
- **Hardened Local IPC & Zero Background Network Traffic**: The loopback USB/IP listener accepts only the Windows kernel `System` process (`PID 4`) and closes its listening socket immediately after import. The named pipe `\\.\pipe\PodMotion.Radio.Aap` rejects remote network access, enforces `aap::allowed_request` uplink packet whitelisting on the server, and verifies `SYSTEM` / `Administrators` pipe ownership on the client (`SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION`). PodMotion makes zero automatic internet requests (the optional **Updates** button in Preferences triggers a manual HTTPS check against GitHub Releases only when clicked).
- **Automatic Watchdog & One-Click OEM Recovery**:
  - Automatic startup is armed before WinUSB takeover. An interrupted first installation or three counted takeover failures trigger an OEM recovery attempt.
  - If OEM recovery requires a restart, restart Windows and repeat the action. Keep the recovery files until the adapter passes verification.
  - At any time, run **PodMotion - Restore OEM Bluetooth** (`PodMotionRestore.exe`) from the Start Menu / Desktop or uninstall `PodMotion` from Windows Installed Apps to restore your original OEM Bluetooth driver cleanly.

---

## Documentation & Building from Source

- [Frequently Asked Questions (FAQ)](docs/FAQ.md) · [常见问题解答 (中文)](docs/zh-CN/FAQ.md)
- [System Architecture](docs/ARCHITECTURE.md)
- [Bluetooth Adapters & Headsets](docs/ADAPTERS.md)
- [Hardware Acceptance & Recovery Checklist](docs/HARDWARE-ACCEPTANCE.md)
- [Build & Development Guide](docs/DEVELOPMENT.md)
- [Contributing & Compatibility Reports](CONTRIBUTING.md) · [Security Policy](SECURITY.md) · [Changelog](CHANGELOG.md) · [Third-Party Notices](THIRD-PARTY-NOTICES.txt)

---

## License, Dual-Licensing & Trademark Notice

- **Open-Source License (`GPL-3.0-only`)**: Starting from `v0.3.8`, PodMotion is licensed under the **[GNU General Public License v3.0 only (`GPL-3.0-only`)](LICENSE)** (historical tags `<= v0.3.7` remain under their original published terms). Any derivative work or distribution that copies, ports, links, or bundles PodMotion's source code, binaries, background radio service, Bluetooth USB/IP multiplexer, adapter quirk handlers, AAP / `RemoteHID` decoders, or pose and drift-compensation algorithms must be distributed in full compliance with `GPL-3.0-only`, including complete corresponding source code.
- **Independent UDP Telemetry Consumers**: Separate, independently distributed applications installed by end users that merely consume standard localhost UDP telemetry (`127.0.0.1:4242` binary or `127.0.0.1:4243` JSON — such as OpenTrack, flight/racing simulators, DAWs, or user scripts) communicate over a standard network socket as independent programs and are not subject to `GPL-3.0` copyleft obligations.
- **Commercial Dual-Licensing**: Organizations or developers wishing to embed, port, or bundle PodMotion technology or runtime components within closed-source / proprietary software, commercial audio or simulation products, or hardware driver bundles without `GPL-3.0` copyleft obligations must obtain a separate commercial license from the copyright holder ([BourbonJin](https://github.com/BourbonJin)) — see [COMMERCIAL.md](COMMERCIAL.md) for terms and inquiries.

*Apple, AirPods, AirPods Pro, AirPods Max, and Beats are trademarks of Apple Inc., registered in the U.S. and other countries. PodMotion is an independent open-source sensor utility and is not affiliated with, endorsed by, or sponsored by Apple Inc.*
