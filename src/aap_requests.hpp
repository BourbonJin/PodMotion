// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

#include "motion.hpp"

namespace aap {
inline constexpr std::array<std::uint8_t, 16> hello{0, 0, 4, 0, 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0};
inline constexpr std::array<std::uint8_t, 14> features{4, 0, 4, 0, 0x4d, 0, 0xd7, 0, 0, 0, 0, 0, 0, 0};
inline constexpr std::array<std::uint8_t, 10> notifications{4, 0, 4, 0, 0x0f, 0, 255, 255, 255, 255};

inline bool valid_service_request(motion::Bytes packet, bool* active_stream = nullptr) {
    if (packet.size() != 27) return false;
    if (!std::equal(std::begin(motion::sensor_header), std::end(motion::sensor_header), packet.begin()))
        return false;
    const std::uint8_t service = packet[17];
    if (!motion::scannable_sensor_service(service)) return false;
    const std::uint8_t expected_prefix[] = {15, 0, 8};
    if (!std::equal(std::begin(expected_prefix), std::end(expected_prefix), packet.begin() + 10)) return false;
    // packet[13] is the 1-byte sequence number.
    const std::uint8_t expected_middle[] = {0x42, 11, 8};
    if (!std::equal(std::begin(expected_middle), std::end(expected_middle), packet.begin() + 14)) return false;
    const std::uint8_t expected_tail[] = {0x10, 2, 0x1a, 5, 1};
    if (!std::equal(std::begin(expected_tail), std::end(expected_tail), packet.begin() + 18)) return false;

    const std::uint32_t interval = std::uint32_t(packet[23]) |
                                   (std::uint32_t(packet[24]) << 8) |
                                   (std::uint32_t(packet[25]) << 16) |
                                   (std::uint32_t(packet[26]) << 24);
    if (interval != 0 && (interval < 10'000 || interval > 100'000)) return false;
    if (active_stream) *active_stream = interval != 0;
    return true;
}

inline bool valid_remotehid_request(motion::Bytes packet, bool* active_stream = nullptr) {
    if (packet.size() < 20 ||
        !std::equal(std::begin(motion::remotehid_header), std::end(motion::remotehid_header), packet.begin())) {
        return false;
    }
    if (packet[12] != 0 || packet[14] != 0 || (packet[15] & ~0x02u) != 0) return false;
    // HostConnect: 20 bytes total, body_len=8, sub-packet header 0x00000200 (dev=0, len=4, kind=0).
    if (packet.size() == 20) {
        if (packet[10] != 0x08 || packet[11] != 0x00) return false;
        if (packet[16] != 0x00 || packet[17] != 0x02 || packet[18] != 0x00 || packet[19] != 0x00) return false;
        if (active_stream) *active_stream = false;
        return true;
    }
    // SetReport (Feature Report 1 = Report Interval): 26 bytes total, body_len=14.
    if (packet.size() == 26) {
        if (packet[10] != 0x0e || packet[11] != 0x00) return false;
        const std::uint32_t h = std::uint32_t(packet[16]) |
                                (std::uint32_t(packet[17]) << 8) |
                                (std::uint32_t(packet[18]) << 16) |
                                (std::uint32_t(packet[19]) << 24);
        const std::uint8_t dev_id = static_cast<std::uint8_t>(h & 0x3fu);
        if (dev_id == 0 || (h & ~0x3fu) != ((10u << 7) | (3u << 17))) return false;
        if (packet[20] != 0x02 || packet[21] != 0x01) return false;
        const std::uint32_t interval = std::uint32_t(packet[22]) |
                                       (std::uint32_t(packet[23]) << 8) |
                                       (std::uint32_t(packet[24]) << 16) |
                                       (std::uint32_t(packet[25]) << 24);
        if (interval != 0 && (interval < 10'000 || interval > 100'000)) return false;
        if (active_stream) *active_stream = interval != 0;
        return true;
    }
    return false;
}

inline bool allowed_request(motion::Bytes packet, bool* starts_stream = nullptr) {
    if (starts_stream) *starts_stream = false;
    if (std::ranges::equal(packet, hello) ||
        std::ranges::equal(packet, features) ||
        std::ranges::equal(packet, notifications)) {
        return true;
    }
    return valid_service_request(packet, starts_stream) || valid_remotehid_request(packet, starts_stream);
}
}  // namespace aap
