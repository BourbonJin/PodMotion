# 开发指南（macOS / Linux / Windows）

[English](DEVELOPMENT.md) | **简体中文** · [返回主页说明](../README.zh-CN.md)

---

- 系统架构、进程权限边界与协议格式：[架构说明](ARCHITECTURE.zh-CN.md)
- 真机切换、热更新与恢复操作清单：[真机验收清单](HARDWARE-ACCEPTANCE.zh-CN.md)

---

## 1. 构建与测试目标

全部 C++ 目标统一开启 `-std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror` 严格零警告编译。

```sh
# 1. 本机单元测试（姿态、JSON 遥测、隐私脱敏、白名单、USB/IP、HCI 旁路与 Link 并发）
make CXX=clang++ test

# 2. AddressSanitizer + UndefinedBehaviorSanitizer
make CXX=clang++ sanitize

# 3. ThreadSanitizer 并发竞争检查
make CXX=clang++ tsan

# 4. 确定性变异模糊测试（默认 200,000 轮）
make CXX=clang++ fuzz

# 5. 编译全部 Windows x64 可执行文件（PodMotion / Probe / Restore / Radio / Setup / Service）
make -B all radio radio-fixture radio-setup radio-manager
```

在装有 LLVM-MinGW `20261117`（Clang 23.1.6）与 Inno Setup 6.5.2 或更高版本的 Windows 11 环境运行 `mingw32-make windows-test` 与 `mingw32-make installer`，会自动执行管道集成与安装回滚测试、校验上游 `usbip-win2` 微软签名与 SHA-256，产出 `build/PodMotion-win64.zip`、`build/PodMotion-Setup-x64.exe` 与 `build/PodMotion-SHA256SUMS.txt`。

---

## 2. 核心源码索引

| 功能领域 | 源码位置 |
| --- | --- |
| 应用元数据、脱敏诊断、实时后台状态契约与多协议 UDP 遥测 | [src/app_metadata.hpp](../src/app_metadata.hpp)、[src/backend_status.hpp](../src/backend_status.hpp)、[src/udp_telemetry.hpp](../src/udp_telemetry.hpp) |
| SensorDataWX 姿态解码、电量通知、AAP 请求白名单 | [src/motion.hpp](../src/motion.hpp)、[src/battery.hpp](../src/battery.hpp)、[src/aap_requests.hpp](../src/aap_requests.hpp) |
| 四元数重力对齐回中、偏航零偏抑制、4 步快速俯仰校准 | [src/head_pose.hpp](../src/head_pose.hpp)、[src/yaw_drift.hpp](../src/yaw_drift.hpp)、[src/pitch_calibration.hpp](../src/pitch_calibration.hpp)、[src/calibration_session.hpp](../src/calibration_session.hpp) |
| 管道安全通信与实时 UDP 分发桥接 | [src/tracker.hpp](../src/tracker.hpp)、[src/tracker.cpp](../src/tracker.cpp)、[src/probe.cpp](../src/probe.cpp) |
| Direct2D 矢量界面、中英双语、原子配置存储、托盘与外设热键 | [src/client.cpp](../src/client.cpp)、[src/client_d2d.hpp](../src/client_d2d.hpp)、[src/client_theme.hpp](../src/client_theme.hpp)、[src/client_i18n.hpp](../src/client_i18n.hpp)、[src/client_config.hpp](../src/client_config.hpp)、[src/client_storage.cpp](../src/client_storage.cpp)、[src/client_tray.hpp](../src/client_tray.hpp)、[src/joystick_hotkey.cpp](../src/joystick_hotkey.cpp) |
| 蓝牙控制器分类策略与 USB/IP / HCI / AAP 协议栈 | [src/adapter_quirks.hpp](../src/adapter_quirks.hpp)、[src/usbip.hpp](../src/usbip.hpp)、[src/radio_aap.hpp](../src/radio_aap.hpp)、[src/radio_hci.hpp](../src/radio_hci.hpp) |
| WinUSB 物理转发、服务监督、网卡自动枚举与恢复工具 | [src/radio.cpp](../src/radio.cpp)、[src/radio_manager.cpp](../src/radio_manager.cpp)、[src/radio_setup.cpp](../src/radio_setup.cpp)、[src/restore_tool.cpp](../src/restore_tool.cpp)、[Setup-PodMotionRadio.ps1](../Setup-PodMotionRadio.ps1) |
| 中英双语 Inno Setup 安装向导与资源清单 | [installer/PodMotion.iss](../installer/PodMotion.iss)、[installer/ChineseSimplified.isl](../installer/ChineseSimplified.isl)、[resources/](../resources) |

---

## 3. 本地模拟管道与真机热更新

- **运行本地模拟耳机管道**：启动 `build\radio_fixture.exe`，在设置 `$env:PODMOTION_ALLOW_USER_RELAY = '1'` 的终端运行 `PodMotionProbe.exe` 或 `PodMotion.exe` 即可免硬件联调 50 Hz 姿态流与双路 UDP 输出。
- **保留 WinUSB 绑定热更新后台**：在管理员 PowerShell 运行 `powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action Update -BackendSource .\build`。
