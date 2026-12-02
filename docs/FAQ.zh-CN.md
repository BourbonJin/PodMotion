# PodMotion · 常见问题解答（FAQ）

[English](FAQ.md) | **简体中文** · [返回主页说明](../README.zh-CN.md)

---

## 目录

1. [工作原理、驱动签名与安全性](#1-工作原理驱动签名与安全性)
2. [硬件兼容性（蓝牙适配器与 AirPods 型号）](#2-硬件兼容性蓝牙适配器与-airpods-型号)
3. [立体声音频、麦克风与蓝牙外设](#3-立体声音频麦克风与蓝牙外设)
4. [俯仰校准、偏航漂移与姿态表现](#4-俯仰校准偏航漂移与姿态表现)
5. [OpenTrack 游戏联动与开发者 UDP 接入](#5-opentrack-游戏联动与开发者-udp-接入)
6. [版本升级、应急恢复与排障](#6-版本升级应急恢复与排障)

---

## 1. 工作原理、驱动签名与安全性

### 日常运行需要 iPhone、iPad 或 Mac 在旁边转发吗？
**不需要。** PodMotion 完整运行在一台 Windows 11 x64 电脑上，AirPods 直接与本机 Windows 蓝牙配对通信，无需任何手机 App 或局域网中转设备。

### 为什么 PodMotion 需要接管 USB 蓝牙控制器，而不能直接调用系统蓝牙 API？
AirPods 的实时传感器姿态（`SensorDataWX`）与精细电量通知运行在经典蓝牙 **L2CAP `PSM 0x1001`**（Apple Accessory Protocol，简称 AAP）通道上。Windows 11 自带的蓝牙协议栈（`bthport.sys`）独占控制底层控制器，并未向用户态开放自定义厂商 L2CAP PSM 套接字接口。

PodMotion 采用纯用户态无损分流架构解决这一限制：
1. 将选定的物理 USB 蓝牙接口绑定至 Windows 11 内置微软签名的 **`WinUSB`**（`winusb.inf`）；
2. 由后台服务通过本机环回 **`usbip-win2`** 将虚拟蓝牙接口重新挂载回 Windows 原生蓝牙协议栈；
3. Windows 照常原生驱动 **A2DP 立体声音频播放**与蓝牙配对，同时 `PodMotionRadio` 在用户态分流出 `PSM 0x1001` 传感器帧，经受保护的本地命名管道（`\\.\pipe\PodMotion.Radio.Aap`）送达桌面客户端。

### 需要关闭主板 Secure Boot 或开启 Windows 测试模式（TestSigning）吗？
**完全不需要。** 请始终保持 **Secure Boot 开启**、**测试签名关闭**：
- 物理 USB 接口仅绑定 Windows 11 系统自带的微软签名 `winusb.sys`；
- 虚拟 USB 挂载使用经微软 WHLK 硬件认证签名的开源驱动 [`usbip-win2 0.9.8.1`](https://github.com/vadimgrn/usbip-win2)，安装前自动强制核验固定 SHA-256 哈希与微软数字签名。

PodMotion 安装包已包含这套 USB/IP 依赖。已安装且通过校验时会直接复用；否则在「准备蓝牙驱动」步骤后台安装基础文件与客户端驱动，无需选择 USB/IP 的 GUI、SDK 或调试符号。

### 首次双击 `PodMotion-Setup-x64.exe` 时，为什么 Windows SmartScreen 提示“Windows 已保护你的电脑”？
PodMotion 调用的**所有内核态驱动**（`winusb.sys` 与 `usbip-win2`）均具备微软官方硬件签名；而开源构建的用户态安装程序 `.exe` 目前由 GitHub Actions 自动编译打包，暂未附加付费商业 EV 代码签名证书，因此在累计足够下载信誉前可能触发 SmartScreen 未知发布者提示。

请务必仅从官方 [`github.com/BourbonJin/PodMotion/releases`](https://github.com/BourbonJin/PodMotion/releases) 下载安装包，并可通过 PowerShell 核对随附 `PodMotion-SHA256SUMS.txt` 中的哈希值后点击「更多信息 -> 仍要运行」：

```powershell
Get-FileHash -Algorithm SHA256 .\PodMotion-Setup-x64.exe
```

### PodMotion 会联网上传数据或泄露蓝牙 MAC 地址吗？
**绝不会。**
- 后台环回 USB/IP 仅监听 `127.0.0.1`，仅接受 Windows 内核 `System` 进程（`PID 4`）单次挂载并在导入完成后立即关闭监听端口；
- 命名管道 `\\.\pipe\PodMotion.Radio.Aap` 拒绝任何远程网络访问，强制校验服务端属主为 `SYSTEM` / `Administrators`，并对上行指令执行严格的 `aap::allowed_request` 白名单过滤；
- UDP 姿态报文仅发往本机 `127.0.0.1`；
- 客户端内置的「复制诊断」按钮会自动将蓝牙 MAC 脱敏为 `XX:XX:XX:XX:XX:XX` 并隐去私人设备名称。

---

## 2. 硬件兼容性（蓝牙适配器与 AirPods 型号）

### 支持哪些蓝牙网卡？主板自带的板载 Wi-Fi + 蓝牙网卡可以用吗？
绝大多数台式机主板和笔记本搭载的 M.2 无线网卡（如 **Intel AX200 / AX201 / AX210 / AX211 / BE200**、**联发科 MediaTek MT7921 / MT7922 / RZ608 / RZ616**、**瑞昱 Realtek RTL8852** 等），其 Wi-Fi 走 PCIe/CNVi 总线，而**蓝牙部分在硬件电气层走的是主板内部 USB 2.0 通道**。安装向导可以自动检测这类蓝牙控制器，只有一块时直接使用，有多块时再请你选择。

| 支持等级 | 控制器类型 | 当前说明 |
| --- | --- | --- |
| **已真机验证** | MediaTek 复合蓝牙（`USB\VID_0489&PID_E111&MI_00`） | 已在 Windows 11 24H2–26H2 完成真机全流程闭环验证（含 `HCI 0xFC38` 选择性挂起断连防护）。 |
| **实验性支持** | 标准 USB Classic HCI 控制器（`Intel 8087:*`、`Realtek 0BDA:*`、`MediaTek 0E8D:*` 及 `Class E0 / SubClass 01 / Prot 01` 接口） | 通过 `standard_hci` 通用策略支持，可直接在安装向导下拉框选定验证。 |

> **实用建议 —— 独立 USB 蓝牙接收器方案**：如果本机板载蓝牙同时连接着主力蓝牙键鼠，也可以插一枚二三十元的独立 USB 蓝牙 5.x 适配器，在安装向导中**仅选中这枚外接适配器**专门连接 AirPods，让主板原有蓝牙键鼠完全不受影响。

### 支持哪些型号的 AirPods？
- **已真机验证**：**AirPods Pro 3**（蓝牙 PID `0x2027`，默认命中 AAP 服务 `16`，稳定 ~50 Hz）。
- **实验性支持（内置自动探测回退）**：**AirPods Pro 1 / 2 代**、**AirPods 3 / 4 代**、**AirPods Max**、**Beats Fit Pro** 等内置空间音频陀螺仪的型号。程序内置 `16 -> 14 -> 6` 服务号自动回退并按耳机记忆。
- **不支持**：不具备头部追踪 IMU 硬件的早期 AirPods 1 / 2 代及普通蓝牙耳机。

---

## 3. 立体声音频、麦克风与蓝牙外设

### 开启姿态采样时，游戏和系统立体声音频能正常播放吗？
**完全正常。** 系统立体声（A2DP）与 ~50 Hz 三维姿态流在同一条蓝牙连接上并行工作，无需牺牲立体声音质。

### 为什么在 Discord、SRS 或语音会议中无法使用 AirPods 自带的麦克风？
这是有意为之的架构取舍：`PodMotionRadio` 转发控制端点、HCI 事件中断端点与双向 ACL 批量端点，**未转发 HFP 通话所需的等时（Isochronous）语音端点**：
1. 确保高码率立体声音频与 50 Hz 传感器帧具备稳定低抖动的传输时序；
2. 避免游戏或语音软件一旦枚举录音设备，就触发 Windows 将 AirPods 强制切入低采样率单声道「免提通话模式（Hands-Free Telephony）」导致游戏背景音变糊。

语音开黑或联机通话时，请在 Windows「系统 -> 声音 -> 输入」中选用独立桌面麦克风、领夹麦或摄像头麦克风。

### 安装切换时会影响同一块网卡上的蓝牙鼠标或键盘吗？
物理蓝牙驱动首次切换或恢复期间，挂载在该控制器上的蓝牙外设会短暂重连（约 2–5 秒）；虚拟适配器就绪后即可恢复工作。**首次安装或调试时，建议始终备好有线鼠标和键盘**，以防切换瞬间需要确认弹窗。

---

## 4. 俯仰校准、偏航漂移与姿态表现

### 为什么校准前抬头/低头会轻微带动横滚（Roll）或偏航（Yaw）变化？
AirPods 佩戴在耳道内时存在自然生理倾角，传感器原始坐标轴与人体头部的正前/左右解剖轴并不完全重合。

在主界面「监视」页点击 **「俯仰校准」**，按底部 **4 个顺序圆点（`平视 → 抬头 → 低头 → 回正`，约 8 秒）** 完成停稳采样（同屏实时显示校准前姿态角，每完成一步对应圆点变绿），程序会自动解算佩戴俯仰主轴并保存至 `%LOCALAPPDATA%\PodMotion\Client\sensor-axes.txt`（免安装便携模式为 `%LOCALAPPDATA%\PodMotion\sensor-axes.txt`），消除串轴耦合。

### 没有红外摄像头定位，长时间使用会出现水平偏航（Yaw）缓慢漂移吗？
AirPods 输出的是三自由度（3-DOF）惯性陀螺仪与重力融合四元数，不含外部光学绝对航向参考。PodMotion 通过三层机制抑制漂移影响：
1. **在线静止零偏估计（`yaw_drift.hpp`）**：检测到头部短暂静止时自动估计并抵消陀螺仪实时偏航零偏；
2. **重力对齐回中（`head_pose.hpp`）**：每次回中时利用当前重力向量重新正交化参考系，即使微仰或微倾时点击回中，水平转头也不会产生串轴歪斜；
3. **键盘 + 游戏手柄/飞行摇杆/方向盘一键回中**：在「偏好」页支持绑定全局键盘热键（默认 `Ctrl+Shift+F11`）或任意 HID 摇杆/油门/手柄按键，支持**点按立即回中**与**长按保持锁定零位（Hold-to-Center）**。

### PodMotion 支持六自由度（6-DOF）前后左右位移（X / Y / Z 平移）吗？
AirPods 硬件传感器仅上报 **三自由度旋转姿态（Yaw / Pitch / Roll）**；发往 OpenTrack 的 `double[6]` 二进制报文中前三项平移通道固定为 `0.0`。

---

## 5. OpenTrack 游戏联动与开发者 UDP 接入

### 必须安装 OpenTrack 才能使用 PodMotion 吗？
**不需要。** PodMotion 本身就是独立的本地 UDP 姿态传感器中枢。如果用于 Python 脚本、Unity / Unreal、TouchDesigner、DAW 空间音频混音或自定义桌面工具，直接在「输出」页切到 **JSON 模式（默认 `127.0.0.1:4243`）** 即可消费数据。

### 如何配置 OpenTrack 玩模拟飞行/驾驶游戏？为什么关闭 OpenTrack 前建议先点「停止」？
1. 下载安装 [OpenTrack](https://github.com/opentrack/opentrack/releases/latest)；
2. 在 PodMotion 顶栏 **「输出」** 页选择「二进制」或「双路」，确认二进制端口（默认 `4242`），点击 **「写入配置」**；
3. 打开（或重开）OpenTrack，在配置文件下拉框选择 **`PodMotion Head Tracking`**，点击「开始」即可在游戏中获得头瞄视角（可在 OpenTrack 的 Mapping 中按个人习惯调节灵敏度放大曲线与死区）；
4. **OpenTrack 2026.1.0 已知上游问题**：使用 UDP 输入源时，若未点「停止」直接关闭 OpenTrack 窗口，可能触发其上游退出断言弹窗（详见 [opentrack#2130](https://github.com/opentrack/opentrack/issues/2130)）。先点击 OpenTrack 内的「停止」再关闭窗口即可完全避开。

### 可以一边跑 OpenTrack 玩游戏，一边用自己的脚本读取 JSON 姿态吗？
**可以。** 在「输出」页切换至 **「双路」** 模式，PodMotion 会在每一帧同时向二进制端口（如 `4242`）和 JSON 端口（如 `4243`）发送姿态报文，两路端口均支持在 `1024–65535` 范围内行内直接修改并实时生效。

---

## 6. 版本升级、应急恢复与排障

### 升级新版本前需要先卸载旧版吗？
**不需要。** 直接双击运行新版 `PodMotion-Setup-x64.exe` 即可无损覆盖升级——向导会自动保留已绑定的 WinUSB 控制器、原厂驱动备份以及个人配置与校准文件。若电脑上有其他第三方 WinUSB 蓝牙接管工具占用了同一块控制器，请先退出并恢复原厂蓝牙后再安装 PodMotion。

### 为什么安装向导提示“需要重启 Windows 以完成激活 USB/IP 驱动”？
在从未安装过 `usbip-win2` 的机器上首次注册虚拟总线枚举器时，Windows 即插即用子系统偶发需要重启一次系统才能使签名总线驱动生效。按提示重启电脑后，再次双击运行 `PodMotion-Setup-x64.exe` 即可直接完成剩余绑定。

若在完成页看到激活物理蓝牙驱动的重启提示，安装已经完成。下次开机时，后台服务会继续准备蓝牙。首次安装前先断开蓝牙耳机、音箱等音频设备，可减少音频连接占用控制器而导致的重启。

### 如果蓝牙出现异常，或者不想用了，如何一键恢复原厂蓝牙驱动？
系统内置三层独立恢复机制：
1. **服务看门狗自动回滚**：后台启动时若连续 2.5 秒未能稳定就绪或连续异常，`PodMotionRadioService` 会自动置位 `rollback.flag` 并调用系统 PnPUtil 恢复备份的原厂 OEM 驱动；
2. **图形一键应急恢复**：随时打开开始菜单或桌面的 **PodMotion - Restore OEM Bluetooth**（`PodMotionRestore.exe`）确认即可恢复原厂蓝牙驱动（免安装版也可运行 `EmergencyRestoreBluetooth.bat`）；
3. **标准卸载自动还原**：在 Windows「设置 -> 应用 -> 已安装的应用」中卸载 `PodMotion`，卸载程序会自动还原原厂蓝牙驱动及隔离前的系统状态。

### 为什么点击窗口右上角 `×` 会直接退出，而不是缩到右下角托盘？
这是默认防驻留设计：点击右上角 **`×`** 会立即停止采样并干净退出进程；点击旁边的 **最小化 `—`** 则隐藏到系统托盘。如果你习惯点击 `×` 时继续驻留后台托盘，可在顶栏 **「偏好」** 页开启 **「关闭窗口时驻留托盘」**。
