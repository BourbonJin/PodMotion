# Contributing & Hardware Compatibility Reports

**English** | [简体中文](CONTRIBUTING.zh-CN.md) · [Back to README](README.md)

---

Build instructions, cross-platform sanitizer/fuzzer suites, and Windows packaging commands are documented in the [Build & Development Guide](docs/DEVELOPMENT.md). Portable pose math, UDP telemetry encoding, and protocol parsers run offline unit tests on macOS, Linux, and Windows:

```sh
make CXX=clang++ test
make CXX=clang++ sanitize
make CXX=clang++ tsan
make CXX=clang++ fuzz
```

Changes touching physical Bluetooth driver binding, the Windows service supervisor, or the installer must be validated on a Windows 11 x64 test machine with a wired mouse/keyboard and verified OEM driver recovery ([Hardware Acceptance Checklist](docs/HARDWARE-ACCEPTANCE.md)).

## Submitting Hardware Compatibility Reports

Intel, Realtek, MediaTek, and other standard USB Classic HCI controllers can be selected directly in `PodMotion-Setup-x64.exe`. When reporting test results for a new Bluetooth controller or AirPods model/firmware, use the **[Hardware Compatibility Issue Template](https://github.com/BourbonJin/PodMotion/issues/new?template=adapter-report.yml)** (English or Simplified Chinese) and use **Copy Diagnostics** in the client so personal Bluetooth MAC addresses and device names are automatically redacted:

```text
PodMotion version or commit:
Windows 11 version, OS build & Secure Boot state:
Bluetooth controller vendor, model, USB VID:PID & MI interface:
OEM driver version & usbip-win2 version:
Headset model, firmware version & active AAP service ID (16 / 14 / 6):
Results (install, reboot, hot-update, OEM restore, stereo audio, 3-axis pose, case reconnect):
Observed frame rate (Hz) & longest frame gap (ms):
Redacted diagnostic summary:
```
