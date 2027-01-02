// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "sensor_service.hpp"

namespace motion {
using Bytes = std::span<const std::uint8_t>;

struct Rotation {
    std::uint64_t service;
    double x, y, z, w;
};

struct ImuFrame {
    Rotation rotation;
    std::uint32_t ts1 = 0;
    std::uint32_t ts2 = 0;
    int f26[3]{};
    int f32[3]{};
    int user_accel[3]{};
    int gravity[3]{};
    RemoteHidTarget hid{};
};

inline constexpr std::uint8_t sensor_header[] = {4, 0, 4, 0, 0x17, 0, 0, 0, 0x10, 0};
inline constexpr std::uint8_t remotehid_header[] = {4, 0, 4, 0, 0x17, 0, 0, 8, 0, 0};
// Apple RemoteHID (HID over AACP, RTBuddy channel 0x00000800) used by H1 AirPods (AirPods 3, Pro 1, Max).
inline std::vector<std::uint8_t> remotehid_host_connect(std::uint8_t generation, std::uint8_t side_flag = 0) {
    std::vector<std::uint8_t> packet(std::begin(remotehid_header), std::end(remotehid_header));
    const std::uint8_t body[] = {
        0x08, 0x00,                                        // body length = 8 bytes
        0x00, generation, 0x00, static_cast<std::uint8_t>(side_flag & 0x02u),
        0x00, 0x02, 0x00, 0x00,                            // device=0, len=4, kind=0 (HostConnect)
    };
    packet.insert(packet.end(), std::begin(body), std::end(body));
    return packet;
}

inline std::vector<std::uint8_t> remotehid_set_report(std::uint8_t device_id, std::uint8_t side_flag,
                                                      std::uint32_t interval_us, std::uint8_t generation) {
    std::vector<std::uint8_t> packet(std::begin(remotehid_header), std::end(remotehid_header));
    const std::uint32_t header = (static_cast<std::uint32_t>(device_id & 0x3fu)) | (10u << 7) | (3u << 17);
    const std::uint8_t body[] = {
        0x0e, 0x00,                                        // body length = 14 bytes
        0x00, generation, 0x00, static_cast<std::uint8_t>(side_flag & 0x02u),
        static_cast<std::uint8_t>(header & 0xffu),
        static_cast<std::uint8_t>((header >> 8) & 0xffu),
        static_cast<std::uint8_t>((header >> 16) & 0xffu),
        static_cast<std::uint8_t>((header >> 24) & 0xffu),
        0x02, 0x01,                                        // Feature Report (2), Report ID 1 (Report Interval)
        static_cast<std::uint8_t>(interval_us & 0xffu),
        static_cast<std::uint8_t>((interval_us >> 8) & 0xffu),
        static_cast<std::uint8_t>((interval_us >> 16) & 0xffu),
        static_cast<std::uint8_t>((interval_us >> 24) & 0xffu),
    };
    packet.insert(packet.end(), std::begin(body), std::end(body));
    return packet;
}

// The documented SensorDataWX service setting uses microseconds. An interval of zero stops it.
inline std::vector<std::uint8_t> service_request(std::uint8_t service, std::uint32_t interval,
                                                 std::uint8_t sequence) {
    std::vector<std::uint8_t> packet(std::begin(sensor_header), std::end(sensor_header));
    const std::uint8_t setting[] = {15, 0, 8, sequence, 0x42, 11, 8, service, 0x10, 2, 0x1a, 5, 1};
    packet.insert(packet.end(), std::begin(setting), std::end(setting));
    for (unsigned shift = 0; shift < 32; shift += 8)
        packet.push_back(static_cast<std::uint8_t>(interval >> shift));
    return packet;
}

// One control destination for subscription, interval changes, retries and stop.
// The target changes only after both writes have completed successfully.
class SensorControl {
public:
    explicit SensorControl(std::uint8_t service) : target_{service} {}
    SensorSource target() const { return target_; }
    auto discover() { return remotehid_host_connect(++generation_); }
    auto request(std::uint32_t interval) { return command(target_, interval); }

