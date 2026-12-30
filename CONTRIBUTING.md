# Contributing & Hardware Compatibility Reports

[Back to README](README.md) · [简体中文主页](docs/zh-CN/README.md)

---

Build instructions, cross-platform sanitizer/fuzzer suites, and Windows packaging commands are documented in the [Build & Development Guide](docs/DEVELOPMENT.md). Portable pose math, UDP telemetry encoding, and protocol parsers run offline unit tests on macOS, Linux, and Windows:

```sh
make CXX=clang++ test
make CXX=clang++ sanitize
make CXX=clang++ tsan
make CXX=clang++ fuzz
```

Changes touching physical Bluetooth driver binding, the Windows service supervisor, or the installer must be validated on a Windows 10/11 x64 test machine with a wired mouse/keyboard and verified OEM driver recovery ([Hardware Acceptance Checklist](docs/HARDWARE-ACCEPTANCE.md)).

## Submitting Hardware Compatibility Reports

Intel, Realtek, MediaTek, and other standard USB Classic HCI controllers can be selected directly in `PodMotion-Setup-x64.exe`. When reporting test results for a new Bluetooth controller or AirPods model/firmware, use the **[Hardware Compatibility Issue Template](https://github.com/BourbonJin/PodMotion/issues/new?template=adapter-report.yml)** (English or Simplified Chinese) and use **Copy Diagnostics** in the client so personal Bluetooth MAC addresses and device names are automatically redacted:

```text
PodMotion version or commit:
Windows 10/11 version, OS build & Secure Boot state:
Bluetooth controller vendor, model, USB VID:PID & MI interface:
OEM driver version & usbip-win2 version:
Headset model, firmware version & active AAP service ID (16 / 15 / 14 / 6 or RemoteHID):
Results (install, reboot, hot-update, OEM restore, stereo audio, 3-axis pose, case reconnect):
Observed frame rate (Hz) & longest frame gap (ms):
Redacted diagnostic summary:
```

## Contributor License Grant (Inbound Dual-Licensing)

PodMotion is distributed under the **[GNU General Public License v3.0 only (`GPL-3.0-only`)](LICENSE)** alongside commercial dual-licensing maintained by the project copyright holder ([BourbonJin](https://github.com/BourbonJin)).

By submitting a pull request, patch, or code contribution to this repository, you certify that the contribution is your original work (and does not import third-party copyleft-only code such as `GPL`/`LGPL`/`AGPL`/`MPL` from external projects without prior written maintainer approval), that you have the legal right to grant this license, and that you grant the project maintainer (`BourbonJin`) a perpetual, worldwide, non-exclusive, no-charge, royalty-free, irrevocable license to use, reproduce, modify, distribute, sublicense, and relicense your contribution as part of PodMotion under `GPL-3.0-only` as well as under any future open-source or commercial license terms offered by the maintainer. (Hardware compatibility reports and bug reports in GitHub Issues require no code license grant.)
