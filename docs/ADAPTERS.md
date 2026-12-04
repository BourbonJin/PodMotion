# Bluetooth Adapters & Headset Compatibility

[Back to README](../README.md) · [简体中文主页](zh-CN/README.md)

---

## 1. Bluetooth Controller Classification (`src/adapter_quirks.hpp`)

| Category | Hardware Identifier | Transport Policy | Current Status |
| --- | --- | --- | --- |
| **MediaTek Composite Bluetooth** | `USB\VID_0489&PID_E111&MI_00` | `mediatek_composite` (synthesizes IAD descriptor, handles `0xC2`/`0x42` vendor control transfers, and intercepts `HCI 0xFC38` idle sleep disconnects) | **Verified** |
| **Standard USB Classic HCI** | Intel `8087:*` (incl. AX200 / AX201 / AX210 / BE200 onboard USB BT), Realtek `0BDA:*`, MediaTek `0E8D:*`, and standard `Class E0 / SubClass 01 / Prot 01` interfaces | `standard_hci` (extracts Control, HCI Event Interrupt IN, and bidirectional Bulk ACL endpoints) | **Experimental** (auto-detected in `PodMotion-Setup-x64.exe` dropdown or via `-AdapterInstance`) |

## 2. Supported AirPods & Beats Models

- **AirPods Pro 3 (`PID 0x2027`)**: **Verified**. Streams ~50 Hz 3-axis orientation quaternions over AAP `SensorDataWX` service `16` alongside left/right/case battery notifications and stereo A2DP audio.
- **AirPods 4 (ANC, `A3057`)**: **Verified**. Streams over AAP `SensorDataWX` service `16`, hardware-verified at both `50.0 Hz` (`20,000 μs`) and **`99.5 Hz`** (`10,000 μs`, `9.9 ms` median interval, single-frame packets) in **100 Hz High Refresh** mode.
- **Other Spatial-Audio AirPods / Beats** (AirPods Pro 1st / 2nd Gen, AirPods 3rd Gen / 4th Gen non-ANC, AirPods Max, Beats Fit Pro): **Experimental**. PodMotion includes automatic AAP service probing (`16 -> 14 -> 6`) and remembers the working service ID per headset MAC address.
- **Original AirPods (1st / 2nd Gen) & non-IMU earbuds**: Not supported (no onboard motion sensor hardware).

For common questions about motherboard M.2 Bluetooth lanes, secondary USB dongles, and microphone routing, see the [FAQ](FAQ.md).

## 3. Submitting a Compatibility Report

When testing a new USB Bluetooth controller or AirPods model:

1. Keep a wired mouse and keyboard connected, confirm **Secure Boot is ON** and **TestSigning is OFF**, and verify that your original OEM Bluetooth driver is active before running Setup.
2. Submit your findings via the **[Bluetooth Adapter & AirPods Compatibility Report](https://github.com/BourbonJin/PodMotion/issues/new?template=adapter-report.yml)** issue template or the text template in [CONTRIBUTING.md](../CONTRIBUTING.md).
3. **Privacy Reminder**: Use the client's **Copy Diagnostics** button to generate a pre-redacted summary, and scrub any raw Bluetooth MAC addresses (replace with `AABBCCDDEEFF`), USB serial numbers, or personal device names before posting logs.
