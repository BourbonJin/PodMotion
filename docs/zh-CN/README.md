<img src="../assets/logo.svg" alt="PodMotion Logo" width="76" align="left" />

# PodMotion · AirPods 实时空间姿态传感器与遥测中枢

<br clear="left" />

[![Build and Test](https://github.com/BourbonJin/PodMotion/actions/workflows/ci.yml/badge.svg)](https://github.com/BourbonJin/PodMotion/actions/workflows/ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/BourbonJin/PodMotion?label=release)](https://github.com/BourbonJin/PodMotion/releases/latest)
[![Platform](https://img.shields.io/badge/platform-Windows%2010%20%2F%2011%20x64-0B0B0D)](https://github.com/BourbonJin/PodMotion/releases/latest)
[![Kernel Security](https://img.shields.io/badge/TestSigning-OFF%20%7C%20Signed%20Drivers%20Only-10B981)](#安全模型与恢复保障)
[![License: GPL-3.0-only](https://img.shields.io/badge/license-GPL--3.0--only-blue.svg)](../../LICENSE)

[English](../../README.md) | **简体中文** · [常见问题 FAQ](FAQ.md) · [硬件兼容说明](../ADAPTERS.md) · [系统架构](../ARCHITECTURE.md) · [下载发行版](https://github.com/BourbonJin/PodMotion/releases)

---

让一副 AirPods 直接连接 Windows 10（2004+）/ Windows 11 x64，**同时保持系统立体声音频输出与 50 / 60 / 100 Hz 实时三维头部姿态解算**（重力对齐欧拉角 Yaw / Pitch / Roll、可选 Z 轴 6-DOF 探身位移 `pos_cm`、校准后相对四元数、原始传感器四元数及电量遥测），通过本地可配置 UDP 接口赋能泛 PC 模拟游戏视角头瞄、3D 空间音频混音、VTuber 动捕、无障碍交互与创意硬件开发。

- **零外部中转设备**：日常运行仅需这一台 Windows 10/11 电脑，无需 iPhone / Mac 局域网转发。
- **全程零未签名内核驱动（测试模式保持关闭、兼容 Secure Boot）**：物理蓝牙接口绑定微软内置签名的 `WinUSB`（`winusb.inf`），虚拟蓝牙挂载使用经 SHA-256 与 Authenticode 校验的微软 WHLK 认证签名开源 [`usbip-win2 0.9.8.1`](https://github.com/vadimgrn/usbip-win2)（固定 `--receive-mode low-latency` 低延迟抗蓝屏路径）。
- **高精度抗漂移与内置 S 曲线配置**：内置四元数赤道消抖（`w ≈ 0`）、基于耳机硬件 `ts1` 晶振的 `12.0 s` 汉宁窗 WLS 温漂估计、抗呼吸正前自愈以及经过实战调校的渐进 S 曲线 OpenTrack 默认配置。
- **两种 UDP 格式与可选 OpenTrack 桥接**：PodMotion 按所选模式发送 48 字节二进制、UTF-8 JSON 或双路并发报文。游戏头瞄可使用独立启动的 OpenTrack 接收二进制姿态，非游戏场景无需安装 OpenTrack。
- **中英双语安装向导与常驻透明转发**：`PodMotion-Setup-x64.exe` 自动使用唯一检测到的 USB 蓝牙控制器，检测到多块才显示选卡页；另提供便携版 `PodMotion-win64.zip`。日常用完直接点右上角 `×` 退出客户端即可，**无需恢复原厂驱动**，普通蓝牙听歌与外设照常使用。

---

## 典型应用场景

1. **模拟飞行 / 驾驶 / 泛 PC 游戏头瞄（700+ 款支持 TrackIR / FreeTrack 的游戏）**：微软模拟飞行（MSFS 2020/2024）、欧洲卡车模拟 2（ETS2）、DCS World、星际公民、精英危险、战争雷霆、武装突袭、神力科莎等。
2. **空间音频与双耳混音监听（Spatial Audio / DAW）**：为 Reaper、Cubase、Nuendo、Waves Nx、DearVR 等空间音频工作流提供低延迟头部旋转遥测。
3. **虚拟形象动捕与创意开发**：供 Python、Node.js、Rust、C#、Unity、Unreal、TouchDesigner、VTube Studio 插件或颈椎姿态工具直接订阅实时 UDP JSON 传感器包。

---

## 硬件兼容性分级（`v0.3.9`）

| 硬件模块 | 支持等级 | 型号范围 | 说明 |
| --- | --- | --- | --- |
| **USB 蓝牙控制器** | **已真机验证** | MediaTek 复合接口（`0489:E111&MI_00`、AzureWave MT7921 `13D3:3563&MI_00`）、Intel AX201（`8087:0026`）、Realtek RTL8922AE Wi-Fi 7（`13D3:3617`） | 已完成全流程闭环验证（免重启在线激活、重启冷启动、`50 / 60 / 100 Hz` 姿态 + A2DP 立体声、`&MI_00` 专属 `DeviceInterfaceGUIDs` 自动注册、MediaTek `0xFC38` 休眠拦截、Intel/Realtek 完整 SCO 描述符导出与驱动原生启动、热更新、一键恢复原厂驱动）。 |
| **USB 蓝牙控制器** | **实验性支持** | 其他 Intel（`8087:*`，含 AX200/AX210/AX211/BE200）、Realtek（`0BDA:*`）、MediaTek（`0E8D:*`、`04CA:*`、`13D3:*`）及 CSR/Broadcom/Qualcomm 标准 `Class E0 / SubClass 01 / Prot 01` 接口 | 兼容 `&MI_xx` 复合接口与单节点 USB 蓝牙控制器，支持蓝牙 SIG `0x0046` 动态 MediaTek 兜底、系统内置 `bth.inf` 恢复及 Windows 10（2004+）/ Windows 11 x64；首次切换前建议备好有线键鼠。 |
| **AirPods / 耳机** | **已真机验证** | AirPods 5（Apple PID `0x2030`）、AirPods Pro 3（`0x2027`）、AirPods 4（主动降噪版 `A3057`） | AirPods 5 自动命中 `SensorDataWX` 服务 `15`；AirPods Pro 3（兼容播放音频时的紧凑 `field 3` 封装）与 AirPods 4（ANC）默认命中服务 `16`（支持 `50 / 60 / 100 Hz` 三档切换与电量遥测）。 |
| **AirPods / 耳机** | **实验性支持** | AirPods 3 / AirPods Pro 1 / AirPods Max（`RemoteHID 0x0800`）、AirPods Pro 2、AirPods 4 标准版、Beats Fit Pro | 内置 H2 `SensorDataWX` 服务号自动回退（`16 -> 15 -> 14 -> 6`）并按设备记忆，同时支持 H1 耳机 Apple `RemoteHID (0x0800)` `devmotion6` 自动发现（`2582` 字节 L2CAP MTU）。 |

欢迎测试其他蓝牙网卡或 AirPods 型号后通过 [硬件兼容性反馈模板](https://github.com/BourbonJin/PodMotion/issues/new?template=adapter-report.yml) 提交脱敏报告，详情见 [蓝牙适配器说明](../ADAPTERS.md)。

---

## 快速安装与使用

### 1. 运行图形安装向导（推荐）

1. 从 [Releases](https://github.com/BourbonJin/PodMotion/releases/latest) 下载并运行 `PodMotion-Setup-x64.exe`（可按需对照 `PodMotion-SHA256SUMS.txt` 校验哈希）。有多块 USB 蓝牙控制器时，选择要使用的一块；未检测到控制器时，检查 Windows 蓝牙后点击「重新检测」。
2. 启动 `PodMotion.exe`（支持 **中英双语一键实时切换** 与 **深色石墨 / 浅色纸感 / 跟随系统** 三态主题；最小化 `—` 自动缩入系统托盘，点击右上角 `×` 默认直接停止采样并退出）。
3. 戴上已在 Windows 蓝牙中配对连接的 AirPods，首次点击 **「开始采样」** 即可在主界面观察姿态并发送 UDP。成功采样后，下次启动会等待同一副耳机连接并自动开始，可在监视页取消等待。
4. **回中、采样率、校准与可选 Z 轴探身**：
   - 支持界面按钮回中、在「偏好」页自定义**键盘快捷键**（默认 `Ctrl+Shift+F11`）或**游戏手柄/摇杆/方向盘按键（支持点按回中与长按保持零位）**，可选温和立体声提示音；
   - 点击 **「俯仰校准」** 按 **4 点顺序引导（`平视 → 抬头 → 低头 → 回正`，约 8 秒，同屏实时预览姿态）** 完成一次佩戴俯仰轴标定，消除抬头/低头与水平转头时的串轴；
   - 在「偏好」页可实时切换 **`50 / 60 / 100 Hz`** 采样率（默认 `50 Hz`）、按需开启 **Z 轴 6-DOF 探身预设（`关闭 | 俯仰 | 锁存 | 混合`，默认关闭）**，或点击 **「检查更新」** 按需核对最新发行版。
5. **（可选）用 OpenTrack 做游戏头瞄**：在 PodMotion 的「输出」页选择「二进制」或「双路」，再点击 **「写入配置」**（自动生成经过实战调校的渐进 S 曲线、Accela 参数并清除 OpenTrack 手柄回中键以防双回中冲突；已有自定义曲线在更新端口时会被完整保留）。打开或重开 [OpenTrack](https://github.com/opentrack/opentrack/releases/latest)，选择 `PodMotion Head Tracking` 并点击「开始」。OpenTrack 2026.1.0 使用 UDP 时，先点「停止」再关闭可避开其退出断言（见 [opentrack#2130](https://github.com/opentrack/opentrack/issues/2130)）。

> **音频与麦克风提示**：Windows 可枚举 SCO 接口描述符，但当前蓝牙 USB 中继优先保障立体声音频播放与低延迟 AAP 姿态流，不转发 HFP 通话所需的等时语音数据（同时避免 Windows 将 AirPods 切入单声道低音质免提通话模式）。若游戏或语音软件强行调用 AirPods 免提麦克风可能导致立体声静音，建议在 Windows「声音 → 更多声音设置 → 录制」中**禁用 AirPods Hands-Free 麦克风**，语音通话请改用独立麦克风。

---

## 通用 UDP 遥测协议规范与 10 秒开发接入

切换到主界面顶栏 **「输出」** 页即可自由切换输出协议并直接在行内修改本地端口（实时生效，无需重连蓝牙）：

### 模式 A · 通用 JSON 传感器流（默认 `127.0.0.1:4243`）

每个 AAP 包可能包含多个 IMU 子帧，客户端取最新的有效姿态发送一行 UTF-8 JSON 数据报（约 250 字节）。在「偏好」中请求 `50 / 60 / 100 Hz` 后，可通过「复制诊断」对照请求、写入和实测间隔，详见[采样率与换耳说明](FAQ.md#4-俯仰校准偏航漂移与姿态表现)：

```json
{"app":"PodMotion","seq":1042,"t_ms":20840,"service":16,"euler_deg":{"yaw":12.45,"pitch":0.00,"roll":0.00},"pos_cm":{"x":0.00,"y":0.00,"z":0.00},"quat_rel":[0.00000,0.00000,-0.10843,0.99410],"quat_raw":[0.14210,0.05120,-0.69100,0.70680],"battery":{"left":85,"right":85,"case":null}}
```

`euler_deg` 和 `quat_rel` 表示同一校准姿态，包含俯仰串轴校正、四元数赤道消抖、`12.0 s` 汉宁窗 WLS 偏航漂移补偿、抗呼吸正前自愈、重力对齐回中和配置的侧倾反转；`pos_cm` 提供厘米级平移分量（`x`/`y` 固定为 `0.00`，`z` 在探身模式关闭时为 `0.00`，开启 `俯仰 / 锁存 / 混合` 预设时输出对应探身位移）。四元数按 `[x, y, z, w]` 排列。`quat_rel` 使用回中后的前、左、上坐标轴，旋转组合为 `Rz(-yaw) · Ry(-pitch) · Rx(roll)`。`quat_raw` 提供解码后的传感器姿态。`t_ms` 是从本次采样会话开始计算的毫秒数。

**Python 标准库零依赖接入示例**（也可在客户端点击「复制 Python 示例」一键获取）：

```python
import json, socket

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(("127.0.0.1", 4243))

while True:
    frame = json.loads(sock.recv(2048).decode("utf-8"))
    e = frame["euler_deg"]
    print(f"seq={frame['seq']} yaw={e['yaw']:+.1f} pitch={e['pitch']:+.1f} roll={e['roll']:+.1f}")
```

### 模式 B · OpenTrack 二进制协议（默认 `127.0.0.1:4242`）

每次输出 48 字节小端 IEEE-754 `double[6]`：`[0.0, 0.0, z_cm, yaw_deg, pitch_deg, roll_deg]`（Z 轴探身默认关闭，`z_cm = 0.0`）。

---

## 安全模型与恢复保障

- **本机环回隔离与零后台联网**：后台 USB/IP 仅接受本机 Windows `System` 内核进程（`PID 4`）连接并在导入后立即关闭监听端口；命名管道 `\\.\pipe\PodMotion.Radio.Aap` 拒绝远端访问、强制校验服务端属主为 `SYSTEM`/`Administrators` 并执行 `aap::allowed_request` 上行报文白名单过滤；UDP 遥测仅发往 `127.0.0.1`。软件无任何自动后台外联（仅在用户主动点击「偏好 → 检查更新」时向 GitHub Releases 发起单次 HTTPS 版本查询）。
- **一键恢复原厂蓝牙驱动**：后台服务内置启动稳态看门狗自动回滚；日常也可随时打开开始菜单或桌面的 **PodMotion - Restore OEM Bluetooth**（`PodMotionRestore.exe`）一键恢复系统原厂蓝牙驱动。
- **中断与重启**　首次接管前服务已设为自动启动。首次安装中断或接管连续失败三次会触发原厂恢复。若恢复提示重启，请保留备份，重启 Windows 后再次执行原操作以核验驱动。
- **完整卸载**：在 Windows「已安装的应用」中卸载 `PodMotion`，向导会自动还原原厂蓝牙驱动及隔离前的系统状态。

---

## 开源许可、商业双许可与文档导航

- **开源许可证（`GPL-3.0-only`）**：自 `v0.3.8` 起，PodMotion 基于 **[GNU General Public License v3.0 only (`GPL-3.0-only`)](../../LICENSE)** 开源免费发布（`<= v0.3.7` 历史标签维持其原发布条款）。任何复制、移植、链接或随安装包捆绑分发 PodMotion 源码、可执行文件、后台蓝牙服务、蓝牙 USB/IP 分流架构、网卡兼容策略、AAP / `RemoteHID` 解码器及姿态防漂移算法的衍生作品或发行包，在分发时均须严格遵循 `GPL-3.0-only` 协议开放完整对应源码。
- **外部独立 UDP 消费端豁免说明**：由终端用户独立安装并通过标准本机 UDP 套接字（`127.0.0.1:4242` 二进制或 `127.0.0.1:4243` JSON）接收遥测数据的外部独立软件（如 OpenTrack、模拟游戏、DAW 音频宿主及用户自有脚本）属于独立程序间的标准网络通信，不受 `GPL-3.0` 传染限制。
- **商业双许可声明（Commercial Dual-Licensing）**：如需在闭源商业软件、付费工具安装器、硬件配套驱动或商业空间音频/模拟产品中内嵌、移植或捆绑分发 PodMotion 技术方案与运行时组件（免除 `GPL-3.0` 开源传染义务），须向著作权人（[BourbonJin](https://github.com/BourbonJin)）获取独立商业授权，详见 [COMMERCIAL.md](../../COMMERCIAL.md)。
- **文档导航**：[常见问题 FAQ](FAQ.md) · [English FAQ](../FAQ.md) · [系统架构](../ARCHITECTURE.md) · [开发与编译指南](../DEVELOPMENT.md) · [真机验收清单](../HARDWARE-ACCEPTANCE.md) · [蓝牙适配器说明](../ADAPTERS.md) · [改动记录](../../CHANGELOG.md) · [安全说明](../../SECURITY.md) · [贡献指南](../../CONTRIBUTING.md) · [第三方许可证声明](../../THIRD-PARTY-NOTICES.txt)

> 商标声明：Apple、AirPods、AirPods Pro、AirPods Max 与 Beats 是 Apple Inc. 的注册商标。本项目为独立开源传感器工具，与 Apple Inc. 无任何关联、赞助或背书关系。
