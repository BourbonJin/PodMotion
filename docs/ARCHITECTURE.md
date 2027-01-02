# System Architecture & Security Boundaries

[Back to README](../README.md) · [简体中文主页](zh-CN/README.md)

---

Outside Apple operating systems, AirPods stream inertial orientation quaternions (`SensorDataWX` on H2 chips and `RemoteHID 0x0800` on H1 chips) and battery notifications over Bluetooth Classic L2CAP `PSM 0x1001` (Apple Accessory Protocol / AAP). On Windows 10/11, the native Bluetooth stack claims Classic HCI controllers exclusively and does not expose user-mode sockets for custom vendor L2CAP PSMs on paired audio devices.

To deliver simultaneous Windows A2DP stereo audio and 50 / 60 / 100 Hz 3-DOF telemetry (plus optional Z-axis cockpit lean) **with TestSigning OFF, Secure Boot compatibility, and zero custom unsigned kernel drivers**, PodMotion uses a **WinUSB + WHLK-signed `usbip-win2 0.9.8.1` (`--receive-mode low-latency`) + user-mode HCI/ACL multiplexer** architecture.

---

## 1. Data Flow & Component Responsibilities

```text
AirPods (Classic Bluetooth: A2DP Stereo Audio + AAP L2CAP 0x1001: SensorDataWX / RemoteHID)
   │
   ▼ Physical USB Endpoints (Control / Event Interrupt IN / ACL Bulk IN & OUT)
[winusb.sys] ── Microsoft Inbox Signed Driver (+ PodMotion DeviceInterfaceGUIDs on &MI_00)
   │
   ▼ WinUSB User-Mode Handle
[PodMotionRadio.exe] (Supervised by PodMotionRadioService.exe as SYSTEM)
   ├─► Standard HCI/ACL Traffic ──► Loopback TCP 127.0.0.1 (TCP_NODELAY, PID=4 Kernel Only)
   │                                    │
   │                                    ▼
   │                             [usbip2_ude.sys] (WHLK Microsoft-Signed, low-latency mode)
   │                                    │
   │                                    ▼
   │                             Windows Native Bluetooth & Audio Stack (A2DP Stereo)
   │
   └─► Private L2CAP 0x1001 ────► Local Named Pipe \\.\pipe\PodMotion.Radio.Aap (2582B MTU)
                                        │
                                        ▼
                                 [PodMotion.exe / PodMotionProbe.exe] (Standard User)
                                        │ Decode subframes -> Select source -> Verify rate
                                        │ Continuity -> Equator De-Jitter -> Hann-WLS Drift & Pitch Cal -> Optional Z Lean
                                        ├─► UDP 127.0.0.1:4242 (48B double[6]) ──► [Optional OpenTrack / Games]
                                        └─► UDP 127.0.0.1:4243 (UTF-8 JSON)    ──► [Python / Unity / DAW / VTuber]
```

---

## 2. Privilege Boundaries & Local IPC Contracts

| Interface / Boundary | Owner | Access Control & Hardening |
| --- | --- | --- |
| `%ProgramFiles%\PodMotion Backend` | `PodMotionRadioService.exe` (`SYSTEM`) | Setup rejects `ReparsePoint` symlinks/junctions, locks directory ACLs to `SYSTEM` and `Administrators`, verifies `C:\Windows\INF\oem*.inf` availability, writes PID-bound `runtime-status.ini` atomically, and verifies SHA-256 digests of backed-up OEM `.inf` and `usbip-win2` binaries before install or rollback. |
| `127.0.0.1:<ephemeral>` (USB/IP) | `PodMotionRadio.exe` | Binds loopback with `SO_EXCLUSIVEADDRUSE` and `TCP_NODELAY`, verifies via `GetExtendedTcpTable` that the peer socket belongs to `PID 4` (Windows `System` kernel process), attaches via `--receive-mode low-latency`, and closes the listening socket immediately after import handshake. |
| `\\.\pipe\PodMotion.Radio.Aap` | `PodMotionRadio.exe` | Created only after virtual USB configuration (`SET_CONFIGURATION` / first HCI command) with `FILE_FLAG_FIRST_PIPE_INSTANCE` and `PIPE_REJECT_REMOTE_CLIENTS`; SDDL restricts access to `SYSTEM`, `Administrators`, and local interactive users (`IU`). Clients open with `SECURITY_IDENTIFICATION`, verify server owner SID, and server filters uplink writes via `aap::allowed_request`. |
| `127.0.0.1:<port>` (UDP Telemetry) | Local UDP Consumers | Zero-heap-allocation encoder emitting 48-byte little-endian `double[6]` (default `:4242`), single-line UTF-8 JSON with `"pos_cm"` (default `:4243`), or both simultaneously over nonblocking UDP. |
| On-Demand Update Check (Optional) | `PodMotion.exe` | Zero background internet requests. Only when the user clicks **Updates** in **Preferences** does `src/update_check.cpp` send a single WinHTTP TLS `GET` to GitHub Releases (`api.github.com/repos/BourbonJin/PodMotion/releases/latest`) with no device identifiers. |

