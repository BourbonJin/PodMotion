// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#include "joystick_hotkey.hpp"

extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

#include <algorithm>
#include <cwchar>
#include <unordered_set>

namespace joystick_hotkey {
namespace {
std::wstring trim_name(std::wstring name) {
    while (!name.empty() && (name.back() == L' ' || name.back() == L'\t' || name.back() == L'\0')) name.pop_back();
    std::size_t start = 0;
    while (start < name.size() && (name[start] == L' ' || name[start] == L'\t')) ++start;
    if (start > 0) name.erase(0, start);
    return name;
}

std::wstring query_product_name(HANDLE raw_device, std::uint16_t vid, std::uint16_t pid) {
    UINT chars = 0;
    if (GetRawInputDeviceInfoW(raw_device, RIDI_DEVICENAME, nullptr, &chars) == 0 && chars > 1 && chars < 4096) {
        std::wstring path(chars, L'\0');
        if (GetRawInputDeviceInfoW(raw_device, RIDI_DEVICENAME, path.data(), &chars) != static_cast<UINT>(-1)) {
            const HANDLE hid = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                           nullptr, OPEN_EXISTING, 0, nullptr);
            if (hid != INVALID_HANDLE_VALUE) {
                wchar_t product[128]{};
                const BOOLEAN ok = HidD_GetProductString(hid, product, sizeof(product));
                CloseHandle(hid);
                if (ok && product[0] != L'\0') {
                    auto cleaned = trim_name(product);
                    if (!cleaned.empty()) return cleaned;
                }
            }
        }
    }
    wchar_t fallback[32]{};
    std::swprintf(fallback, std::size(fallback), L"HID %04X:%04X", unsigned(vid), unsigned(pid));
    return fallback;
}
}  // namespace

bool Listener::register_window(HWND window) {
    if (!window) return false;
    const DWORD flags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY;
    const RAWINPUTDEVICE devices[] = {
        {0x01, 0x04, flags, window},  // Joystick
        {0x01, 0x05, flags, window},  // Gamepad
        {0x01, 0x08, flags, window},  // Multi-axis controller
    };
    return RegisterRawInputDevices(devices, static_cast<UINT>(std::size(devices)), sizeof(RAWINPUTDEVICE)) != FALSE;
}

void Listener::on_device_change(WPARAM wp, LPARAM lp) {
    if (wp == GIDC_REMOVAL && lp) {
        devices_.erase(reinterpret_cast<HANDLE>(lp));
    }
}

bool Listener::is_pressed(const client_config::JoystickButtonSpec& spec) const {
    if (!spec.valid()) return false;
    for (const auto& [_, dev] : devices_) {
        if (dev.vid != spec.vid || dev.pid != spec.pid) continue;
        const auto it = dev.pressed_by_page.find(spec.usage_page);
        if (it != dev.pressed_by_page.end() && it->second.contains(spec.button)) {
            return true;
        }
    }
    return false;
}

Listener::DeviceEntry* Listener::ensure_device(HANDLE device) {
    if (const auto it = devices_.find(device); it != devices_.end()) return &it->second;

    RID_DEVICE_INFO info{};
    info.cbSize = sizeof(info);
    UINT info_size = sizeof(info);
    if (GetRawInputDeviceInfoW(device, RIDI_DEVICEINFO, &info, &info_size) == static_cast<UINT>(-1) ||
        info.dwType != RIM_TYPEHID) {
        return nullptr;
    }

    UINT preparsed_size = 0;
    if (GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, nullptr, &preparsed_size) != 0 ||
        preparsed_size == 0 || preparsed_size > 256 * 1024) {
        return nullptr;
    }
    DeviceEntry entry;
    entry.vid = static_cast<std::uint16_t>(info.hid.dwVendorId);
    entry.pid = static_cast<std::uint16_t>(info.hid.dwProductId);
    entry.preparsed.resize(preparsed_size);
    if (GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, entry.preparsed.data(), &preparsed_size) == static_cast<UINT>(-1)) {
        return nullptr;
    }

    auto* pp = reinterpret_cast<PHIDP_PREPARSED_DATA>(entry.preparsed.data());
    HIDP_CAPS caps{};
    if (HidP_GetCaps(pp, &caps) != HIDP_STATUS_SUCCESS || caps.NumberInputButtonCaps == 0) {
        return nullptr;
    }

    USHORT cap_count = caps.NumberInputButtonCaps;
    std::vector<HIDP_BUTTON_CAPS> button_caps(cap_count);
    if (HidP_GetButtonCaps(HidP_Input, button_caps.data(), &cap_count, pp) != HIDP_STATUS_SUCCESS) {
        return nullptr;
    }

    std::unordered_set<std::uint16_t> seen_pages;
    for (USHORT i = 0; i < cap_count; ++i) {
        const auto page = static_cast<std::uint16_t>(button_caps[i].UsagePage);
        if (page != 0 && seen_pages.insert(page).second) {
            entry.button_pages.push_back(page);
        }
    }
    if (entry.button_pages.empty()) return nullptr;

    entry.product_name = query_product_name(device, entry.vid, entry.pid);
    auto [it, _] = devices_.emplace(device, std::move(entry));
    return &it->second;
}

