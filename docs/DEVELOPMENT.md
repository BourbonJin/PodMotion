# Build & Development Guide (macOS / Linux / Windows)

[Back to README](../README.md) · [简体中文主页](zh-CN/README.md)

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
make -j4 release-binaries radio-fixture build/client_persistence_test.exe
pwsh -NoProfile -File tests/release_binaries_test.ps1 -Fixture build/radio_fixture.exe
pwsh -NoProfile -File tests/setup_rollback_test.ps1
```

`make clean` removes `build/` and `dist/`, including any toolchain stored there. Keep a reusable toolchain outside these directories (or avoid `make clean` if using `build/driver-tools/llvm-mingw`) and pass `LLVM_MINGW=<path>` when packaging. The binary gate (`tests/release_binaries_test.ps1`) checks x64 PE headers, version strings, original filenames, and test overrides in all six production programs, while `build/radio_fixture.exe` supplies positive controls.

On Windows 10 (2004+) / Windows 11 x64 with pinned **LLVM-MinGW (`20261117`, Clang 23.1.6)** and **Inno Setup `6.5.2+`**, run `mingw32-make windows-test` and `mingw32-make installer` to execute the full Windows integration & rollback suite, verify the upstream `usbip-win2` signature and SHA-256 digest, and produce `build/PodMotion-win64.zip`, `build/PodMotion-Setup-x64.exe`, and `build/PodMotion-SHA256SUMS.txt`.

---

## 2. Source Tree Index

| Domain | Source Paths |
| --- | --- |
| App metadata, redacted diagnostics, backend runtime status & UDP telemetry | [src/app_metadata.hpp](../src/app_metadata.hpp), [src/backend_status.hpp](../src/backend_status.hpp), [src/udp_telemetry.hpp](../src/udp_telemetry.hpp) |
| `SensorDataWX` & H1 `RemoteHID (0x0800)` decoding, service discovery, rate verification, battery & AAP allowlist | [src/motion.hpp](../src/motion.hpp), [src/sensor_service.hpp](../src/sensor_service.hpp), [src/sample_rate.hpp](../src/sample_rate.hpp), [src/battery.hpp](../src/battery.hpp), [src/aap_requests.hpp](../src/aap_requests.hpp) |
| Equator de-jitter, gravity recenter, Hann-WLS drift suppression, Z-axis 6-DOF lean & 4-step calibration | [src/head_pose.hpp](../src/head_pose.hpp), [src/yaw_drift.hpp](../src/yaw_drift.hpp), [src/inertial_6dof.hpp](../src/inertial_6dof.hpp), [src/pitch_calibration.hpp](../src/pitch_calibration.hpp), [src/calibration_session.hpp](../src/calibration_session.hpp) |
| Hardened named-pipe client, OpenTrack profile exporter & real-time UDP bridge | [src/tracker.hpp](../src/tracker.hpp), [src/tracker.cpp](../src/tracker.cpp), [src/probe.cpp](../src/probe.cpp), [src/opentrack_setup.hpp](../src/opentrack_setup.hpp), [src/opentrack_setup.cpp](../src/opentrack_setup.cpp), [config/PodMotion Head Tracking.ini](../config/PodMotion%20Head%20Tracking.ini) |
| Direct2D vector UI, bilingual localization, atomic storage, tray, HID hotkeys & manual update check | [src/client.cpp](../src/client.cpp), [src/client_d2d.hpp](../src/client_d2d.hpp), [src/client_theme.hpp](../src/client_theme.hpp), [src/client_i18n.hpp](../src/client_i18n.hpp), [src/client_config.hpp](../src/client_config.hpp), [src/client_storage.cpp](../src/client_storage.cpp), [src/client_tray.hpp](../src/client_tray.hpp), [src/joystick_hotkey.cpp](../src/joystick_hotkey.cpp), [src/update_check.hpp](../src/update_check.hpp), [src/update_check.cpp](../src/update_check.cpp) |
| Adapter classification, USB/IP / HCI / AAP protocol stack & startup diagnostics trace | [src/adapter_quirks.hpp](../src/adapter_quirks.hpp), [src/usbip.hpp](../src/usbip.hpp), [src/radio_aap.hpp](../src/radio_aap.hpp), [src/radio_hci.hpp](../src/radio_hci.hpp), [src/radio_trace.hpp](../src/radio_trace.hpp) |
| WinUSB relay, service supervisor, adapter discovery & OEM restore launcher | [src/radio.cpp](../src/radio.cpp), [src/radio_manager.cpp](../src/radio_manager.cpp), [src/radio_setup.cpp](../src/radio_setup.cpp), [src/restore_tool.cpp](../src/restore_tool.cpp), [Setup-PodMotionRadio.ps1](../Setup-PodMotionRadio.ps1) |
| Bilingual Inno Setup wizard & PE resources | [installer/PodMotion.iss](../installer/PodMotion.iss), [installer/ChineseSimplified.isl](../installer/ChineseSimplified.isl), [resources/](../resources) |

---

## 3. Local Simulated Relay & Hot-Update

- Run `build\radio_fixture.exe --check-telemetry` to exercise the simulated headset and UDP output without hardware. Only this test build supports user-owned relay pipes and environment overrides for the fixture.
- **In-Place Backend Hot-Update**: In an elevated PowerShell prompt, run `powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action Update -BackendSource .\build` to update backend binaries while preserving your WinUSB controller binding.
