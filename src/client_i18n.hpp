// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

namespace client_i18n {

inline constexpr const wchar_t* excessive_nod(bool english) noexcept {
    return english ? L"Nod exceeded 40°. Try a smaller tilt of 15° to 35° in each direction."
                   : L"点头幅度超过 40°。请从平视位置分别抬头和低头 15° 至 35°，再试一次。";
}

struct Strings {
    // Top bar
    const wchar_t* lang_toggle_badge;
    const wchar_t* state_not_ready;
    const wchar_t* state_paused;
    const wchar_t* state_reboot;
    const wchar_t* state_calibrating;
    const wchar_t* state_auto_wait;
    const wchar_t* state_legacy;
    const wchar_t* state_ready;
    const wchar_t* state_connecting;
    const wchar_t* state_centering;
    const wchar_t* state_waiting;
    const wchar_t* state_retrying;
    const wchar_t* state_tracking;
    const wchar_t* state_stopping;
    const wchar_t* tab_monitor;
    const wchar_t* tab_output;
    const wchar_t* tab_prefs;

    // Monitor tab
    const wchar_t* no_headset_selected;
    const wchar_t* link_reconnecting;
    const wchar_t* link_connected;
    const wchar_t* link_disconnected;
    const wchar_t* menu_connected_suffix;
    const wchar_t* menu_disconnected_suffix;
    const wchar_t* bat_left;
    const wchar_t* bat_right;
    const wchar_t* bat_case;
    const wchar_t* auto_wait_title;
    const wchar_t* auto_wait_detail;
    const wchar_t* cal_zero_output;
    const wchar_t* cal_step_level;
    const wchar_t* cal_step_up;
    const wchar_t* cal_step_down;
    const wchar_t* cal_step_center;
    const wchar_t* axis_yaw;
    const wchar_t* axis_pitch;
    const wchar_t* axis_roll;
    const wchar_t* label_rate;
    const wchar_t* endpoint_binary_suffix;
    const wchar_t* btn_refresh_devices;
    const wchar_t* btn_recheck_backend;
    const wchar_t* btn_bt_settings;
    const wchar_t* btn_diagnostics_short;
    const wchar_t* btn_stopping;
    const wchar_t* btn_cancel_wait;
    const wchar_t* btn_stop_sampling;
    const wchar_t* btn_start_sampling;
    const wchar_t* btn_recenter;
    const wchar_t* btn_cancel_cal;
    const wchar_t* btn_calibrate_pitch;

    // Monitor & Backend status messages
    const wchar_t* initializing;
    const wchar_t* conn_error_fallback;
    const wchar_t* idle_ready_title;
    const wchar_t* idle_ready_detail;
    const wchar_t* idle_unpaired_title;
    const wchar_t* idle_unpaired_detail;
    const wchar_t* idle_disconnected_title;
    const wchar_t* idle_disconnected_detail;
    const wchar_t* backend_query_failed_title;
    const wchar_t* backend_query_failed_detail;
    const wchar_t* backend_legacy_title;
    const wchar_t* backend_legacy_detail;
    const wchar_t* backend_missing_title;
    const wchar_t* backend_missing_detail;
    const wchar_t* backend_stopped_title;
    const wchar_t* backend_stopped_detail;
    const wchar_t* backend_rolled_back_title;
    const wchar_t* backend_rolled_back_detail;
    const wchar_t* backend_oem_reboot_title;
    const wchar_t* backend_oem_reboot_detail;
    const wchar_t* backend_winusb_reboot_title;
    const wchar_t* backend_winusb_reboot_detail;
    const wchar_t* backend_rollback_failed_title;
    const wchar_t* backend_rollback_failed_detail;
    const wchar_t* backend_adapter_wait_title;
    const wchar_t* backend_adapter_wait_detail;
    const wchar_t* backend_retrying_title;
    const wchar_t* backend_retrying_detail;
    const wchar_t* backend_pipe_wait_title;
    const wchar_t* backend_pipe_wait_detail;
    const wchar_t* backend_transition_title;
    const wchar_t* backend_transition_detail;
    const wchar_t* dev_list_failed_title;
    const wchar_t* dev_list_failed_detail;

