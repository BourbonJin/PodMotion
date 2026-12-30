// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace bluetooth {
inline std::wstring format_address(std::uint64_t address) {
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    std::wstring result(12, L'0');
    for (int i = 11; i >= 0; --i) {
        result[static_cast<std::size_t>(i)] = hex[address & 0xf];
        address >>= 4;
    }
    return result;
}

inline std::optional<std::uint64_t> parse_address(std::wstring_view text) {
    std::uint64_t value = 0;
    std::size_t digits = 0;
    for (const wchar_t ch : text) {
        if (ch == L':' || ch == L'-' || ch == L' ' || ch == L'\t') continue;
        unsigned nibble = 0;
        if (ch >= L'0' && ch <= L'9') nibble = static_cast<unsigned>(ch - L'0');
        else if (ch >= L'a' && ch <= L'f') nibble = static_cast<unsigned>(ch - L'a' + 10);
        else if (ch >= L'A' && ch <= L'F') nibble = static_cast<unsigned>(ch - L'A' + 10);
        else return std::nullopt;
        if (digits >= 12) return std::nullopt;
        value = (value << 4) | nibble;
        ++digits;
    }
    if (digits != 12 || value == 0) return std::nullopt;
    return value;
}

inline bool contains_ascii_icase(std::wstring_view haystack, std::wstring_view needle) {
    if (needle.empty() || needle.size() > haystack.size()) return false;
    const auto lower = [](wchar_t ch) -> wchar_t {
        return (ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch;
    };
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool match = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (lower(haystack[i + j]) != lower(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

inline bool is_spatial_headset_name(std::wstring_view name) {
    return contains_ascii_icase(name, L"AirPods") || contains_ascii_icase(name, L"Beats");
}

struct DeviceSummary {
    std::uint64_t address;
    std::wstring_view name;
    bool connected;
};

inline int select_preferred_device(std::span<const DeviceSummary> list,
                                   std::uint64_t previous_address,
                                   std::uint64_t saved_address) {
    int previous_connected = -1;
    int saved_connected = -1;
    int saved_any = -1;
    int airpods_connected = -1;
    int first_connected = -1;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& dev = list[i];
        const int idx = static_cast<int>(i);
        if (dev.connected && dev.address == previous_address && previous_address != 0) previous_connected = idx;
        if (dev.address == saved_address && saved_address != 0) {
            saved_any = idx;
            if (dev.connected) saved_connected = idx;
        }
        if (dev.connected && first_connected < 0) first_connected = idx;
        if (dev.connected && airpods_connected < 0 && is_spatial_headset_name(dev.name))
            airpods_connected = idx;
    }
    if (previous_connected >= 0) return previous_connected;
    if (saved_connected >= 0) return saved_connected;
    if (airpods_connected >= 0) return airpods_connected;
    if (first_connected >= 0) return first_connected;
    if (saved_any >= 0) return saved_any;
    return list.empty() ? -1 : 0;
}

inline bool allow_auto_start(const DeviceSummary& selected, std::uint64_t saved_address) {
    if (!selected.connected) return false;
    if (saved_address != 0) return selected.address == saved_address;
    return is_spatial_headset_name(selected.name);
}
}  // namespace bluetooth