void Listener::on_raw_input(LPARAM lp, bool capture_mode, const Callback& on_button_pressed) {
    if (!lp) return;
    const auto handle = reinterpret_cast<HRAWINPUT>(lp);
    UINT size = 0;
    if (GetRawInputData(handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 ||
        size < sizeof(RAWINPUTHEADER) || size > 64 * 1024) {
        return;
    }
    std::vector<std::uint8_t> buffer(size);
    if (GetRawInputData(handle, RID_INPUT, buffer.data(), &size, sizeof(RAWINPUTHEADER)) != size) {
        return;
    }
    const auto* raw = reinterpret_cast<const RAWINPUT*>(buffer.data());
    if (raw->header.dwType != RIM_TYPEHID || !raw->header.hDevice) return;

    DeviceEntry* dev = ensure_device(raw->header.hDevice);
    if (!dev) return;

    const auto& hid = raw->data.hid;
    if (hid.dwSizeHid == 0 || hid.dwCount == 0) return;
    const std::size_t payload_offset = offsetof(RAWINPUT, data.hid.bRawData);
    if (payload_offset + std::size_t(hid.dwSizeHid) * std::size_t(hid.dwCount) > size) return;

    auto* pp = reinterpret_cast<PHIDP_PREPARSED_DATA>(dev->preparsed.data());
    std::vector<USAGE> usages;

    for (DWORD report_idx = 0; report_idx < hid.dwCount; ++report_idx) {
        auto* report_ptr = reinterpret_cast<PCHAR>(
            const_cast<BYTE*>(hid.bRawData) + std::size_t(report_idx) * std::size_t(hid.dwSizeHid));

        for (const std::uint16_t page : dev->button_pages) {
            ULONG max_usages = HidP_MaxUsageListLength(HidP_Input, page, pp);
            if (max_usages == 0) continue;
            if (usages.size() < max_usages) usages.resize(max_usages);
            ULONG count = max_usages;
            const NTSTATUS status = HidP_GetUsages(HidP_Input, page, 0, usages.data(), &count,
                                                   pp, report_ptr, hid.dwSizeHid);
            if (status != HIDP_STATUS_SUCCESS) continue;

            std::unordered_set<std::uint16_t> current;
            current.reserve(count);
            for (ULONG i = 0; i < count; ++i) {
                if (usages[i] != 0) current.insert(static_cast<std::uint16_t>(usages[i]));
            }

            auto it = dev->pressed_by_page.find(page);
            if (it == dev->pressed_by_page.end()) {
                // On the very first report for this button page from an idle device during capture mode,
                // if exactly one button is pressed, accept it immediately (e.g. controllers that only report on change).
                if (capture_mode && current.size() == 1 && on_button_pressed) {
                    const std::uint16_t btn = *current.begin();
                    dev->pressed_by_page.emplace(page, std::move(current));
                    on_button_pressed({dev->vid, dev->pid, page, btn, dev->product_name});
                    return;
                }
                dev->pressed_by_page.emplace(page, std::move(current));
                continue;
            }

            auto& previous = it->second;
            std::vector<std::uint16_t> newly_pressed;
            for (const std::uint16_t btn : current) {
                if (!previous.contains(btn)) newly_pressed.push_back(btn);
            }
            previous = std::move(current);

            if (!newly_pressed.empty() && on_button_pressed) {
                std::sort(newly_pressed.begin(), newly_pressed.end());
                for (const std::uint16_t btn : newly_pressed) {
                    on_button_pressed({dev->vid, dev->pid, page, btn, dev->product_name});
                    if (capture_mode) return;
                }
            }
        }
    }
}
}  // namespace joystick_hotkey
