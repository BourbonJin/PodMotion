# 安全说明

[English](SECURITY.md) | **简体中文** · [返回主页说明](README.zh-CN.md)

---

## 驱动与权限边界

PodMotion 的 Windows 蓝牙后台使用管理员权限注册服务（`PodMotionRadio`）并将选定的物理 USB 蓝牙接口绑定至微软系统内置签名的 `WinUSB`（`winusb.inf`）。切换可能短暂中断该控制器上的蓝牙外设和音频。首次切换前建议准备有线键鼠，保持 **Secure Boot 开启**、**TestSigning 关闭**，备份 OEM 驱动并确认恢复入口。完整步骤见 [真机验收清单](docs/HARDWARE-ACCEPTANCE.zh-CN.md)。

## 本机通信隔离与加固

- **零公网连接**：PodMotion 不发起任何外部网络连接；姿态遥测仅向本机环回 `127.0.0.1` 指定 UDP 端口发送。
- **内核专属 USB/IP 环回**：`PodMotionRadio.exe` 在 `127.0.0.1` 启用 `SO_EXCLUSIVEADDRUSE`，通过 `GetExtendedTcpTable` 强制校验对端必须为本机 Windows `System` 内核进程（`PID 4`），并在导入握手完成后立即关闭监听套接字。
- **命名管道防冒充与白名单**：本地管道 `\\.\pipe\PodMotion.Radio.Aap` 启用 `FILE_FLAG_FIRST_PIPE_INSTANCE` 与 `PIPE_REJECT_REMOTE_CLIENTS`，服务端对上行报文执行严格的 `aap::allowed_request` 白名单过滤；客户端以 `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` 打开管道并校验属主为 `SYSTEM` 或 `Administrators`。
- **防 DLL 劫持与防符号链接越权**：所有可执行文件入口均调用 `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)`；提权恢复工具（`PodMotionRestore.exe`、`EmergencyRestoreBluetooth.bat`）拒绝重解析点（软链接/目录联接）并校验 `SYSTEM` / `Administrators` 属主后才执行恢复脚本。
- **依赖哈希与签名锁死**：发行包与后台在安装及回滚前强制校验上游 `usbip-win2 0.9.8.1` 安装器及已安装驱动组件的微软硬件签名与固定 SHA-256（`UsbipWin2.psd1`）；客户端打开外部链接前均通过显式 `https://` 白名单校验。

## 报告安全漏洞

如发现安全问题，请通过 GitHub 仓库的 **[私密漏洞报告（Private Vulnerability Reporting）](https://github.com/BourbonJin/PodMotion/security/advisories/new)** 渠道提交，请勿直接公开创建 Issue。上传日志前可使用客户端内置的「脱敏诊断」功能自动隐去蓝牙 MAC 地址与私人设备名称。
