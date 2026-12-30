// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
#include <iomanip>
#include <sstream>

#include "adapter_quirks.hpp"
#include "usbip.hpp"

namespace radio {
inline bool is_usb_hci_command(const usbip::Urb& urb) {
    return urb.endpoint == 0 && !urb.read && (urb.setup[0] == 0x20 || urb.setup[0] == 0x21) && urb.setup[1] == 0;
}

inline std::string format_control_trace(const usbip::Urb& urb, std::uint32_t actual, std::int32_t status,
                                        std::uint32_t win32_error, usbip::Bytes outgoing) {
    const auto& setup = urb.setup;
    std::ostringstream line;
    line << (urb.read ? "CTRL IN " : "CTRL OUT ") << std::hex << std::setfill('0')
         << std::setw(2) << unsigned(setup[0]) << '/' << std::setw(2) << unsigned(setup[1])
         << " val=" << usbip::little16(setup, 2) << " idx=" << usbip::little16(setup, 4) << std::dec
         << " req=" << urb.length << " act=" << actual << " st=" << status << " w32=" << win32_error;
    if (is_usb_hci_command(urb) && outgoing.size() >= 3) {
        line << " op=0x" << std::hex << std::setw(4) << usbip::little16(outgoing, 0)
             << " len=" << std::dec << unsigned(outgoing[2]);
    }
    return line.str();
}

inline bool command_complete_has_status(std::uint16_t opcode, adapter::Vendor vendor) {
    if (opcode == 0) return false;
    if ((opcode & 0xfc00) != 0xfc00) return true;
    // Vendor-specific return layouts vary. These startup commands use a status byte first.
    if (vendor == adapter::Vendor::intel)
        return opcode == 0xfc01 || opcode == 0xfc05 || opcode == 0xfc09 || opcode == 0xfc0d;
    return vendor == adapter::Vendor::mediatek && opcode == 0xfc38;
}

inline std::string format_pipe_trace(usbip::Byte endpoint, std::uint32_t actual, std::int32_t status,
                                     std::uint32_t win32_error, usbip::Bytes event, adapter::Vendor vendor) {
    std::ostringstream line;
    line << "PIPE ep=0x" << std::hex << std::setfill('0') << std::setw(2) << unsigned(endpoint) << std::dec
         << " act=" << actual << " st=" << status << " w32=" << win32_error;
    event = event.first(std::min<std::size_t>(actual, event.size()));
    if (status != 0 || event.size() < 2) return line.str();

    const auto code = event[0];
    line << " evt=0x" << std::hex << std::setw(2) << unsigned(code);
    const auto parameters = event[1];
    if (parameters > event.size() - 2) return line.str();
    // Inspect only the first framed event. Later bytes may belong to another event.
    if (code == 0x0e && parameters >= 4) {
        const auto opcode = usbip::little16(event, 3);
        line << " op=0x" << std::setw(4) << opcode;
        if (command_complete_has_status(opcode, vendor)) line << " rc=0x" << std::setw(2) << unsigned(event[5]);
    } else if (code == 0x0f && parameters == 4) {
        line << " op=0x" << std::setw(4) << usbip::little16(event, 4)
             << " rc=0x" << std::setw(2) << unsigned(event[2]);
    } else if (code == 0xff && parameters >= 1 && vendor == adapter::Vendor::intel) {
        line << " sub=0x" << std::setw(2) << unsigned(event[2]);
    }
    return line.str();
}
}  // namespace radio