    // Session & Worker messages
    const wchar_t* missing_axes_title;
    const wchar_t* missing_axes_detail;
    const wchar_t* reconnecting_title;
    const wchar_t* reconnecting_busy_detail;
    const wchar_t* reconnecting_wear_detail;
    const wchar_t* reconnecting_pose_detail;
    const wchar_t* waiting_wear_pose_title;
    const wchar_t* waiting_wear_pose_detail;
    const wchar_t* no_pose_title;
    const wchar_t* no_pose_detail;
    const wchar_t* err_backend_down_title;
    const wchar_t* err_backend_down_detail;
    const wchar_t* err_pipe_untrusted_title;
    const wchar_t* err_pipe_untrusted_detail;
    const wchar_t* err_channel_busy_title;
    const wchar_t* err_channel_busy_detail;
    const wchar_t* err_headset_disc_title;
    const wchar_t* err_headset_disc_detail;
    const wchar_t* err_aborted_title;
    const wchar_t* stopped_title;
    const wchar_t* stopped_detail;
    const wchar_t* start_failed_title;
    const wchar_t* start_failed_detail;
    const wchar_t* connecting_title;
    const wchar_t* connecting_detail;
    const wchar_t* stopping_title;
    const wchar_t* stopping_detail;
    const wchar_t* hold_zero_title;
    const wchar_t* centered_title;
    const wchar_t* tracking_live_title;
    const wchar_t* hold_zero_detail;
    const wchar_t* tracking_live_detail;
    const wchar_t* sampling_still_50hz;
    const wchar_t* centering_ref_title;
    const wchar_t* centering_ref_detail;
    const wchar_t* waiting_frames_title;
    const wchar_t* waiting_frames_detail;
    const wchar_t* open_bt_manual_note;

    // Tray tooltips & menu
    const wchar_t* tray_ready;
    const wchar_t* tray_unpaired;
    const wchar_t* tray_disconnected;
    const wchar_t* tray_wait_backend;
    const wchar_t* tray_read_error;
    const wchar_t* tray_stopped;
    const wchar_t* tray_tracking_prefix;
    const wchar_t* tray_connecting;

    // Output tab
    const wchar_t* udp_section_title;
    const wchar_t* mode_binary;
    const wchar_t* mode_json;
    const wchar_t* mode_dual;
    const wchar_t* cal_lock_output_note;
    const wchar_t* row_opentrack_binary;
    const wchar_t* out_disabled;
    const wchar_t* out_standby;
    const wchar_t* out_zeroed;
    const wchar_t* out_streaming;
    const wchar_t* btn_save;
    const wchar_t* port_edit_hint;
    const wchar_t* port_open_failed;
    const wchar_t* port_cal_locked;
    const wchar_t* port_empty_err;
    const wchar_t* port_range_err;
    const wchar_t* port_conflict_err;
    const wchar_t* port_save_err;
    const wchar_t* port_ot_changed_note;
    const wchar_t* mode_conflict_err;
    const wchar_t* mode_save_err;
    const wchar_t* udp_send_blocked_note;
    const wchar_t* btn_copied_py;
    const wchar_t* btn_copy_py;
    const wchar_t* clipboard_err;
    const wchar_t* browser_err;
    const wchar_t* ot_section_title;
    const wchar_t* btn_get_opentrack;
    const wchar_t* btn_write_profile;
    const wchar_t* ot_need_binary_hint;
    const wchar_t* ot_default_hint;
    const wchar_t* ot_write_err;
    const wchar_t* ot_write_ok_prefix;
    const wchar_t* ot_write_ok_suffix;
    const wchar_t* ot_write_preserved_suffix;
    const wchar_t* ot_write_manual_suffix;

