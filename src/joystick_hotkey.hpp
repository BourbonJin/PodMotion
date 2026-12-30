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

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "client_config.hpp"

namespace joystick_hotkey {
class Listener {
public:
    using Callback = std::function<void(const client_config::JoystickButtonSpec&)>;

    bool register_window(HWND window);
    void on_device_change(WPARAM wp, LPARAM lp);
    void on_raw_input(LPARAM lp, bool capture_mode, const Callback& on_button_pressed);
    bool is_pressed(const client_config::JoystickButtonSpec& spec) const;

private:
    struct DeviceEntry {
        std::uint16_t vid = 0;
        std::uint16_t pid = 0;
        std::wstring product_name;
        std::vector<std::uint8_t> preparsed;
        std::vector<std::uint16_t> button_pages;
        std::unordered_map<std::uint16_t, std::unordered_set<std::uint16_t>> pressed_by_page;
    };

    DeviceEntry* ensure_device(HANDLE device);

    std::unordered_map<HANDLE, DeviceEntry> devices_;
};
}  // namespace joystick_hotkey
