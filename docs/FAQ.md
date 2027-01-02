# PodMotion — Frequently Asked Questions (FAQ)

**English** | [简体中文](zh-CN/FAQ.md) · [Back to README](../README.md)

---

## Contents

1. [Architecture, Drivers & Security](#1-architecture-drivers--security)
2. [Hardware Compatibility (Bluetooth Adapters & AirPods)](#2-hardware-compatibility-bluetooth-adapters--airpods)
3. [Audio, Microphone & Bluetooth Peripherals](#3-audio-microphone--bluetooth-peripherals)
4. [Calibration, Yaw Drift & Tracking Behavior](#4-calibration-yaw-drift--tracking-behavior)
5. [OpenTrack & Developer UDP Integration](#5-opentrack--developer-udp-integration)
6. [Upgrades, Recovery & Troubleshooting](#6-upgrades-recovery--troubleshooting)

---

## 1. Architecture, Drivers & Security

### Do I need an iPhone, iPad, or Mac to bridge motion data?
**No.** PodMotion runs entirely on a single Windows 10 (2004 / Build 19041+) or Windows 11 x64 PC. Your AirPods pair directly to Windows Bluetooth with zero external relay apps or Wi-Fi bridges.

### Why does PodMotion rebind my USB Bluetooth controller instead of using standard Windows Bluetooth APIs?
Apple AirPods transmit real-time inertial motion (`SensorDataWX` on H2 chips and `RemoteHID 0x0800` on H1 chips) and battery notifications over **Bluetooth Classic L2CAP `PSM 0x1001`** (Apple Accessory Protocol / AAP). On Windows 10/11, the inbox Bluetooth stack (`bthport.sys`) claims Classic HCI devices exclusively and does not expose user-mode sockets for custom vendor L2CAP PSMs.

PodMotion solves this cleanly in user mode without custom kernel drivers:
1. The physical USB Bluetooth interface is bound to Microsoft's inbox **`WinUSB`** (`winusb.inf`).
2. `PodMotionRadio` attaches a virtual USB interface back to the native Windows Bluetooth stack via loopback **`usbip-win2 0.9.8.1`** (`--receive-mode low-latency`).
3. Windows continues driving normal **A2DP stereo audio** and pairing natively, while `PodMotionRadio` non-intrusively multiplexes L2CAP `PSM 0x1001` sensor frames over a hardened local named pipe (`\\.\pipe\PodMotion.Radio.Aap`).

### Do I need to disable Secure Boot or turn on Windows Test Signing?
**Never.** Always keep **TestSigning OFF** and Windows kernel code integrity enforced (and keep **Secure Boot ON** on UEFI systems; Legacy BIOS / MBR systems are also supported since `v0.3.5`):
- The physical USB controller uses Microsoft's inbox `winusb.sys` shipped inside Windows 10/11.
- Virtual USB attachment uses upstream Microsoft WHLK-signed [`usbip-win2 0.9.8.1`](https://github.com/vadimgrn/usbip-win2), verified by PodMotion against pinned SHA-256 hashes and Microsoft Authenticode signatures before installation.

The PodMotion installer bundles USB/IP. It reuses a verified installation when available. Otherwise, **Preparing Bluetooth** installs the base files and client driver in the background. The USB/IP GUI, SDK, and debug symbols are unnecessary.

### Why did Windows Defender SmartScreen show "Windows protected your PC" on `PodMotion-Setup-x64.exe`?
While every **kernel driver** used by PodMotion (`winusb.sys` and `usbip-win2`) carries a Microsoft hardware signature, PodMotion's open-source user-mode `.exe` installer is currently built via automated GitHub Actions without a paid commercial EV Authenticode code-signing certificate. New open-source binaries trigger SmartScreen reputation warnings until download volume builds.

Always download releases directly from [`github.com/BourbonJin/PodMotion/releases`](https://github.com/BourbonJin/PodMotion/releases) and optionally verify the SHA-256 checksum against `PodMotion-SHA256SUMS.txt` in PowerShell:

```powershell
Get-FileHash -Algorithm SHA256 .\PodMotion-Setup-x64.exe
```

### Does PodMotion make any background internet connections or expose my Bluetooth MAC address?
**No background network traffic, ever.** Tracking and telemetry stay strictly on your PC; only the manual **Updates** action contacts GitHub Releases.
- Loopback USB/IP listens strictly on `127.0.0.1`, accepts only the Windows kernel `System` process (`PID 4`), and closes its listening socket immediately after attachment.
- Named pipe `\\.\pipe\PodMotion.Radio.Aap` blocks remote network clients, verifies `SYSTEM` / `Administrators` server ownership, and enforces a strict `aap::allowed_request` uplink packet whitelist.
- UDP telemetry is sent exclusively to `127.0.0.1`.
- The only optional outbound request is an explicit, user-triggered HTTPS check to GitHub Releases when you click **Updates** in **Preferences**, which sends no device or hardware identifiers.
- Clicking **Copy Diagnostics (`复制诊断`)** in the client automatically scrubs your AirPods MAC address (`XX:XX:XX:XX:XX:XX`) and device name (`<redacted>`).

---

## 2. Hardware Compatibility (Bluetooth Adapters & AirPods)

### Which Bluetooth adapters are supported? Do onboard motherboard Wi-Fi + Bluetooth cards work?
Most desktop motherboards and laptops with M.2 Wi-Fi + Bluetooth cards (such as **Intel AX200 / AX201 / AX210 / AX211 / BE200**, **MediaTek MT7921 / MT7922 / RZ608 / RZ616**, and **Realtek RTL8852 / RTL8922AE**) route Wi-Fi over PCIe/CNVi and **Bluetooth over an internal USB 2.0 lane**. Setup can detect that radio automatically. It uses a single detected controller and shows a chooser when it finds several.

| Tier | Controllers | Status |
| --- | --- | --- |
| **Verified** | MediaTek Composite (`0489:E111&MI_00`, AzureWave MT7921 `13D3:3563&MI_00`), Intel AX201 (`8087:0026`), Realtek RTL8922AE (`13D3:3617`) | Fully hardware-tested end-to-end (includes `&MI_00` `DeviceInterfaceGUIDs` registration, MediaTek `HCI 0xFC38` selective-suspend guard, Intel/Realtek full SCO descriptor export, and driver-managed startup). |
| **Experimental** | Standard USB Classic HCI (`Intel 8087:*`, `Realtek 0BDA:*`, `MediaTek 0E8D:* / 04CA:* / 13D3:*`, CSR/Broadcom/Qualcomm `Class E0 / SubClass 01 / Prot 01`) | Supported via generic Classic HCI & dynamic SIG `0x0046` MediaTek fallback; selectable directly in the installer dropdown. |

> **Tip — Dedicated USB Dongle Option**: If your onboard Bluetooth adapter also connects your primary wireless mouse or keyboard, you can plug in an inexpensive secondary USB Bluetooth 5.x adapter and select *only* that dongle in `PodMotion-Setup-x64.exe`, leaving your onboard Bluetooth peripherals completely untouched.

### Which AirPods and Beats models work?
- **Verified**: **AirPods 5** (`PID 0x2030`, ~50 Hz on AAP service `15`), **AirPods Pro 3** (`PID 0x2027`, ~50 Hz on AAP service `16`, incl. compact active-audio `field 3` framing), and **AirPods 4 (ANC)** (`A3057`, AAP service `16`, verified at `50.0 Hz`, `~66.7 Hz` in `60 Hz` tier, and `99.5 Hz` in `100 Hz` mode).
- **Experimental (Built-in Auto-Fallback & RemoteHID)**: **AirPods Pro (1st & 2nd Gen)**, **AirPods (3rd Gen & 4th Gen non-ANC)**, **AirPods Max**, and **Beats Fit Pro**. PodMotion automatically probes H2 `SensorDataWX` services `16 -> 15 -> 14 -> 6` (cached per headset MAC) and supports Apple **`RemoteHID (0x0800)`** (`2582`-byte L2CAP MTU) for H1-chip AirPods.
- **Not Supported**: Original AirPods (1st & 2nd Gen) and non-Spatial-Audio earbuds that do not contain an onboard IMU motion coprocessor.

---

## 3. Audio, Microphone & Bluetooth Peripherals

### Can I listen to game and desktop stereo audio normally while head tracking?
**Yes.** Windows A2DP stereo audio playback runs simultaneously alongside 50 Hz 3-DOF motion telemetry over the same Bluetooth connection.

### Why doesn't the AirPods microphone work in Discord, SRS, or voice calls — and why can audio go silent (0 volume) or stutter in intense games?
By design, `PodMotionRadio` preserves SCO interface descriptors for Windows enumeration and forwards USB Control, HCI Event Interrupt, and Bulk ACL pipes, but **does not stream Isochronous SCO/HFP voice transfers**:
1. It guarantees deterministic low-latency scheduling for A2DP stereo audio and AAP sensor frames.
2. It prevents Windows from switching your AirPods into low-bitrate mono **Hands-Free Telephony (HFP)** mode whenever a game or voice app opens a recording device.

If you experience **sudden 0-volume silence** or **rhythmic audio stuttering** in heavy flight/racing sims:
- **Disable the AirPods Hands-Free microphone**: Open Windows **Settings -> System -> Sound -> More sound settings -> Recording** and **Disable** `AirPods Hands-Free`, then choose a standalone desk, boom, or webcam microphone as your Default Input Device. Otherwise, in-game voice chat or Discord can trigger an HFP switch that mutes stereo output until released.
- **Keep refresh rate at `50 Hz` and avoid 2.4 GHz Wi-Fi**: High-volume broadband game audio peaks AAC bitrate while `60 / 100 Hz` sensor traffic and 2.4 GHz Wi-Fi on a combo card share the same 2.4 GHz radio spectrum. Use **`50 Hz`** and connect via **Ethernet or 5 GHz Wi-Fi** for maximum A2DP audio stability.

### Will my Bluetooth mouse, keyboard, or controller disconnect during setup?
Switching a Bluetooth controller between its OEM driver and `WinUSB` briefly resets all devices on that specific radio (~2–5 seconds). Once `PodMotionRadio` attaches the virtual adapter, standard Bluetooth peripherals on that controller operate again — however, **always keep a wired mouse and keyboard connected during initial installation or recovery** in case manual confirmation is needed.

---

## 4. Calibration, Yaw Drift & Tracking Behavior

### Why does looking straight up or down slightly shift roll or yaw before calibration?
AirPods sit angled inside your ear canals rather than aligned with your skull's anatomical forward/transverse axes. Without calibration, pitching your head couples slightly into roll and yaw.

Click **Calibrate Pitch (`俯仰校准`)** on the **Monitor (`监视`)** tab and complete the **4-step sequential check (`Level → Up → Down → Center`, ~8 seconds)** while previewing your live angles on screen. Each step dot turns green automatically once you hold steady, and PodMotion saves your personal pitch axis to `%LOCALAPPDATA%\PodMotion\Client\sensor-axes.txt` (`%LOCALAPPDATA%\PodMotion\sensor-axes.txt` in portable mode).

### Does yaw drift over long sessions without an IR camera?
Because AirPods stream inertial gyroscope + gravity fusion (`3-DOF`) without an external optical reference, slight yaw bias can accumulate over extended periods. PodMotion mitigates this at four levels:
1. **Quaternion Equator De-Jitter (`head_pose::EquatorStabilizer`)**: Eliminates 1-LSB Q15 square-root quantization flicker near the `w ~ 0` attitude equator with zero turn latency.
2. **Hardware-Clocked `12.0 s` Hann-WLS Bias Estimator & Breathing-Tolerant Self-Healing (`yaw_drift.hpp`)**: Uses AirPods' `3.913 MHz` hardware crystal (`ts1`) and gyro-gated `12.0 s` Hann-windowed WLS regression (with unweighted/half-window linearity verification and a `0.015 deg/s` deadband) to track genuine thermal gyro bias without breathing leakage or neck-creep poisoning, paired with a breathing-tolerant `1.20 deg` straight-ahead HUD sightline self-healing envelope.
3. **Gravity-Aligned Recenter (`head_pose.hpp`)**: Re-orthogonalizes the reference frame against world gravity on every recenter so horizontal head turns never induce cross-axis tilt even if you recenter while leaning slightly.
4. **Instant Keyboard & HOTAS / Gamepad Recenter**: Bind any keyboard shortcut (default `Ctrl+Shift+F11`) or any HID joystick, throttle, gamepad, or racing wheel button in **Preferences (`偏好`)** — supporting both **tap-to-recenter** and **hold-to-center**.

### Does PodMotion output 6-DOF positional translation (`X / Y / Z`)?
AirPods hardware reports **3-DOF rotational orientation (`Yaw`, `Pitch`, `Roll`)** plus onboard IMU accelerations. By default, translational channels `[X, Y, Z]` are `0.0` (pure 3-DOF).

Since `v0.3.4`, **Preferences (`偏好`)** also offers optional **Z-Axis Cockpit Lean** presets (**`Off / Pitch / Latch / Hybrid`**, default **`Off`**) for leaning closer to cockpit instruments without unconstrained double-integration drift:
- **Pitch**: Unilateral look-down pitch-coupled forward lean;
- **Latch**: Bi-stable forward/back head-impulse latch with turn gating and braking-lobe cooldown;
- **Hybrid**: Combines Pitch and Latch boost.

When enabled, `z_cm` is emitted on the Z channel of OpenTrack `double[6]` binary packets (`[0.0, 0.0, z_cm, yaw, pitch, roll]`) and in JSON `"pos_cm":{"x":0.00,"y":0.00,"z":...}` (`X` and `Y` remain `0.0`).

### Can I increase the sampling rate from 50 Hz to 60 Hz or 100 Hz — and why might I still see ~50 Hz?
**Yes.** In **Preferences (`偏好`)**, choose **`50 Hz`**, **`60 Hz`**, or **`100 Hz`** — it switches live between `20,000 μs` (50 Hz default), `16,667 μs` (60 Hz balanced), and `10,000 μs` (100 Hz) over the active AAP channel without reconnecting Bluetooth.
- On **AirPods 4 (ANC, `A3057`)**, 100 Hz mode delivers true physical sensor fusion updates at **99.5 Hz** (`9.9 ms` median arrival interval, `15.0 ms` P95, non-batched single-frame packets).
- Some AirPods models or firmware versions may ignore faster intervals and remain at 50 Hz, and higher refresh rates consume more Bluetooth ACL bandwidth (which can contend with heavy game audio) and earbud battery. Default remains **50 Hz** for maximum stability and battery life.
- Under **Copy Diagnostics**, compare `requested_interval_us` with `sent_interval_us` (successful write) and `observed_interval_us` (measured from decoded IMU subframes; `unknown` means insufficient evidence, and counting UDP datagrams can underestimate rate when AAP batches subframes). After a `300 ms` settling period, two consecutive 1-second windows near `20 ms` trigger one automatic retry; two further slow windows show *"The device is still streaming at about 50 Hz."* without altering your saved preference.

### Why does the client ask me to hold still after I put one earbud away?
A sustained jump over `45°` or a confirmed source change can indicate that a different bud is now providing orientation. Look straight ahead and hold still for one second to establish a new neutral (a single outlier leaves the previous reference intact). If the previous stream is silent for over `1.5 s`, a sustained alternative can take over without reopening Bluetooth, and both rate changes and stop follow the active source (including experimental RemoteHID, service `128`). If pitch calibration was interrupted, restart it with comfortable `15–35°` nods.

### How accurate is PodMotion as a DCS / flight-sim head tracker compared to dedicated gear (TrackIR 5, IR clips, or webcam AI tracking)?
Think of PodMotion as a **wireless, headgear-free EDTracker-class 3-DOF inertial tracker** built from AirPods you already own — not a drop-in replacement for 6-DOF optical TrackIR 5 or VR:

| Dimension | PodMotion (AirPods IMU) | TrackIR 5 / Active IR Clip | Webcam AI Tracking (NeuralNet / AITrack) |
| --- | --- | --- | --- |
| **Degrees of Freedom** | **3-DOF** with optional simulated Z lean | **6-DOF** (lean around canopy rails & zoom into MFDs) | 6-DOF (higher translational jitter) |
| **Angular Resolution** | **Q15 quaternion (`~0.0035°` quantization step)**, gravity-locked Pitch/Roll | Sub-pixel optical centroid | Medium (facial landmark jitter) |
| **Refresh Rate** | **50 Hz** default / **60 or 100 Hz** requests (`~9.9 ms` median on AirPods 4 ANC) | **120 Hz** (`~8.3 ms`, `< 10 ms` optical latency) | 30–60 Hz (plus neural inference latency) |
| **Long-Term Yaw Drift** | Slight 6-axis gyro bias over long sorties (mitigated by online bias suppression + instant HOTAS recenter) | **Zero drift** (absolute optical anchor) | Zero long-term drift (prone to sudden jumps) |
| **Lighting & Check-6 Robustness** | **Immune** to sunlight, dark rooms, glasses glare, and extreme check-6 head turns | Strong (can lose lock under harsh backlight or clip occlusion) | Weak (drops tracking in low light or past ~45° turns) |
| **Hardware Cost & Comfort** | **Zero extra hardware / clips / hats** if you own AirPods | Wired/wireless IR clip or cap + camera | Webcam required |

**Practical takeaway for DCS players**:
- **Where dedicated IR gear (TrackIR 5 / DelanClip / Grass Monkey) genuinely wins**: true **6-DOF translation** (peeking around F-14 / A-10 canopy struts or leaning into MFDs), **120 Hz wired latency**, and **zero yaw drift** over multi-hour sorties.
- **Where PodMotion shines**: angular smoothness and stability are far better than typical webcam AI trackers (steady HMCS/HUD aiming and smooth check-6 turns in any lighting without losing lock), with **100 Hz High Refresh** closing most of the smoothness gap on high-refresh monitors — all at zero additional hardware cost and zero headset clips. Bind a HOTAS button to PodMotion's **Recenter** and a hat/axis to DCS **Cockpit Zoom** for a very comfortable 3-DOF workflow.

---

## 5. OpenTrack & Developer UDP Integration

### Is OpenTrack required to use PodMotion?
**No.** PodMotion is a standalone spatial sensor hub. If you are consuming telemetry in Python, Unity, Unreal, TouchDesigner, DAW spatial audio plugins, or custom tools, enable **JSON (`127.0.0.1:4243`)** mode directly — OpenTrack does not need to be installed.

### How do I set up OpenTrack for games, and why should I click `Stop` before closing OpenTrack?
1. Install [OpenTrack](https://github.com/opentrack/opentrack/releases/latest).
2. In PodMotion's **Output (`输出`)** tab, select **Binary** or **Dual**, confirm the port (default `4242`), and click **Write Profile (`写入配置`)**.
3. Open (or restart) OpenTrack, select **`PodMotion Head Tracking`** from the Profile dropdown, configure your response curves/sensitivity in OpenTrack, and click **Start**.
4. **Known Upstream Quirk (`OpenTrack 2026.1.0`)**: When using `UDP over network` input in OpenTrack 2026.1.0, closing the OpenTrack window while tracking is still active can trigger an upstream assertion dialog ([opentrack#2130](https://github.com/opentrack/opentrack/issues/2130)). Always click **Stop** inside OpenTrack before closing its window.

### Can I feed OpenTrack and my own script at the same time?
**Yes.** Select **Dual (`双路`)** on the **Output (`输出`)** tab. PodMotion will simultaneously emit 48-byte binary packets on your Binary port (e.g., `4242` for OpenTrack) and UTF-8 JSON packets on your JSON port (e.g., `4243` for your script or overlay) using the latest accepted sample per AAP packet. Any non-privileged localhost port (`1024–65535`) can be edited inline.

---

## 6. Upgrades, Recovery & Troubleshooting

### Do I need to uninstall the previous version before upgrading?
**No.** Run the new `PodMotion-Setup-x64.exe` directly over an existing installation. Setup preserves your WinUSB controller binding, OEM driver backup, and user settings/calibration while updating the client and backend service in place. If another third-party WinUSB Bluetooth utility is occupying the same controller, exit it and restore the OEM Bluetooth driver before installing PodMotion.

### Why did the installer ask me to restart Windows after installing the USB/IP driver?
On systems installing `usbip-win2` for the first time, Windows Plug-and-Play occasionally requires one reboot to finish activating the signed `ROOT\USBIP_WIN2` bus enumerator. Restart Windows and run `PodMotion-Setup-x64.exe` once more to complete setup.

If the final page asks you to restart to activate the Bluetooth controller, Setup has completed. The backend will finish preparing Bluetooth on the next boot. Disconnect Bluetooth headphones and speakers before a first installation so an open audio connection is less likely to block the driver switch.

### Do I need to restore or reinstall the Bluetooth driver after every session to use Bluetooth normally?
**No.** Once installed, `PodMotionRadioService` transparently forwards normal Windows Bluetooth in the background 24/7. When you finish a session, simply click **`×`** to close `PodMotion.exe` — your AirPods stereo audio and other Bluetooth peripherals continue working normally without restoring or reinstalling any driver. Only run **PodMotion - Restore OEM Bluetooth** (`PodMotionRestore.exe`) when you want to disable PodMotion's backend or troubleshoot an issue (restoring OEM Bluetooth latches takeover off until you re-run `PodMotion-Setup-x64.exe`).

### How do I restore my original OEM Bluetooth driver if something goes wrong or I want to uninstall?
Start **PodMotion - Restore OEM Bluetooth** from the Start Menu or desktop. The confirmation defaults to No. Use **Alt+Y** or **Left Arrow, Enter** to confirm with a keyboard. Portable users can run `EmergencyRestoreBluetooth.bat`. Emergency recovery leaves takeover disabled. Use **Settings → Apps → Installed apps → PodMotion → Uninstall** for complete removal.

Automatic startup is armed before WinUSB activation. After an interrupted first install, the next ordinary service start attempts OEM recovery. The watchdog also latches recovery after three counted takeover failures. The 2.5-second stability interval controls when the service reports ready.

### What if recovery or uninstall asks me to restart?

Restart Windows and repeat the same action. A pending OEM restart (PowerShell exit 3010, `CheckUpgrade` 17) keeps the service, journal and driver backups in place. After reboot, Setup may select recovery (16), verify that the original Bluetooth adapter is working, then complete cleanup before reinstalling. Leave the recovery files intact. If the adapter is unplugged, reconnect it before retrying.

### Why does clicking the top-right `×` quit PodMotion instead of minimizing to the tray?
By design, clicking **`×`** stops sampling immediately and exits the process cleanly (no hidden background client left running). Clicking **Minimize (`—`)** hides the window to the Windows system tray. If you prefer `×` to keep PodMotion resident in the tray, enable **Close to Tray (`关闭窗口时驻留托盘`)** in the **Preferences (`偏好`)** tab.
