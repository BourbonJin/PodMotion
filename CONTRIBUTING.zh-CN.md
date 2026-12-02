# 贡献与硬件兼容性反馈

[English](CONTRIBUTING.md) | **简体中文** · [返回主页说明](README.zh-CN.md)

---

开发环境、跨平台测试和 Windows 打包命令见 [开发指南](docs/DEVELOPMENT.zh-CN.md)。共享姿态数学、UDP 遥测编码与协议解析代码在 macOS、Linux 或 Windows 上均可直接执行离线单测：

```sh
make CXX=clang++ test
make CXX=clang++ sanitize
make CXX=clang++ tsan
make CXX=clang++ fuzz
```

涉及物理蓝牙驱动切换、Windows 服务监督和安装向导的修改应在备有有线键鼠及恢复条件的 Windows 11 x64 测试机验证（见 [真机验收清单](docs/HARDWARE-ACCEPTANCE.zh-CN.md)）。

## 提交硬件兼容性报告

Intel、Realtek、MediaTek 和其他标准 USB Classic HCI 控制器已支持通过图形安装向导 `PodMotion-Setup-x64.exe` 自动检测并选择验证。提交新的蓝牙控制器或 AirPods 固件兼容反馈时，欢迎使用 **[硬件兼容性 Issue 模板](https://github.com/BourbonJin/PodMotion/issues/new?template=adapter-report.yml)**（中英文均可），并使用客户端内置的「脱敏诊断」功能生成不含私人蓝牙地址的摘要：

```text
PodMotion 版本或提交号：
Windows 11 版本、系统内部版本号与 Secure Boot 状态：
蓝牙控制器厂商、型号、USB VID:PID 与接口号：
OEM 驱动版本、usbip-win2 版本：
耳机型号、耳机固件版本、实际命中的 AAP 服务号 (16 / 14 / 6)：
测试结果（安装、重启、热更新、回滚、立体声音频、三轴姿态、入盒重连）：
实测帧率 (Hz) 与最长帧间隔 (ms)：
脱敏诊断摘要：
```
