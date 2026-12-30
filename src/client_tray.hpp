// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <string>
#include <string_view>

namespace client_tray {
enum MenuCommand : UINT {
    cmd_toggle_window = 9001,
    cmd_recenter = 9002,
    cmd_start_stop = 9003,
    cmd_exit = 9005,
};

class TrayIcon {
public:
    static constexpr UINT callback_message = WM_APP + 10;
    static constexpr UINT icon_id = 1;

    ~TrayIcon() { remove(); }

    bool add(HWND owner, HICON icon, std::wstring_view tip) {
        owner_ = owner;
        icon_ = icon;
        tooltip_ = std::wstring(tip.substr(0, 127));
        NOTIFYICONDATAW data = make_data(NIF_MESSAGE | NIF_ICON | NIF_TIP);
        active_ = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
        return active_;
    }

    void recreate() {
        if (!owner_ || !icon_) return;
        NOTIFYICONDATAW data = make_data(NIF_MESSAGE | NIF_ICON | NIF_TIP);
        active_ = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    }

    void set_tooltip(std::wstring_view tip) {
        if (!active_) return;
        const std::wstring clipped(tip.substr(0, 127));
        if (clipped == tooltip_) return;
        tooltip_ = clipped;
        NOTIFYICONDATAW data = make_data(NIF_TIP);
        Shell_NotifyIconW(NIM_MODIFY, &data);
    }

    void remove() noexcept {
        if (!active_) return;
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = owner_;
        data.uID = icon_id;
        Shell_NotifyIconW(NIM_DELETE, &data);
        active_ = false;
    }

    bool active() const { return active_; }

    void show_context_menu(bool window_visible, bool running, bool auto_pending, bool can_start, bool can_center,
                           bool english = false) const {
        if (!owner_) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING, cmd_toggle_window,
                    english ? (window_visible ? L"Hide to System Tray" : L"Show Window")
                            : (window_visible ? L"隐藏到系统托盘" : L"显示主窗口"));
        SetMenuDefaultItem(menu, cmd_toggle_window, FALSE);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (can_center ? MF_ENABLED : MF_GRAYED), cmd_recenter,
                    english ? L"Recenter Now" : L"立即回中");
        const wchar_t* toggle_label = english
            ? (auto_pending ? L"Cancel Wait" : (running ? L"Stop Sampling" : L"Start Sampling"))
            : (auto_pending ? L"取消等待" : (running ? L"停止采样" : L"开始采样"));
        const bool toggle_enabled = running || auto_pending || can_start;
        AppendMenuW(menu, MF_STRING | (toggle_enabled ? MF_ENABLED : MF_GRAYED), cmd_start_stop, toggle_label);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, cmd_exit, english ? L"Exit" : L"退出");

        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(owner_);
        TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, owner_, nullptr);
        PostMessageW(owner_, WM_NULL, 0, 0);
        DestroyMenu(menu);
    }

private:
    NOTIFYICONDATAW make_data(UINT flags) const {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = owner_;
        data.uID = icon_id;
        data.uFlags = flags;
        data.uCallbackMessage = callback_message;
        data.hIcon = icon_;
        const auto count = std::min<std::size_t>(tooltip_.size(), std::size(data.szTip) - 1);
        std::copy_n(tooltip_.data(), count, data.szTip);
        data.szTip[count] = L'\0';
        return data;
    }

    HWND owner_ = nullptr;
    HICON icon_ = nullptr;
    std::wstring tooltip_;
    bool active_ = false;
};
}  // namespace client_tray
