# 项目改动记录

[English](CHANGELOG.md) | **简体中文** · [返回主页说明](README.zh-CN.md)

---

## 0.3.0 · PodMotion 空间姿态中枢、多协议 UDP 遥测、双主题仪表 UI 与快速引导向导（2026-12-02）

- **全栈发布 `PodMotion`**：提供桌面客户端 `PodMotion.exe`、命令行探针 `PodMotionProbe.exe`、系统后台服务 `PodMotionRadio` 与双语安装包 `PodMotion-Setup-x64.exe`，支持免卸载就地热更新与用户配置事务化原子持久化。
- **通用多协议可配置 UDP 姿态引擎**：基于零堆分配 `src/udp_telemetry.hpp`，支持运行期实时切换 `OpenTrack 6×double 二进制`、`通用 UTF-8 JSON 传感器流`（含序号、时间戳、欧拉角、校准相对四元数、原始四元数、服务号与电量）及**双路并发输出**，支持自定义端口；OpenTrack 作为可选游戏桥接项支持无损写入 `PodMotion Head Tracking.ini`（保留用户既有默认配置）。
- **Direct2D + DirectWrite 极简工程级桌面客户端**：基于 `src/client_d2d.hpp`、`src/client_theme.hpp` 与 `src/client_i18n.hpp` 构建紧凑 `540 × 440` DIP 矢量界面，支持**中英双语自动识别与顶栏一键免重启切换**、无偏色 Zinc 深色石墨 / 浅色纸感双主题、Windows 11 DWM 沉浸式标题栏、正交单色线框万向节准星、**4 点顺序变绿快速俯仰校准（`平视 → 抬头 → 低头 → 回正`，约 8 秒，同屏实时预览姿态）**及游戏手柄/摇杆 HID 回中热键（含长按保持零位）；内置一键复制 Python UDP 监听示例代码与脱敏诊断摘要，默认点击右上角 `×` 直接退出进程。
- **实时后台状态契约与开机秒级恢复**：引入绑定服务 PID 的 `runtime-status.ini` 实时状态协议、延迟管道开放、重启后虚拟蓝牙快速重挂恢复、开流未初始化全零四元数突跳过滤，以及中英双语物理蓝牙网卡自动识别安装向导与一键原厂蓝牙恢复工具 `PodMotionRestore.exe`。

## 0.2.0 · 纯签名用户态中继架构、安全加固与性能优化（2026-11-29）

- **零未签名内核驱动**：统一使用系统内置微软签名 `WinUSB`（`winusb.inf`）+ 微软 WHLK 签名 `usbip-win2 0.9.8.1`，全程保持 Secure Boot 开启、TestSigning 关闭。
- **管道防冒充与 AAP 指令白名单**：客户端以 `SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION` 打开本地管道并校验服务端属主为 `SYSTEM`/`Administrators`；服务端执行 `aap::allowed_request` 白名单过滤与 `PID 4` 内核专属环回挂载校验。
- **消除中继轮询抖动与 MediaTek `0xFC38` 睡眠断连修复**：改为常驻异步读加事件唤醒，禁用 WinUSB 选择性挂起并拦截 `0xFC38` 睡眠指令，支持控制码 `128` 保留驱动绑定热更新。
