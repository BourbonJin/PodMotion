# 系统架构与安全边界说明

[English](ARCHITECTURE.md) | **简体中文** · [返回主页说明](../README.zh-CN.md)

---

AirPods 在 Apple 生态外通过蓝牙 Classic L2CAP `PSM 0x1001`（Apple Accessory Protocol，简称 AAP）传输 `SensorDataWX` 空间姿态四元数和电量通知。Windows 原生蓝牙协议栈在耳机连接后独占底层控制器，未向普通用户态应用开放已配对设备上的自定义 `0x1001` L2CAP 通道。

为了在**保持 Secure Boot 开启、关闭测试模式、且无需未签名内核驱动**的前提下同时获得系统立体声音频与 ~50 Hz 实时空间姿态，PodMotion 采用 **WinUSB + WHLK 签名 `usbip-win2` + 用户态 HCI/ACL 旁路复用** 架构。

---

## 1. 数据流与组件职责

```text
AirPods (Classic Bluetooth: A2DP 立体声 + AAP L2CAP 0x1001)
   │
   ▼ 物理 USB 端点 (Control / Event Interrupt IN / ACL Bulk IN & OUT)
[winusb.sys] ── Windows 系统内置微软签名驱动
   │
   ▼ WinUSB 用户态句柄
[PodMotionRadio.exe] (由 PodMotionRadioService.exe 以 SYSTEM 身份监督运行)
   ├─► 标准 HCI/ACL 流量 ──► 本机 TCP 127.0.0.1 (仅允许 PID=4 内核连接)
   │                            │
   │                            ▼
   │                     [usbip2_ude.sys] (上游 WHLK 微软认证签名驱动)
   │                            │
   │                            ▼
   │                     Windows 原生蓝牙协议栈 & 音频子系统 (立体声播放)
   │
   └─► 私有 L2CAP 0x1001 ──► 本地命名管道 \\.\pipe\PodMotion.Radio.Aap
                                │
                                ▼
                         [PodMotion.exe / PodMotionProbe.exe] (普通用户权限)
                                │ 四元数解码 → 重力对齐回中 → 零偏抑制与快速俯仰轴校准
                                ├─► UDP 127.0.0.1:4242 (48 字节 double[6]) ──► [OpenTrack 可选联动 / 模拟游戏]
                                └─► UDP 127.0.0.1:4243 (UTF-8 JSON 遥测流) ──► [Python / Unity / 空间音频 / 动捕]
```

---

## 2. 进程权限与本地接口契约

| 接口 / 边界 | 监听方 | 访问控制与防滥用机制 |
| --- | --- | --- |
| `%ProgramFiles%\PodMotion Backend` | `PodMotionRadioService.exe` (`SYSTEM`) | 安装脚本拒绝重解析点，ACL 锁定仅 `SYSTEM` 与 `Administrators` 可写，原子写入绑定 PID 的 `runtime-status.ini`，并在安装与回滚时校验 OEM INF 及 `usbip-win2` 组件固定 SHA-256。 |
| `127.0.0.1:<动态端口>` (USB/IP) | `PodMotionRadio.exe` | 绑定环回地址并启用 `SO_EXCLUSIVEADDRUSE`；通过 `GetExtendedTcpTable` 校验对端套接字属主必须为 `PID 4`（Windows `System` 内核进程），导入握手完成后立即关闭监听套接字。 |
| `\\.\pipe\PodMotion.Radio.Aap` | `PodMotionRadio.exe` | 延迟至虚拟 USB 完成 `SET_CONFIGURATION` 或首条 HCI 指令后创建；启用 `FILE_FLAG_FIRST_PIPE_INSTANCE` 与 `PIPE_REJECT_REMOTE_CLIENTS`，SDDL 仅允许 `SYSTEM`、`Administrators` 与本机交互式登录用户（`IU`）。客户端开启 `SECURITY_IDENTIFICATION` 并校验管道属主；服务端执行严格的 `aap::allowed_request` 白名单过滤。 |
| `127.0.0.1:<可配端口>` (UDP 遥测) | 下游本地消费者 | 零堆分配编码器，支持发送 48 字节小端 `double[6]`（默认 `:4242`）、单行 UTF-8 JSON 姿态数据包（默认 `:4243`）或双路并发输出。 |
