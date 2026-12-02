# 蓝牙适配器与耳机兼容性说明

[English](ADAPTERS.md) | **简体中文** · [返回主页说明](../README.zh-CN.md)

---

## 1. 适配器分类策略（`src/adapter_quirks.hpp`）

| 类别 | 硬件标识 | 传输策略 | 当前状态 |
| --- | --- | --- | --- |
| **MediaTek 复合蓝牙接口** | `USB\VID_0489&PID_E111&MI_00` | `mediatek_composite`（注入 IAD 描述符、处理 `0xC2`/`0x42` 控制请求并拦截 `0xFC38` 睡眠断连指令） | **已真机验证** |
| **标准 USB Classic HCI 控制器** | Intel `8087:*`（含 AX200/AX201/AX210/BE200 板载 USB 蓝牙）、Realtek `0BDA:*`、MediaTek `0E8D:*` 及其他 `Class E0 / SubClass 01 / Prot 01` 接口 | `standard_hci`（提取控制、中断事件与双向 ACL 批量端点） | **实验性支持**（可直接通过安装向导 `PodMotion-Setup-x64.exe` 下拉列表自动识别选定，或向脚本传 `-AdapterInstance`） |

## 2. 已验证耳机与自动探测支持

- **AirPods Pro 3**（Apple 蓝牙 PID `0x2027`）：**已真机验证**。默认使用 `SensorDataWX` 服务 `16`（~50 Hz），支持三轴四元数姿态与左右耳/充电盒电量通知。
- **其他空间音频 AirPods / Beats 型号**（AirPods Pro 1/2、AirPods 3/4、AirPods Max、Beats Fit Pro）：**实验性支持**。客户端内置 AAP 服务 `16 -> 14 -> 6` 自动回退探测，并按耳机 MAC 记忆可用服务号。
- **早期 AirPods 1/2 代及无陀螺仪耳机**：不支持（硬件不含空间姿态 IMU）。

更多常见疑问请参阅 [常见问题解答 FAQ](FAQ.zh-CN.md)。

## 3. 提交硬件兼容报告

测试新的 USB 蓝牙控制器或其他 AirPods 型号时：

1. 确保准备了有线键鼠，确认 **Secure Boot 开启 / TestSigning 关闭**，原厂 OEM 驱动处于正常活动状态并可由 PnPUtil 备份。
2. 使用仓库的 **[Bluetooth Adapter & AirPods Compatibility Report](https://github.com/BourbonJin/PodMotion/issues/new?template=adapter-report.yml)** Issue 模板或 [CONTRIBUTING.zh-CN.md](../CONTRIBUTING.zh-CN.md) 中的文本模板提交结果。
3. **隐私提醒**：可使用客户端内置的「脱敏诊断」按钮生成自动脱敏摘要；手动粘贴任何日志或输出前，请删去蓝牙 MAC 地址（替换为 `AABBCCDDEEFF`）、设备序列号与个人设备名称。
