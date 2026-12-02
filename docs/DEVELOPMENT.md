# Build & Development Guide (macOS / Linux / Windows)

**English** | [简体中文](DEVELOPMENT.zh-CN.md) · [Back to README](../README.md)

---

- System architecture, privilege boundaries & IPC contracts: [System Architecture](ARCHITECTURE.md)
- Physical adapter handover, hot-update & recovery checklist: [Hardware Acceptance Checklist](HARDWARE-ACCEPTANCE.md)

---

## 1. Build & Test Targets

All C++ targets compile under `-std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror`.

```sh
# 1. Host unit tests (pose math, UDP JSON telemetry, privacy redaction, AAP whitelist, USB/IP, HCI mux, Link concurrency)
make CXX=clang++ test

# 2. AddressSanitizer + UndefinedBehaviorSanitizer
make CXX=clang++ sanitize

# 3. ThreadSanitizer concurrency checks
make CXX=clang++ tsan

# 4. Deterministic mutation fuzzer (200,000 iterations by default)
make CXX=clang++ fuzz

# 5. Cross-compile or natively build all Windows x64 binaries (PodMotion / Probe / Restore / Radio / Setup / Service)
make -B all radio radio-fixture radio-setup radio-manager
```

On Windows 11 x64 with pinned **LLVM-MinGW (`20261117`, Clang 23.1.6)** and **Inno Setup `6.5.2+`**, run `mingw32-make windows-test` and `mingw32-make installer` to execute the full Windows integration & rollback suite, verify the upstream `usbip-win2` signature and SHA-256 digest, and produce `build/PodMotion-win64.zip`, `build/PodMotion-Setup-x64.exe`, and `build/PodMotion-SHA256SUMS.txt`.

---

## 2. Source Tree Index

| Domain | Source Paths |
| --- | --- |
| App metadata, redacted diagnostics, backend runtime status & UDP telemetry | [src/app_metadata.hpp](../src/app_metadata.hpp), [src/backend_status.hpp](../src/backend_status.hpp), [src/udp_telemetry.hpp](../src/udp_telemetry.hpp) |
| `SensorDataWX` pose decoding, battery notifications & AAP uplink allowlist | [src/motion.hpp](../src/motion.hpp), [src/battery.hpp](../src/battery.hpp), [src/aap_requests.hpp](../src/aap_requests.hpp) |
| Gravity-aligned recenter, stationary yaw-drift suppression & 4-step pitch calibration | [src/head_pose.hpp](../src/head_pose.hpp), [src/yaw_drift.hpp](../src/yaw_drift.hpp), [src/pitch_calibration.hpp](../src/pitch_calibration.hpp), [src/calibration_session.hpp](../src/calibration_session.hpp) |
| Hardened named-pipe client & real-time UDP bridge | [src/tracker.hpp](../src/tracker.hpp), [src/tracker.cpp](../src/tracker.cpp), [src/probe.cpp](../src/probe.cpp) |
| Direct2D vector UI, bilingual localization, atomic storage, tray & HID hotkeys | [src/client.cpp](../src/client.cpp), [src/client_d2d.hpp](../src/client_d2d.hpp), [src/client_theme.hpp](../src/client_theme.hpp), [src/client_i18n.hpp](../src/client_i18n.hpp), [src/client_config.hpp](../src/client_config.hpp), [src/client_storage.cpp](../src/client_storage.cpp), [src/client_tray.hpp](../src/client_tray.hpp), [src/joystick_hotkey.cpp](../src/joystick_hotkey.cpp) |
| Adapter classification & USB/IP / HCI / AAP protocol stack | [src/adapter_quirks.hpp](../src/adapter_quirks.hpp), [src/usbip.hpp](../src/usbip.hpp), [src/radio_aap.hpp](../src/radio_aap.hpp), [src/radio_hci.hpp](../src/radio_hci.hpp) |
| WinUSB relay, service supervisor, adapter discovery & OEM restore launcher | [src/radio.cpp](../src/radio.cpp), [src/radio_manager.cpp](../src/radio_manager.cpp), [src/radio_setup.cpp](../src/radio_setup.cpp), [src/restore_tool.cpp](../src/restore_tool.cpp), [Setup-PodMotionRadio.ps1](../Setup-PodMotionRadio.ps1) |
| Bilingual Inno Setup wizard & PE resources | [installer/PodMotion.iss](../installer/PodMotion.iss), [installer/ChineseSimplified.isl](../installer/ChineseSimplified.isl), [resources/](../resources) |

---

## 3. Local Simulated Relay & Hot-Update

- **Simulated Headset Relay (No Hardware Required)**: Start `build\radio_fixture.exe`, then run `PodMotionProbe.exe` or `PodMotion.exe` with `$env:PODMOTION_ALLOW_USER_RELAY = '1'` to test 50 Hz pose streaming and dual-mode UDP output locally.
- **In-Place Backend Hot-Update**: In an elevated PowerShell prompt, run `powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action Update -BackendSource .\build` to update backend binaries while preserving your WinUSB controller binding.
