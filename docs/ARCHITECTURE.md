# System Architecture & Security Boundaries

**English** | [简体中文](ARCHITECTURE.zh-CN.md) · [Back to README](../README.md)

---

Outside Apple operating systems, AirPods stream `SensorDataWX` spatial orientation quaternions and battery notifications over Bluetooth Classic L2CAP `PSM 0x1001` (Apple Accessory Protocol / AAP). On Windows 11, the native Bluetooth stack claims Classic HCI controllers exclusively and does not expose user-mode sockets for custom vendor L2CAP PSMs on paired audio devices.

To deliver simultaneous Windows A2DP stereo audio and ~50 Hz 3-DOF telemetry **with Secure Boot ON, TestSigning OFF, and zero custom unsigned kernel drivers**, PodMotion uses a **WinUSB + WHLK-signed `usbip-win2` + user-mode HCI/ACL multiplexer** architecture.

---

## 1. Data Flow & Component Responsibilities

```text
AirPods (Classic Bluetooth: A2DP Stereo Audio + AAP L2CAP 0x1001)
   │
   ▼ Physical USB Endpoints (Control / Event Interrupt IN / ACL Bulk IN & OUT)
[winusb.sys] ── Microsoft Inbox Signed Driver
   │
   ▼ WinUSB User-Mode Handle
[PodMotionRadio.exe] (Supervised by PodMotionRadioService.exe as SYSTEM)
   ├─► Standard HCI/ACL Traffic ──► Loopback TCP 127.0.0.1 (PID=4 Kernel Only)
   │                                    │
   │                                    ▼
   │                             [usbip2_ude.sys] (WHLK Microsoft-Signed Driver)
   │                                    │
   │                                    ▼
   │                             Windows Native Bluetooth & Audio Stack (A2DP Stereo)
   │
   └─► Private L2CAP 0x1001 ────► Local Named Pipe \\.\pipe\PodMotion.Radio.Aap
                                        │
                                        ▼
                                 [PodMotion.exe / PodMotionProbe.exe] (Standard User)
                                        │ Decode -> Gravity Recenter -> Drift & Pitch Cal
                                        ├─► UDP 127.0.0.1:4242 (48B double[6]) ──► [Optional OpenTrack / Games]
                                        └─► UDP 127.0.0.1:4243 (UTF-8 JSON)    ──► [Python / Unity / DAW / VTuber]
```

---

## 2. Privilege Boundaries & Local IPC Contracts

| Interface / Boundary | Owner | Access Control & Hardening |
| --- | --- | --- |
| `%ProgramFiles%\PodMotion Backend` | `PodMotionRadioService.exe` (`SYSTEM`) | Setup rejects `ReparsePoint` symlinks/junctions, locks directory ACLs to `SYSTEM` and `Administrators`, writes PID-bound `runtime-status.ini` atomically, and verifies SHA-256 digests of backed-up OEM `.inf` and `usbip-win2` binaries before install or rollback. |
| `127.0.0.1:<ephemeral>` (USB/IP) | `PodMotionRadio.exe` | Binds loopback with `SO_EXCLUSIVEADDRUSE`, verifies via `GetExtendedTcpTable` that the peer socket belongs to `PID 4` (Windows `System` kernel process), and closes the listening socket immediately after import handshake. |
| `\\.\pipe\PodMotion.Radio.Aap` | `PodMotionRadio.exe` | Created only after virtual USB configuration (`SET_CONFIGURATION` / first HCI command) with `FILE_FLAG_FIRST_PIPE_INSTANCE` and `PIPE_REJECT_REMOTE_CLIENTS`; SDDL restricts access to `SYSTEM`, `Administrators`, and local interactive users (`IU`). Clients open with `SECURITY_IDENTIFICATION`, verify server owner SID, and server filters uplink writes via `aap::allowed_request`. |
| `127.0.0.1:<port>` (UDP Telemetry) | Local UDP Consumers | Zero-heap-allocation encoder emitting 48-byte little-endian `double[6]` (default `:4242`), single-line UTF-8 JSON (default `:4243`), or both simultaneously. |