    // Preferences tab
    const wchar_t* prefs_pose_section;
    const wchar_t* label_recenter_hotkey;
    const wchar_t* hotkey_default_hint;
    const wchar_t* hotkey_capturing_prefix;
    const wchar_t* hotkey_change_suffix;
    const wchar_t* hotkey_capture_prompt;
    const wchar_t* hotkey_need_mod_err;
    const wchar_t* hotkey_tab_reserved_err;
    const wchar_t* hotkey_in_use_err;
    const wchar_t* hotkey_save_err;
    const wchar_t* hotkey_saved_note;
    const wchar_t* pref_sample_rate;
    const wchar_t* pref_rate_50_desc;
    const wchar_t* pref_rate_60_desc;
    const wchar_t* pref_rate_100_desc;
    const wchar_t* pref_invert_roll;
    const wchar_t* pref_invert_roll_desc;
    const wchar_t* pref_lean_z;
    const wchar_t* pref_lean_off;
    const wchar_t* pref_lean_pitch;
    const wchar_t* pref_lean_latch;
    const wchar_t* pref_lean_hybrid;
    const wchar_t* pref_lean_off_desc;
    const wchar_t* pref_lean_pitch_desc;
    const wchar_t* pref_lean_latch_desc;
    const wchar_t* pref_lean_hybrid_desc;
    const wchar_t* pref_chime;
    const wchar_t* pref_chime_desc;
    const wchar_t* prefs_window_section;
    const wchar_t* pref_close_tray;
    const wchar_t* pref_close_tray_on_desc;
    const wchar_t* pref_close_tray_off_desc;
    const wchar_t* pref_autostart;
    const wchar_t* pref_autostart_desc;
    const wchar_t* autostart_err;
    const wchar_t* label_diagnostics;
    const wchar_t* btn_copied_short;
    const wchar_t* btn_copy_diagnostics;
    const wchar_t* btn_config_dir;
    const wchar_t* btn_check_updates;
    const wchar_t* btn_checking_updates;
    const wchar_t* btn_up_to_date;
    const wchar_t* btn_get_update_prefix;
    const wchar_t* update_available_prefix;
    const wchar_t* update_available_suffix;
    const wchar_t* update_up_to_date_note;
    const wchar_t* update_failed_note;
};

inline constexpr Strings zh_cn_strings{
    L"EN",
    L"未就绪", L"已停用", L"待重启", L"校准中", L"自动等待", L"待迁移", L"已就绪",
    L"连接中", L"建立基准", L"等待数据", L"重连中", L"采样中", L"停止中",
    L"监视", L"输出", L"偏好",

    L"未选择耳机",
    L"正在重连", L"已连接", L"未连接",
    L"  (已连接)", L"  (未连接)",
    L"左耳", L"右耳", L"充电盒",
    L"等待自动开始采样",
    L"连接上次使用的耳机即可继续，也可以取消等待。",
    L"校准期间暂停输出",
    L"平视", L"抬头", L"低头", L"回正",
    L"偏航  YAW", L"俯仰  PITCH", L"侧倾  ROLL",
    L"帧率", L"  二进制",
    L"刷新设备", L"重新检测", L"打开蓝牙设置", L"脱敏诊断",
    L"正在停止", L"取消等待", L"停止采样", L"开始采样",
    L"回中", L"取消校准", L"俯仰校准",

    L"初始化中", L"连接异常",
    L"已连接，可以开始采样", L"戴上耳机并平视前方，点击「开始采样」。",
    L"尚未找到已配对的耳机", L"打开 Windows 蓝牙设置，配对并连接 AirPods，然后刷新设备。",
    L"等待连接耳机", L"在 Windows 蓝牙设置中连接 AirPods，或选择已连接的耳机。",
    L"无法查询后台服务", L"重新检测。若问题持续，请复制脱敏诊断。",
    L"检测到旧版后台", L"用 PodMotion 安装程序迁移后台，再回到此处重新检测。",
    L"后台服务未安装", L"先用 PodMotion 安装程序安装蓝牙后台，再重新检测。",
    L"后台服务未运行", L"在 Windows「服务」中检查 PodMotionRadio，再重新检测。",
    L"系统蓝牙已恢复 · PodMotion 已停用", L"多次接管失败后已自动切回原厂蓝牙。重新运行安装程序可再次启用。",
    L"需重启以恢复系统蓝牙", L"已切回原厂蓝牙驱动，请重新启动 Windows 完成蓝牙恢复。",
    L"需重启以激活蓝牙驱动", L"请重新启动 Windows 完成蓝牙驱动切换，随后打开客户端开始采样。",
    L"原厂蓝牙恢复未完成", L"请运行「恢复原厂蓝牙」（PodMotionRestore.exe），必要时重启电脑。",
    L"等待物理蓝牙适配器", L"请确认配置的 USB 蓝牙适配器已插好，随后重新检测。",
    L"正在恢复虚拟蓝牙", L"后台正在重试挂载虚拟蓝牙控制器，请稍候重新检测。",
    L"后台正在初始化蓝牙", L"正在等待 Windows 识别虚拟蓝牙适配器，稍等片刻后重新检测。",
    L"后台服务正在切换状态", L"等待后台就绪后重新检测。",
    L"无法读取蓝牙设备列表", L"刷新设备。若问题持续，请复制脱敏诊断。",

    L"校准文件已回退默认", L"sensor-axes.txt 格式异常，已启用内置参考轴；建议重新俯仰校准。",
    L"正在重连", L"传感器通道被其他进程占用，释放后自动恢复", L"重新佩戴耳机并平视前方即可自动恢复",
    L"耳机尚未发送姿态，正在重新打开采样通道。",
    L"已读取电量 · 等待姿态流", L"请将 AirPods 佩戴入耳并保持连接，收到姿态帧后将自动开始。",
    L"未收到姿态数据", L"确认耳机已戴好并连接，再点「开始采样」。仍失败时请复制脱敏诊断。",
    L"后台未运行", L"请确认 PodMotionRadio 服务处于运行状态",
    L"管道校验拒绝", L"本地管道属主非受信任的系统后台服务",
    L"通道被占用", L"请先关闭探针或其他客户端实例",
    L"耳机已断开", L"重新连接 AirPods 后再次启动",
    L"采样中止",
    L"已停止", L"点击「开始采样」重新连接传感器",
    L"无法开始采样", L"请重试。若问题持续，请复制脱敏诊断。",
    L"正在连接", L"正在打开耳机的姿态通道，请保持耳机已连接。",
    L"正在停止", L"正在释放蓝牙传感器通道…",
    L"已锁定零位", L"已回中", L"实时采样中",
    L"松开回中快捷键即可恢复姿态输出。",
    L"移动头部查看姿态。可在「输出」查看 UDP 端口。",
    L"设备当前仍以约 50 Hz 输出，已保留你的采样率设置。",
    L"正在建立基准", L"戴好耳机，平视前方并保持静止。",
    L"等待姿态数据", L"确认耳机已戴好并保持连接，客户端会继续等待数据。",
    L"请手动打开 Windows 设置 → 蓝牙和设备。",

    L"PodMotion · 就绪", L"PodMotion · 未配对", L"PodMotion · 未连接",
    L"PodMotion · 等待后台", L"PodMotion · 无法读取设备", L"PodMotion · 已停止",
    L"PodMotion · 采样中 (L ", L"PodMotion · 连接中",

    L"UDP 姿态数据流",
    L"二进制", L"JSON", L"双路",
    L"校准结束后可更改协议或端口。",
    L"OpenTrack 二进制",
    L"未启用", L"等待采样", L"输出零位", L"正在输出",
    L"保存", L"Enter 保存 · Esc 取消",
    L"无法打开端口编辑框，请重试。",
    L"校准结束后可保存端口。",
    L"请输入端口号。",
    L"端口号需在 1024–65535 之间。",
    L"双路输出需要两个不同的端口。",
    L"保存失败，请检查配置目录后重试。",
    L"二进制端口已更改，请重新写入 OpenTrack 配置。",
    L"两个端口相同，请先修改 JSON 端口，再选择双路。",
    L"保存输出协议失败，请检查配置目录后重试。",
    L"本地 UDP 发送受阻，请检查防火墙或端口设置。",
    L"已复制脚本", L"复制 Python 示例",
    L"无法访问剪贴板，请重试。",
    L"无法打开浏览器，请重试。",
    L"OpenTrack 游戏视角桥接（可选）",
    L"官方下载", L"写入配置",
    L"先选择「二进制」或「双路」，再写入配置。",
    L"写入后，打开或重开 OpenTrack，选择该配置，再点「开始」。",
    L"配置写入未完成，请检查文档目录和用户设置权限后重试。",
    L"已写入端口 ", L"。打开或重开 OpenTrack，选择该配置，再点「开始」。",
    L"。已保留您原有的默认项，请在 OpenTrack 中选择 PodMotion 配置。",
    L"。打开 OpenTrack 手动选择 PodMotion Head Tracking 配置后点「开始」。",

    L"回中与姿态",
    L"回中快捷键",
    L"键盘或手柄按键 · 点按回中，长按保持零位",
    L"当前  ", L"  ·  更改",
    L"按键盘或手柄按键录入。Esc 取消，退格键恢复默认。",
    L"字母和数字键需要配合 Ctrl、Shift 或 Alt。",
    L"Ctrl+1 至 Ctrl+3 用于切换页面，请换一个组合。",
    L"快捷键已被占用，请换一个组合。",
    L"保存失败，请检查配置目录后重试。",
    L"回中快捷键已保存。",
    L"采样率", L"默认稳态档 · 20 ms", L"均衡高刷 (~67 Hz)", L"极限档 · 音频同传易攒包",
    L"侧倾轴反向", L"反转左右倾角的输出方向",
    L"6-DOF 探身", L"关闭", L"俯仰", L"锁存", L"混合",
    L"仅 3-DOF 旋转", L"低头看仪表自动拉近", L"前倾锁存 · 后仰归零", L"低头拉近 + 前倾增程",
    L"回中提示音", L"回中时播放提示音",
    L"窗口与系统",
    L"关闭窗口时驻留托盘",
    L"× 和最小化都隐藏到托盘", L"× 退出，最小化隐藏到托盘",
    L"登录时启动", L"登录 Windows 后在托盘启动",
    L"无法更新登录启动设置，请重试。",
    L"版本与诊断",
    L"已复制", L"复制脱敏诊断", L"配置目录",
    L"检查更新", L"检查中…", L"已是最新", L"更新 ",
    L"发现新版本 ", L"，点击「更新」前往 GitHub 下载覆盖安装。",
    L"当前已是最新版本。",
    L"无法连接 GitHub Releases，请检查网络或代理后重试。",
};

inline constexpr Strings en_us_strings{
    L"中文",
    L"Not Ready", L"Paused", L"Reboot", L"Calibrating", L"Auto-Wait", L"Legacy", L"Ready",
    L"Connecting", L"Centering", L"Waiting", L"Retrying", L"Active", L"Stopping",
    L"Monitor", L"Output", L"Prefs",

    L"No Headset Selected",
    L"Reconnecting", L"Connected", L"Disconnected",
    L"  (Connected)", L"  (Disconnected)",
    L"Left", L"Right", L"Case",
    L"Waiting to Auto-Start",
    L"Connect your previous headset to resume, or cancel wait.",
    L"UDP zeroed during calibration",
    L"Level", L"Up", L"Down", L"Center",
    L"YAW", L"PITCH", L"ROLL",
    L"Rate", L"  Binary",
    L"Refresh", L"Recheck", L"BT Settings", L"Diagnostics",
    L"Stopping", L"Cancel Wait", L"Stop", L"Start",
    L"Recenter", L"Cancel", L"Calibrate Pitch",

    L"Initializing", L"Connection error",
    L"Connected — Ready to Sample", L"Put on your AirPods, look straight ahead, and click Start.",
    L"No Paired Headset Found", L"Pair and connect your AirPods in Windows Bluetooth Settings, then refresh.",
    L"Waiting for Headset", L"Connect your AirPods in Windows Bluetooth Settings or select another device.",
    L"Cannot Query Backend Service", L"Recheck status, or copy redacted diagnostics if this persists.",
    L"Legacy Backend Detected", L"Run the PodMotion installer to migrate the backend, then recheck.",
    L"Backend Service Not Installed", L"Run the PodMotion installer to set up the Bluetooth backend first.",
    L"Backend Service Stopped", L"Check PodMotionRadio in Windows Services, then click Recheck.",
    L"System Bluetooth Restored · Paused", L"OEM Bluetooth was restored after startup failures. Re-run setup to re-enable.",
    L"Restart Required to Restore Bluetooth", L"Original Bluetooth driver selected. Restart Windows to restore Bluetooth.",
    L"Restart Required to Activate Driver", L"Restart Windows to finish activating WinUSB, then reopen PodMotion.",
    L"Bluetooth Recovery Incomplete", L"Run PodMotionRestore.exe (Restore OEM Bluetooth), then restart if prompted.",
    L"Waiting for Bluetooth Adapter", L"Confirm the configured USB Bluetooth adapter is plugged in, then recheck.",
    L"Recovering Virtual Bluetooth", L"Backend is retrying virtual Bluetooth enumeration. Recheck in a moment.",
    L"Initializing Virtual Bluetooth", L"Waiting for Windows to finish enumerating the virtual Bluetooth adapter.",
    L"Backend Changing State", L"Wait a moment for the service transition to finish, then recheck.",
    L"Cannot Enumerate Bluetooth Devices", L"Click Refresh, or copy redacted diagnostics if this persists.",

    L"Using Default Calibration", L"sensor-axes.txt could not be parsed; run Calibrate Pitch to re-save.",
    L"Reconnecting", L"Sensor channel is busy in another process; retrying automatically.", L"Put the headset back on and look ahead to resume automatically.",
    L"No pose data yet. Reopening the headset sensor channel.",
    L"Battery Read — Waiting for Pose", L"Place both AirPods in your ears; tracking will start automatically.",
    L"No Pose Data", L"Put on and reconnect your AirPods, then click Start. If this persists, copy redacted diagnostics.",
    L"Backend Not Running", L"Ensure the PodMotionRadio service is running.",
    L"Pipe Owner Untrusted", L"The local relay pipe is not owned by the trusted system service.",
    L"Channel Busy", L"Close PodMotionProbe or any other active client instance first.",
    L"Headset Disconnected", L"Reconnect your AirPods in Windows Bluetooth and start again.",
    L"Sampling Aborted",
    L"Stopped", L"Click Start to reconnect the motion sensor stream.",
    L"Cannot Start Sampling", L"Try again, or copy redacted diagnostics if the issue persists.",
    L"Connecting", L"Opening the headset AAP sensor channel. Keep your AirPods connected.",
    L"Stopping", L"Releasing the Bluetooth sensor channel…",
    L"Zero Locked", L"Recentered", L"Streaming Live Pose",
    L"Release the recenter hotkey to resume live orientation.",
    L"Move your head to preview pose. Configure UDP ports in Output.",
    L"The device is still streaming at about 50 Hz. Your rate setting is unchanged.",
    L"Establishing Reference", L"Keep your AirPods on and hold still while looking straight ahead.",
    L"Waiting for Sensor Frames", L"Ensure both buds are worn and connected; waiting for motion packets.",
    L"Open Windows Settings -> Bluetooth & devices manually.",

    L"PodMotion · Ready", L"PodMotion · Unpaired", L"PodMotion · Disconnected",
    L"PodMotion · Backend Pending", L"PodMotion · Device Error", L"PodMotion · Stopped",
    L"PodMotion · Active (L ", L"PodMotion · Connecting",

    L"UDP Telemetry Stream",
    L"Binary", L"JSON", L"Dual",
    L"Finish calibration before changing mode or ports.",
    L"OpenTrack Binary",
    L"Disabled", L"Standby", L"Zeroed", L"Streaming",
    L"Save", L"Enter to save · Esc to cancel",
    L"Could not open the port editor. Please try again.",
    L"Port can be saved once calibration finishes.",
    L"Enter a port number.",
    L"Port must be between 1024 and 65535.",
    L"Dual output requires two distinct ports.",
    L"Could not save settings. Check config folder permissions.",
    L"Binary port updated. Click Write Profile to sync OpenTrack.",
    L"Both ports match. Change the JSON port before enabling Dual mode.",
    L"Could not save output mode. Check config folder permissions.",
    L"Local UDP send blocked; check firewall or port settings.",
    L"Copied", L"Python Example",
    L"Clipboard unavailable. Please try again.",
    L"Could not launch browser.",
    L"OpenTrack Game Bridge (Optional)",
    L"Get OpenTrack", L"Write Profile",
    L"Select Binary or Dual mode above to enable OpenTrack profile export.",
    L"Write profile, open or restart OpenTrack, select PodMotion Head Tracking, and click Start.",
    L"Could not write OpenTrack profile. Check Documents folder permissions.",
    L"Saved UDP port ", L". Open or restart OpenTrack, select the profile, and click Start.",
    L". Kept your existing default; select PodMotion Head Tracking in OpenTrack.",
    L". Open OpenTrack, select PodMotion Head Tracking manually, and click Start.",

    L"Recenter & Orientation",
    L"Recenter Hotkey",
    L"Keyboard or controller button · Tap to recenter, hold to lock zero",
    L"Current: ", L"  ·  Change",
    L"Press a key combo or controller button. Esc cancels, Backspace resets.",
    L"Letters and digits require Ctrl, Shift, or Alt.",
    L"Ctrl+1..3 are reserved for tab switching.",
    L"Shortcut is already in use by another app.",
    L"Could not save shortcut. Check config folder permissions.",
    L"Recenter shortcut saved.",
    L"Sample Rate", L"Default steady · 20 ms", L"Balanced (~67 Hz)", L"Max · May batch w/ audio",
    L"Invert Roll Axis", L"Reverse left/right head tilt output",
    L"6-DOF Lean", L"Off", L"Pitch", L"Latch", L"Hybrid",
    L"3-DOF rotation only", L"Look down to lean in", L"Lean locks · back resets", L"Pitch base + lean boost",
    L"Recenter Chime", L"Play a subtle tone on recenter",
    L"Window & System",
    L"Close to System Tray",
    L"Both × and minimize hide to tray", L"× quits app; minimize hides to tray",
    L"Launch at Sign-In", L"Start minimized in tray after Windows sign-in",
    L"Could not update Windows sign-in startup setting.",
    L"About",
    L"Copied", L"Diagnostics", L"Data Folder",
    L"Updates", L"Checking…", L"Up to date", L"Get ",
    L"Version ", L" is available. Click Get to open GitHub Releases.",
    L"PodMotion is up to date.",
    L"Could not reach GitHub Releases. Check network or proxy and retry.",
};

inline constexpr const Strings& strings(bool english) noexcept {
    return english ? en_us_strings : zh_cn_strings;
}

}  // namespace client_i18n
