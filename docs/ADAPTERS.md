# Bluetooth Adapters & Headset Compatibility

[Back to README](../README.md) · [简体中文主页](zh-CN/README.md)

---

## 1. Bluetooth Controller Classification (`src/adapter_quirks.hpp`)

| Category | Hardware Identifier | Transport Policy | Current Status |
| --- | --- | --- | --- |
| **MediaTek Composite Bluetooth** | `USB\VID_0489&PID_E111&MI_00`, `USB\VID_13D3&PID_3563&MI_00` (AzureWave MT7921) | Composite export with IAD, automatic `DeviceInterfaceGUIDs` registration on clean systems, and MediaTek `0xFC38` sleep-command handling | **Verified** |
| **Intel AX201 Bluetooth** | `USB\VID_8087&PID_0026` | Single-node `GUID_DEVINTERFACE_USB_DEVICE` discovery, Full-Speed USB/IP mapping, full SCO `Interface 1` (`Alt 0..6`) descriptor export, and bootloader startup preservation | **Verified** |
| **Realtek RTL8922AE Bluetooth (Wi-Fi 7)** | `USB\VID_13D3&PID_3617` (`RtkBtFilter2`) | Full-Speed USB/IP mapping, preserved `bcdUSB <= 0x0200` (`0x0100`), skipped pre-attach `HCI_Reset`, and full SCO `Interface 1` export | **Verified** |
| **Other OEM MediaTek / Realtek** | `0489:*`, `0E8D:*`, `0BDA:*`, and OEM `13D3:*` / `04CA:*` modules | Automatic `DeviceInterfaceGUIDs` registration for `&MI_00` nodes, dynamic Bluetooth SIG `0x0046` MediaTek `0xFC38` detection, and driver-managed startup for all non-MediaTek controllers | **Experimental** |
| **Standard USB Classic HCI** | Other Intel `8087:*` (AX200/AX210/AX211/BE200), CSR/Broadcom/Qualcomm, and other USB controllers with `Class E0 / SubClass 01 / Prot 01` | Multi-GUID WinUSB discovery, Full/High-Speed wire mapping, preserved `bcdUSB <= 0x0200`, HCI control/events/ACL, and full Bluetooth SCO `Interface 1` descriptor preservation (runtime kept idle at `Alt 0`) | **Experimental** |

Setup records the original Bluetooth driver and restores it on rollback. For adapters using the Windows inbox `bth.inf`, recovery uses the compatible inbox driver section.

## 2. Supported AirPods & Beats Models

- **AirPods 5 (`PID 0x2030`)**: **Verified**. Streams ~50 Hz 3-axis orientation quaternions over AAP `SensorDataWX` service `15` alongside stereo A2DP audio and battery notifications (end-to-end verified on Intel AX201 `8087:0026`).
- **AirPods Pro 3 (`PID 0x2027`)**: **Verified**. Streams ~50 Hz 3-axis orientation quaternions over AAP `SensorDataWX` service `16` alongside left/right/case battery notifications and stereo A2DP audio.
- **AirPods 4 (ANC, `A3057`)**: **Verified**. Streams over AAP `SensorDataWX` service `16`, hardware-verified at `50.0 Hz` (`20,000 μs`), `~66.7 Hz` (`60 Hz` balanced tier, `16,667 μs`), and **`99.5 Hz`** (`10,000 μs`, `9.9 ms` median interval) in **100 Hz** mode.
- **H1-Chip Spatial-Audio AirPods** (AirPods 3rd Gen, AirPods Pro 1st Gen, AirPods Max Lightning): **Experimental (RemoteHID `0x0800`)**. PodMotion negotiates native iOS `2582`-byte L2CAP MTU, discovers `devmotion6` via `DeviceConnect`, configures microsecond report intervals via `SetReport`, and decodes 58-byte `InputReport` IMU blocks alongside `SensorDataWX` (`16 -> 15 -> 14 -> 6`) for H2 models.
- **Other H2 Spatial-Audio AirPods / Beats** (AirPods Pro 2nd Gen, AirPods 4th Gen non-ANC, Beats Fit Pro): **Experimental**. PodMotion includes automatic AAP `SensorDataWX` service probing (`16 -> 15 -> 14 -> 6`) and remembers the working service ID per headset MAC address.
- **Original AirPods (1st / 2nd Gen) & non-IMU earbuds**: Not supported (no onboard motion sensor hardware).

For common questions about motherboard M.2 Bluetooth lanes, secondary USB dongles, and microphone routing, see the [FAQ](FAQ.md).

## 3. Submitting a Compatibility Report

When testing a new USB Bluetooth controller or AirPods model:

1. Keep a wired mouse and keyboard connected, confirm **TestSigning is OFF** (and **Secure Boot is ON** on UEFI systems), and verify that your original OEM Bluetooth driver is active on Windows 10 (2004+) / Windows 11 x64 before running Setup.
2. Submit your findings via the **[Bluetooth Adapter & AirPods Compatibility Report](https://github.com/BourbonJin/PodMotion/issues/new?template=adapter-report.yml)** issue template or the text template in [CONTRIBUTING.md](../CONTRIBUTING.md).
3. **Privacy Reminder**: Use the client's **Copy Diagnostics** button to generate a pre-redacted summary, and scrub any raw Bluetooth MAC addresses (replace with `AABBCCDDEEFF`), USB serial numbers, or personal device names before posting logs.