## 3. USB transfers, ACL ownership and signaling

The relay runs separate control, event IN, bulk IN and bulk OUT lanes. A cancellation callback signals the issuing worker’s event. Overlapped operations are reaped before their buffers are released. Windows and private ACL writes share a writer lock. A Windows transfer that conflicts with a private continuation waits outside that lock, so completion events can release credits. Controller Reset is serialized with submission. A short physical write or a control queue fault ends the relay session. The private disconnect deadline is six seconds.

For Classic signaling (CID `0x0001`), each direction keeps at most 32 partial PDUs, one per handle. Each PDU is limited to 4,096 bytes including the L2CAP header, 256 ACL fragments and two seconds from its start. The next ACL input reclaims expired storage. An invalid or expired inbound signal loses its payload and its tails stay hidden until a new start. A new start replaces the partial message. Disconnect clears the handle and Reset clears the mux.

- **Controller to Windows.** Check all command boundaries before handing a compound message to the private channel. Strip claimed commands and rewrite the L2CAP length. Drain remaining ACL data in order before another physical read. Each completion fits the current USB/IP request (at most 64 KiB), including four bytes per HCI header. The first fragment carries the full L2CAP header. Subsequent fragments use PB=1. A request too small for the required headers can complete empty while the reply stays queued.
- **Windows to controller.** Observe complete signaling commands to track allocated and released Windows CIDs. Physical Windows frames and completion accounting retain their original packet boundaries. Private allocation waits for an in-progress Windows signal on the same handle.
- **Scope.** Input consists of complete HCI frames, possibly several per transfer. Unframed Intel bootloader transfers pass through unchanged. Splitting a single HCI frame across physical USB reads is outside this reassembler.

The named pipe serves one local client at a time. Each direction has a per-pass work limit. Disconnect allows a cancellable 250 ms final read. Only the isolated fixture builds with `PODMOTION_TEST_RELAY`. The six packaged programs are scanned for both narrow and UTF-16LE test override strings.

## 4. Sensor source, rate and reference

The tracking worker owns the subscription, interval writes and stop command. SensorDataWX tries the cached valid service first, otherwise 16, 15, 14 and 6. RemoteHID reports carry a device ID and side in addition to the internal service marker 128. Discovery alone cannot displace locked input. After more than 1.5 s without the original source, a consistent alternative observed for at least 300 ms with no gap over 250 ms can take over. The worker stops the old subscription and starts the new one with the requested interval.

`requested_interval_us` is the selected target. `sent_interval_us` advances after a successful pipe write. `observed_interval_us` uses the median valid unsigned `ts1` delta at 3,913,250 ticks/s, or decoded subframe counts when the clock is all zero. Each one-second window requires at least 25 intervals. A gap over 250 ms breaks the evidence. After a 300 ms transition, two consecutive windows at 18.5–21.5 ms trigger one retry for a 10,000 or 16,667 µs request. Two further slow windows after the retry display a session warning. The retry keeps the generation, a new source or target starts fresh, and the saved preference is unchanged.

A jump over 45° must settle within 3° of a candidate for 160 ms, with gaps at most 100 ms. A confirmed jump or source migration clears the reference, equator filter, yaw estimate and lean state before processing the new pose. The client asks the wearer to look straight ahead and waits for one second of stability. Brief interruptions with unchanged input retain the reference. Only the latest accepted pose per AAP packet is sent over nonblocking UDP.

## 5. Startup, upgrade and OEM recovery

The Windows service name is `PodMotionRadio`. The installer writes the `Installing` journal and `installing.flag`, registers automatic startup and only then requests online activation. A subsequent ordinary service start with this marker latches takeover off and attempts OEM restoration. The successful installer commits `Installed` before removing the marker. A healthy in-place update uses service control 128 to keep the adapter bound.

A virtual adapter must stay healthy for 2.5 s to publish `ready`. Brief loss publishes `enumerating` and a fresh stable interval republishes `ready`. Three counted takeover failures latch rollback. Sleep and physical adapter absence have separate recovery paths.

An OEM restart request retains `oem-reboot-required.flag`. PowerShell records `RestoringPendingReboot` and returns 3010 to its caller. A same-boot or unverifiable restart blocks upgrade (17). After a confirmed boot, a valid recoverable installation selects recovery (16). Setup rechecks the original driver and PnP health before removing the service, restoring coexistence settings or pruning backups. Emergency recovery leaves takeover disabled until cleanup or reinstallation.
