# Security Policy

[Back to README](README.md) · [简体中文主页](docs/zh-CN/README.md)

---

## Driver & Privilege Boundaries

PodMotion's Windows Bluetooth backend registers a local system service (`PodMotionRadio`) with administrator privileges and binds the selected physical USB Bluetooth interface to Microsoft's inbox `WinUSB` driver (`winusb.inf`). Switching drivers briefly resets Bluetooth audio and peripherals on that controller. Keep a wired mouse and keyboard handy during initial setup, keep **Secure Boot ON** and **TestSigning OFF**, and review the [Hardware Acceptance & Recovery Checklist](docs/HARDWARE-ACCEPTANCE.md).

## Local IPC & Network Isolation

- **Zero Background Network Traffic**: PodMotion makes no automatic or background internet connections. Telemetry is transmitted exclusively to `127.0.0.1` on user-configured localhost UDP ports. The only optional outbound request is an explicit, user-triggered HTTPS `GET` to GitHub Releases (`api.github.com/repos/BourbonJin/PodMotion/releases/latest`) when clicking **Updates** in Preferences, which transmits no device or system identifiers and only opens the official GitHub Releases page in the user's browser.
- **Kernel-Only USB/IP Loopback**: `PodMotionRadio.exe` binds its USB/IP socket to `127.0.0.1` with `SO_EXCLUSIVEADDRUSE`, verifies via `GetExtendedTcpTable` that the peer socket belongs to the Windows kernel `System` process (`PID 4`), and closes the listening socket immediately after attachment.
- **Hardened Named Pipe**: `\\.\pipe\PodMotion.Radio.Aap` enforces `FILE_FLAG_FIRST_PIPE_INSTANCE` and `PIPE_REJECT_REMOTE_CLIENTS`, restricts write/connect ACLs via SDDL, filters uplink packets against `aap::allowed_request`, and is opened by clients with `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` plus `SYSTEM` / `Administrators` owner verification.
- **DLL Sideloading & Symlink Hardening**: All executables call `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)` at startup. Elevated recovery tools (`PodMotionRestore.exe`, `EmergencyRestoreBluetooth.bat`) reject `ReparsePoint` symlinks/junctions and verify `SYSTEM` / `Administrators` file ownership before invoking backend recovery scripts.
- **Dependency Pinning**: Release packages verify the upstream `usbip-win2 0.9.8.1` installer and installed `.sys` / `.cat` / `.inf` payloads against pinned SHA-256 digests (`UsbipWin2.psd1`) and Microsoft Windows Hardware Compatibility Publisher signatures. External documentation URLs opened from the client are restricted to an explicit `https://` allowlist.

## Reporting a Vulnerability

Please report security vulnerabilities privately via GitHub's **[Private Vulnerability Reporting](https://github.com/BourbonJin/PodMotion/security/advisories/new)** rather than opening a public issue. When sharing diagnostics, use the client's **Copy Diagnostics** button to automatically redact Bluetooth MAC addresses and personal device names.
