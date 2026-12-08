# Bluetooth Adapters & Headset Compatibility

[Back to README](../README.md) · [简体中文主页](zh-CN/README.md)

---

## 1. Bluetooth Controller Classification (`src/adapter_quirks.hpp`)

| Category | Hardware Identifier | Transport Policy | Current Status |
| --- | --- | --- | --- |
| **MediaTek Composite Bluetooth** | `USB\VID_0489&PID_E111&MI_00` | Composite export with interface association and MediaTek `0xFC38` sleep-command handling | **Verified** |
| **Intel AX201 Bluetooth** | `USB\VID_8087&PID_0026` | Single-node `GUID_DEVINTERFACE_USB_DEVICE` discovery, Full-Speed USB/IP mapping, full SCO `Interface 1` (`Alt 0..6`) descriptor export, and Intel bootloader startup preservation | **Verified** |
| **Other MediaTek Bluetooth** | `0489:*` or `0E8D:*` | Uses composite export when the descriptors match, or standard HCI when the controller exposes it | **Experimental** |
| **Standard USB Classic HCI** | Other Intel `8087:*` (AX200/AX210/AX211/BE200), Realtek `0BDA:*`, CSR/Broadcom, and other USB controllers with `Class E0 / SubClass 01 / Prot 01` | Dual-GUID WinUSB discovery, Full/High-Speed wire mapping, HCI control/events/ACL, and full Bluetooth SCO `Interface 1` descriptor preservation (runtime kept idle at `Alt 0`) | **Experimental** |

Setup records the original Bluetooth driver and restores it on rollback. For adapters using the Windows inbox `bth.inf`, recovery uses the compatible inbox driver section.

## 2. Supported AirPods & Beats Models

- **AirPods 5 (`PID 0x2030`)**: **Verified**. Streams ~50 Hz 3-axis orientation quaternions over AAP `SensorDataWX` service `15` alongside stereo A2DP audio and battery notifications (end-to-end verified on Intel AX201 `8087:0026`).
- **AirPods Pro 3 (`PID 0x2027`)**: **Verified**. Streams ~50 Hz 3-axis orientation quaternions over AAP `SensorDataWX` service `16` alongside left/right/case battery notifications and stereo A2DP audio.
- **AirPods 4 (ANC, `A3057`)**: **Verified**. Streams over AAP `SensorDataWX` service `16`, hardware-verified at `50.0 Hz` (`20,000 μs`), `~66.7 Hz` (`60 Hz` balanced tier, `16,667 μs`), and **`99.5 Hz`** (`10,000 μs`, `9.9 ms` median interval) in **100 Hz** mode.
- **Other Spatial-Audio AirPods / Beats** (AirPods Pro 1st / 2nd Gen, AirPods 3rd Gen / 4th Gen non-ANC, AirPods Max, Beats Fit Pro): **Experimental**. PodMotion includes automatic AAP service probing (`16 -> 15 -> 14 -> 6`) and remembers the working service ID per headset MAC address.
- **Original AirPods (1st / 2nd Gen) & non-IMU earbuds**: Not supported (no onboard motion sensor hardware).

For common questions about motherboard M.2 Bluetooth lanes, secondary USB dongles, and microphone routing, see the [FAQ](FAQ.md).

## 3. Submitting a Compatibility Report

When testing a new USB Bluetooth controller or AirPods model:

1. Keep a wired mouse and keyboard connected, confirm **Secure Boot is ON** and **TestSigning is OFF**, and verify that your original OEM Bluetooth driver is active before running Setup.
2. Submit your findings via the **[Bluetooth Adapter & AirPods Compatibility Report](https://github.com/BourbonJin/PodMotion/issues/new?template=adapter-report.yml)** issue template or the text template in [CONTRIBUTING.md](../CONTRIBUTING.md).
3. **Privacy Reminder**: Use the client's **Copy Diagnostics** button to generate a pre-redacted summary, and scrub any raw Bluetooth MAC addresses (replace with `AABBCCDDEEFF`), USB serial numbers, or personal device names before posting logs.
