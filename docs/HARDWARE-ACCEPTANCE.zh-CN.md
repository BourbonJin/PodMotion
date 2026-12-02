# 真机切换、热更新与重启验收清单

[English](HARDWARE-ACCEPTANCE.md) | **简体中文** · [返回主页说明](../README.zh-CN.md)

---

本清单面向 Windows 11 x64 物理蓝牙控制器切换、就地升级、重启枚举与原厂驱动恢复验收。首次切换前建议准备有线键盘和鼠标，并确认 **Secure Boot 开启**、**TestSigning 关闭**。

---

## 1. 推荐方式：图形向导安装与无损升级

验证首次安装前，运行只读检查记录 `PodMotionRadio`、当前蓝牙驱动与 `usbip-win2` 初始状态（`Setup-PodMotionRadio.ps1 -Action Status` 与 `PodMotionRadioSetup.exe list-adapters`）。

1. 运行 `PodMotion-Setup-x64.exe`（自动匹配简体中文或英文界面）。
2. 确认单个 USB 蓝牙控制器会自动选定并跳过选卡页，多块时需要显式选择，找不到时可以重新检测；升级已安装的 PodMotion 时确认沿用原控制器。
   - 首次安装时可按确认页提示暂时断开蓝牙耳机、音箱等音频设备，减少音频连接占用控制器导致的重启。
   - 缺少 `usbip-win2` 时，观察向导显示「准备蓝牙驱动」并在后台安装经校验的基础文件及客户端驱动；若系统要求重启，按向导提示重启后重跑安装器。
3. 启动 `PodMotion.exe`，连接已配对的 AirPods，点击「开始采样」验收立体声音频与 ~50 Hz 姿态流；执行 **4 点顺序俯仰校准（`平视 → 抬头 → 低头 → 回正`）** 并确认回中后水平转头无俯仰/侧倾串轴。
4. 退出客户端再启动，确认已成功采样的同一副耳机可以自动开始。
5. 首装和覆盖升级后分别运行 `sc.exe qc PodMotionRadio`，确认 `START_TYPE` 为 `2 AUTO_START`。重启 Windows，确认桌面蓝牙快速拉起且打开 `PodMotion.exe` 即可正常开始采样。
6. 打开卸载程序并取消，确认 PodMotion 后台和适配器驱动仍可用；再次执行完整卸载后，核对原厂蓝牙驱动已完整恢复。

---

## 2. 免安装 ZIP 命令行部署与热更新

```powershell
# 查看当前服务、备份与物理蓝牙状态（只读）
powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action Status
.\PodMotionRadioSetup.exe list-adapters

# 校验/安装签名 usbip-win2 并安装后台服务
powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action InstallUsbip
powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action Install

# 日常迭代秒级保留 WinUSB 绑定热更新（控制码 128）
powershell -ExecutionPolicy Bypass -File .\Setup-PodMotionRadio.ps1 -Action Update
```

---

## 3. 紧急恢复原厂蓝牙与完整卸载

- **一键恢复原厂蓝牙**：运行桌面或开始菜单的 **PodMotion - Restore OEM Bluetooth**（`PodMotionRestore.exe`），或双击 `EmergencyRestoreBluetooth.bat` / 运行 `Setup-PodMotionRadio.ps1 -Action EmergencyRestore`。
- **完整卸载**：安装向导版直接在 Windows「已安装的应用」中卸载 `PodMotion`；免安装版在管理员 PowerShell 运行 `Setup-PodMotionRadio.ps1 -Action Uninstall`。