    template <typename Send>
    void select(SensorSource next, std::uint32_t interval, Send send) {
        if (next == target_) return;
        send(request(0));
        send(command(next, interval));
        target_ = next;
    }

private:
    std::vector<std::uint8_t> command(SensorSource source, std::uint32_t interval) {
        if (source.service == remotehid_service_marker)
            return remotehid_set_report(source.hid.device_id, source.hid.side_flag, interval, ++generation_);
        return service_request(source.service, interval, ++sequence_);
    }

    SensorSource target_;
    std::uint8_t sequence_ = 0, generation_ = 0;
};

struct Field {
    std::uint64_t number;
    unsigned wire;
    std::uint64_t value = 0;
    Bytes bytes{};
};

inline bool varint(Bytes& data, std::uint64_t& value) {
    value = 0;
    for (unsigned shift = 0; shift < 64 && !data.empty(); shift += 7) {
        const auto byte = data.front();
        data = data.subspan(1);
        if (shift == 63 && byte > 1) return false;
        value |= std::uint64_t(byte & 127) << shift;
        if (byte < 128) return true;
    }
    return false;
}

inline std::optional<Field> read_field(Bytes& data) {
    std::uint64_t key;
    if (!varint(data, key) || key < 8 || (key >> 3) > 0x1fffffff) return std::nullopt;
    Field field{key >> 3, static_cast<unsigned>(key & 7)};
    if (field.wire == 0)
        return varint(data, field.value) ? std::optional{field} : std::nullopt;

    std::uint64_t size;
    switch (field.wire) {
        case 1: size = 8; break;
        case 2: if (!varint(data, size)) return std::nullopt; break;
        case 5: size = 4; break;
        default: return std::nullopt;
    }
    if (size > data.size()) return std::nullopt;
    field.bytes = data.first(static_cast<std::size_t>(size));
    data = data.subspan(field.bytes.size());
    return field;
}

inline int s16(Bytes data) {
    int value = data[0] | (int(data[1]) << 8);
    if (value >= 32768) value -= 65536;
    return value;
}

inline std::uint32_t u32(Bytes data) {
    return static_cast<std::uint32_t>(data[0]) |
           (static_cast<std::uint32_t>(data[1]) << 8) |
           (static_cast<std::uint32_t>(data[2]) << 16) |
           (static_cast<std::uint32_t>(data[3]) << 24);
}

inline double q15(Bytes data) {
    return s16(data) / 32768.0;
}

inline std::optional<ImuFrame> decode_imu_frame_block(std::uint64_t service, Bytes block,
                                                      bool remotehid = false) {
    if (!remotehid) {
        if (service > 255 || !valid_sensor_service(static_cast<std::uint8_t>(service)) ||
            block.size() < 58 || block.size() > 128 ||
            block[0] != 1 || block[9] != 3) return std::nullopt;
    } else {
        if (block.size() < 58 || block.size() > 128 || block[0] != 1) return std::nullopt;
    }

    const int x_i = s16(block.subspan(20, 2));
    const int y_i = s16(block.subspan(22, 2));
    const int z_i = s16(block.subspan(24, 2));
    const int gx = s16(block.subspan(44, 2));
    const int gy = s16(block.subspan(46, 2));
    const int gz = s16(block.subspan(48, 2));
    const double g_sq = double(gx) * gx + double(gy) * gy + double(gz) * gz;
    if (remotehid && (g_sq < 250000.0 || g_sq > 2250000.0)) {
        // Guard against non-devmotion6 RemoteHID input reports that lack a ~1 g gravity vector.
        return std::nullopt;
    }
    if (x_i == 0 && y_i == 0 && z_i == 0) {
        // Right after starting motion streaming, AirPods can emit several frames where
        // the quaternion fields are still zero while gravity (bytes 44..49, milli-g)
        // is already non-vertical. Reject uninitialized zero-quaternion frames.
        if (g_sq >= 250000.0 && gz > -0.75 * std::sqrt(g_sq)) return std::nullopt;
    }

    const double x = x_i / 32768.0;
    const double y = y_i / 32768.0;
    const double z = z_i / 32768.0;
    const double squared = x*x + y*y + z*z;
    if (squared > 1.002) return std::nullopt;
    const double w = std::sqrt(std::max(0.0, 1.0 - squared));
    const double magnitude = std::sqrt(squared + w*w);
    ImuFrame frame{};
    frame.rotation = Rotation{service, x/magnitude, y/magnitude, z/magnitude, w/magnitude};
    frame.ts1 = u32(block.subspan(2, 4));
    frame.ts2 = u32(block.subspan(11, 4));
    for (std::size_t i = 0; i < 3; ++i) {
        frame.f26[i] = s16(block.subspan(26 + 2 * i, 2));
        frame.f32[i] = s16(block.subspan(32 + 2 * i, 2));
        frame.user_accel[i] = s16(block.subspan(38 + 2 * i, 2));
    }
    frame.gravity[0] = gx;
    frame.gravity[1] = gy;
    frame.gravity[2] = gz;
    return frame;
}

inline std::optional<Rotation> decode_imu_block(std::uint64_t service, Bytes block) {
    const auto frame = decode_imu_frame_block(service, block);
    return frame ? std::optional{frame->rotation} : std::nullopt;
}

inline std::optional<ImuFrame> decode_imu_report(Bytes data) {
    std::uint64_t service = 0;
    Bytes block;
    while (!data.empty()) {
        const auto field = read_field(data);
        if (!field) return std::nullopt;
        if (field->number == 1 && field->wire == 0) service = field->value;
        if (field->number == 3 && field->wire == 2) block = field->bytes;
    }
    return decode_imu_frame_block(service, block);
}

inline std::optional<ImuFrame> decode_compact_imu_report(Bytes data) {
    // Compact SensorDataWX top-level field 3: 2-byte little-endian service ID
    // followed directly by the 58..128-byte IMU report block (emitted by AirPods
    // Pro 3 alongside active A2DP audio instead of nested field 7).
    if (data.size() < 60 || data.size() > 130) return std::nullopt;
    const std::uint16_t service = static_cast<std::uint16_t>(data[0] | (std::uint16_t(data[1]) << 8));
    return decode_imu_frame_block(service, data.subspan(2));
}

inline std::optional<Rotation> decode_report(Bytes data) {
    const auto frame = decode_imu_report(data);
    return frame ? std::optional{frame->rotation} : std::nullopt;
}

inline std::optional<Rotation> decode_compact_report(Bytes data) {
    const auto frame = decode_compact_imu_report(data);
    return frame ? std::optional{frame->rotation} : std::nullopt;
}

inline std::optional<RemoteHidTarget> find_remotehid_devmotion6(Bytes data) {
    if (data.size() < 16 || !std::equal(std::begin(remotehid_header), std::end(remotehid_header), data.begin()))
        return std::nullopt;
    const auto body_len = std::size_t(data[10] | (unsigned(data[11]) << 8));
    if (body_len < 4 || body_len > data.size() - 12) return std::nullopt;
    const Bytes body = data.subspan(12, body_len);
    if (body[0] != 0) return std::nullopt;
    const std::uint8_t side_flag = static_cast<std::uint8_t>(body[3] & 0x02u);

    constexpr std::string_view marker = "devmotion6";
    for (std::size_t pos = 4; pos + 4 <= body.size();) {
        const std::uint32_t h = u32(body.subspan(pos, 4));
        const std::uint8_t dev_id = static_cast<std::uint8_t>(h & 0x3fu);
        const std::size_t sub_len = (h >> 7) & 0x3ffu;
        const unsigned kind = (h >> 17) & 0x7u;
        if (sub_len < 4 || sub_len > body.size() - pos) break;
        if (kind == 0 && dev_id != 0 && sub_len > 4 + marker.size()) {
            const Bytes payload = body.subspan(pos + 4, sub_len - 4);
            const std::string_view text(reinterpret_cast<const char*>(payload.data()), payload.size());
            if (text.find(marker) != std::string_view::npos) {
                return RemoteHidTarget{dev_id, side_flag};
            }
        }
        pos += sub_len;
    }
    return std::nullopt;
}

inline std::vector<ImuFrame> decode_remotehid_imu_frames(Bytes data,
                                                         std::optional<std::uint8_t> expected_device = std::nullopt) {
    if (data.size() < 16 || !std::equal(std::begin(remotehid_header), std::end(remotehid_header), data.begin()))
        return {};
    const auto body_len = std::size_t(data[10] | (unsigned(data[11]) << 8));
    if (body_len < 4 || body_len > data.size() - 12) return {};
    const Bytes body = data.subspan(12, body_len);
    if (body[0] != 0) return {};

    std::vector<ImuFrame> samples;
    for (std::size_t pos = 4; pos + 4 <= body.size();) {
        const std::uint32_t h = u32(body.subspan(pos, 4));
        const std::uint8_t dev_id = static_cast<std::uint8_t>(h & 0x3fu);
        const std::size_t sub_len = (h >> 7) & 0x3ffu;
        const unsigned kind = (h >> 17) & 0x7u;
        const bool has_ts = (h & (1u << 20)) != 0;
        const bool is_resp = (h & (1u << 21)) != 0;
        const bool has_status = (h & (1u << 22)) != 0;
        if (sub_len < 4 || sub_len > body.size() - pos) break;
        const Bytes sub = body.subspan(pos, sub_len);
        pos += sub_len;

        if (kind != 2 || !dev_id || is_resp || has_status) continue;
        if (expected_device && dev_id != *expected_device) continue;
        const std::size_t data_offset = has_ts ? 13u : 5u;
        if (sub.size() < data_offset + 58u || sub[4] != 0x00) continue;
        if (auto sample = decode_imu_frame_block(remotehid_service_marker, sub.subspan(data_offset), true)) {
            sample->hid = {dev_id, static_cast<std::uint8_t>(body[3] & 2u)};
            samples.push_back(*sample);
        }
    }
    return samples;
}

inline std::vector<ImuFrame> decode_imu_frames(Bytes data) {
    if (data.size() >= 16 && std::equal(std::begin(remotehid_header), std::end(remotehid_header), data.begin())) {
        return decode_remotehid_imu_frames(data);
    }
    if (data.size() < 12 || !std::equal(std::begin(sensor_header), std::end(sensor_header), data.begin()))
        return {};
    const auto size = std::size_t(data[10] | (unsigned(data[11]) << 8));
    if (size > data.size() - 12) return {};

    std::vector<ImuFrame> samples;
    data = data.subspan(12, size);
    while (!data.empty()) {
        const auto field = read_field(data);
        if (!field) return {};
        if (field->wire != 2) continue;
        if (field->number == 7) {
            if (const auto sample = decode_imu_report(field->bytes)) samples.push_back(*sample);
        } else if (field->number == 3) {
            if (const auto sample = decode_compact_imu_report(field->bytes)) samples.push_back(*sample);
        }
    }
    return samples;
}

inline std::vector<Rotation> decode(Bytes data) {
    const auto frames = decode_imu_frames(data);
    std::vector<Rotation> samples;
    samples.reserve(frames.size());
    for (const auto& frame : frames) samples.push_back(frame.rotation);
    return samples;
}

inline double separation_deg(const Rotation& a, const Rotation& b) {
    const double dot = a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w;
    return 114.59155902616465 * std::acos(std::clamp(std::abs(dot), 0.0, 1.0));
}
}  // namespace motion
