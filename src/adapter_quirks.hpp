#pragma once

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace adapter {
enum class Vendor { other, mediatek, intel, realtek };

struct Product {
    std::uint16_t vid, pid;
    constexpr bool operator==(const Product&) const = default;
};

inline constexpr Product tested_mediatek{0x0489, 0xe111};

constexpr Vendor vendor(Product id) {
    switch (id.vid) {
        case 0x8087: return Vendor::intel;
        case 0x0bda: return Vendor::realtek;
        case 0x0e8d:
        case 0x0489: return Vendor::mediatek;
        default: return Vendor::other;
    }
}

constexpr bool startup_port_reset_due(Vendor vendor, unsigned failed_attempts) {
    return failed_attempts >= (vendor == Vendor::intel ? 2u : 1u);
}

constexpr bool is_classic_hci(unsigned usb_class, unsigned subclass, unsigned protocol) {
    return usb_class == 0xe0 && subclass == 1 && protocol == 1;
}

// PnP instance IDs are normalized to uppercase at the registration boundary.
constexpr std::optional<Product> usb_product(std::wstring_view instance) {
    if (!instance.starts_with(L"USB\\VID_") || instance.size() < 22 || instance.substr(12, 5) != L"&PID_")
        return {};
    const auto delimiter = instance.find(L'\\', 21);
    if (delimiter == instance.npos || delimiter + 1 == instance.size()) return {};
    const auto function = instance.substr(21, delimiter - 21);
    constexpr std::wstring_view hex = L"0123456789ABCDEF";
    if (!function.empty() && (function.size() != 6 || !function.starts_with(L"&MI_") ||
        function.substr(4).find_first_not_of(hex) != function.npos)) return {};
    Product product{};
    for (auto [offset, field] : {std::pair{8, &product.vid}, std::pair{17, &product.pid}}) {
        for (const auto digit : instance.substr(offset, 4)) {
            const auto n = hex.find(digit);
            if (n == hex.npos) return {};
            *field = static_cast<std::uint16_t>((*field << 4) | n);
        }
    }
    return product;
}

constexpr bool iequals_ascii(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const auto ca = (a[i] >= L'a' && a[i] <= L'z') ? static_cast<wchar_t>(a[i] - L'a' + L'A') : a[i];
        const auto cb = (b[i] >= L'a' && b[i] <= L'z') ? static_cast<wchar_t>(b[i] - L'a' + L'A') : b[i];
        if (ca != cb) return false;
    }
    return true;
}

constexpr bool winusb_interface_ready(bool under_usbip, bool started, bool restart_pending,
                                      unsigned problem, std::wstring_view inf, std::wstring_view service) {
    return !under_usbip && started && !restart_pending && problem == 0 &&
           iequals_ascii(inf, L"winusb.inf") && iequals_ascii(service, L"WINUSB");
}

constexpr bool istarts_with_ascii(std::wstring_view value, std::wstring_view prefix) {
    return value.size() >= prefix.size() && iequals_ascii(value.substr(0, prefix.size()), prefix);
}

constexpr bool is_mediatek_bluetooth_instance(std::wstring_view instance) {
    const auto product = usb_product(instance);
    return product && vendor(*product) == Vendor::mediatek && instance.substr(21).starts_with(L"&MI_00\\");
}

constexpr bool has_classic_hci_compatible_id(std::span<const std::wstring_view> compatible_ids) {
    for (const auto id : compatible_ids) {
        if (iequals_ascii(id, L"USB\\Class_E0&SubClass_01&Prot_01")) return true;
    }
    return false;
}

constexpr bool has_blocked_usb_class(std::span<const std::wstring_view> compatible_ids) {
    for (const auto id : compatible_ids) {
        if (istarts_with_ascii(id, L"USB\\Class_03") ||
            istarts_with_ascii(id, L"USB\\Class_08") ||
            istarts_with_ascii(id, L"USB\\Class_09")) {
            return true;
        }
    }
    return false;
}

constexpr bool is_oem_or_inbox_bluetooth_inf(std::wstring_view inf) {
    if (iequals_ascii(inf, L"bth.inf")) return true;
    if (inf.size() <= 7 || !istarts_with_ascii(inf, L"oem") || !iequals_ascii(inf.substr(inf.size() - 4), L".inf"))
        return false;
    for (std::size_t i = 3; i < inf.size() - 4; ++i) {
        if (inf[i] < L'0' || inf[i] > L'9') return false;
    }
    return true;
}

constexpr bool is_native_bluetooth_driver(std::wstring_view inf, std::wstring_view service, bool bluetooth_class) {
    return bluetooth_class && is_oem_or_inbox_bluetooth_inf(inf) && iequals_ascii(service, L"BTHUSB");
}

constexpr bool can_bind_winusb(std::wstring_view instance, bool bluetooth_class,
                               std::span<const std::wstring_view> compatible_ids,
                               bool virtual_usbip_parent) {
    const auto product = usb_product(instance);
    if (virtual_usbip_parent || !product) return false;
    if (has_blocked_usb_class(compatible_ids)) return false;
    if (has_classic_hci_compatible_id(compatible_ids)) return true;
    if (*product == tested_mediatek && is_mediatek_bluetooth_instance(instance)) return true;
    return bluetooth_class;
}
}  // namespace adapter
