// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#include "../src/aap_requests.hpp"
#include "../src/battery.hpp"
#include "../src/head_pose.hpp"
#include "../src/inertial_6dof.hpp"
#include "../src/radio_hci.hpp"
#include "../src/udp_telemetry.hpp"
#include "../src/yaw_drift.hpp"

#include <bit>
#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
class Rng {
public:
    explicit Rng(std::uint64_t seed) : state_(seed) {}

    std::uint64_t next() {
        std::uint64_t z = (state_ += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    std::size_t index(std::size_t bound) { return bound ? static_cast<std::size_t>(next() % bound) : 0; }
    std::uint8_t byte() { return static_cast<std::uint8_t>(next() & 0xff); }

private:
    std::uint64_t state_;
};

void check(bool holds, const char* message) {
    if (!holds) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

std::vector<std::uint8_t> mutate(const std::vector<std::uint8_t>& seed, Rng& rng) {
    auto out = seed;
    const std::size_t ops = 1 + rng.index(5);
    for (std::size_t i = 0; i < ops; ++i) {
        switch (rng.index(6)) {
            case 0:  // Flip bit
                if (!out.empty()) out[rng.index(out.size())] ^= static_cast<std::uint8_t>(1u << rng.index(8));
                break;
            case 1:  // Replace byte with boundary value
                if (!out.empty()) {
                    constexpr std::uint8_t interesting[] = {0, 1, 2, 4, 7, 8, 14, 16, 27, 48, 58, 0x7f, 0x80, 0xfe, 0xff};
                    out[rng.index(out.size())] = interesting[rng.index(std::size(interesting))];
                }
                break;
            case 2:  // Truncate
                if (!out.empty()) out.resize(rng.index(out.size()));
                break;
            case 3:  // Extend with random bytes
                if (out.size() < 256) {
                    const std::size_t add = 1 + rng.index(24);
                    for (std::size_t k = 0; k < add; ++k) out.push_back(rng.byte());
                }
                break;
            case 4:  // Insert byte in middle
                if (out.size() < 256) out.insert(out.begin() + static_cast<std::ptrdiff_t>(rng.index(out.size() + 1)), rng.byte());
                break;
            case 5:  // Overwrite 2-byte length-like field
                if (out.size() >= 4) {
                    const std::size_t pos = rng.index(out.size() - 1);
                    const std::uint16_t len = static_cast<std::uint16_t>(rng.next() & 0xffff);
                    out[pos] = static_cast<std::uint8_t>(len);
                    out[pos + 1] = static_cast<std::uint8_t>(len >> 8);
                }
                break;
        }
    }
    return out;
}

std::vector<std::vector<std::uint8_t>> build_corpus() {
    std::vector<std::uint8_t> pose(std::begin(motion::sensor_header), std::end(motion::sensor_header));
    pose.insert(pose.end(), {64, 0, 0x3a, 62, 8, 16, 0x1a, 58});
    pose.resize(76, 0);
    pose[18] = 1;
    pose[27] = 3;

    const std::vector<std::uint8_t> battery{4, 0, 4, 0, 4, 0, 3, 2, 1, 79, 2, 1, 4, 1, 83, 2, 1, 8, 1, 0, 4, 1};
    const std::vector<std::uint8_t> composite_cfg{
        9, 2, 52, 0, 2, 1, 0, 0x80, 50, 9, 4, 0, 0, 3, 0xe0, 1, 1, 0,
        7, 5, 0x81, 3, 16, 0, 1, 7, 5, 0x82, 2, 0, 2, 0, 7, 5, 0x02, 2, 0, 2, 0,
        9, 4, 1, 0, 0, 0xff, 0, 0, 0, 4, 0x24, 0, 0,
    };
    std::vector<std::uint8_t> urb(usbip::urb_header_size, 0);
    urb[3] = 1;
    urb[15] = 1;
    urb[27] = 64;
    urb[32] = 0xff;
    urb[33] = 0xff;
    urb[34] = 0xff;
    urb[35] = 0xff;

    const std::vector<std::uint8_t> compact_pose{
        0x04,0x00,0x04,0x00,0x17,0x00,0x00,0x00,0x10,0x00,0x43,0x00,
        0x08,0x87,0x46,0x10,0x03,0x1a,0x3c,0x10,0x00,
        0x01,0xc0,0x18,0x62,0xc2,0xa9,0x08,0x00,0x00,0x03,0x00,0x43,0x11,0xe2,0x53,0x23,0x00,0x00,0x00,0x00,
        0xcb,0x98,0x3b,0xf6,0x0a,0xf2,0x0d,0x00,0x12,0x00,0xef,0xff,0x57,0x85,0x03,0xcd,0x63,0x04,
        0x01,0x00,0x07,0x00,0x02,0x00,0xf1,0xfe,0xaf,0x03,0x44,0x01,0x21,0x14,0xc8,0x38,0xf5,0x8c,0x00,0x00
    };

    // RemoteHID (0x00000800) DeviceConnect + InputReport seeds for AirPods 3 / H1 fuzzing.
    std::vector<std::uint8_t> rh_connect(std::begin(motion::remotehid_header), std::end(motion::remotehid_header));
    const std::string rh_plist = "<string>devmotion6</string>";
    const std::size_t rh_c_sub = 4 + rh_plist.size();
    const std::size_t rh_c_body = 4 + rh_c_sub;
    rh_connect.push_back(static_cast<std::uint8_t>(rh_c_body & 0xff));
    rh_connect.push_back(static_cast<std::uint8_t>((rh_c_body >> 8) & 0xff));
    rh_connect.insert(rh_connect.end(), {0x00, 0x01, 0x00, 0x00});
    const std::uint32_t rh_ch = 7u | (static_cast<std::uint32_t>(rh_c_sub) << 7);
    rh_connect.insert(rh_connect.end(), {
        static_cast<std::uint8_t>(rh_ch & 0xff), static_cast<std::uint8_t>((rh_ch >> 8) & 0xff),
        static_cast<std::uint8_t>((rh_ch >> 16) & 0xff), static_cast<std::uint8_t>((rh_ch >> 24) & 0xff)
    });
    rh_connect.insert(rh_connect.end(), rh_plist.begin(), rh_plist.end());

    std::vector<std::uint8_t> rh_input(std::begin(motion::remotehid_header), std::end(motion::remotehid_header));
    const std::size_t rh_i_sub = 13 + 58;
    const std::size_t rh_i_body = 4 + rh_i_sub;
    rh_input.push_back(static_cast<std::uint8_t>(rh_i_body & 0xff));
    rh_input.push_back(static_cast<std::uint8_t>((rh_i_body >> 8) & 0xff));
    rh_input.insert(rh_input.end(), {0x00, 0x02, 0x00, 0x00});
    const std::uint32_t rh_ih = 7u | (static_cast<std::uint32_t>(rh_i_sub) << 7) | (2u << 17) | (1u << 20);
    rh_input.insert(rh_input.end(), {
        static_cast<std::uint8_t>(rh_ih & 0xff), static_cast<std::uint8_t>((rh_ih >> 8) & 0xff),
        static_cast<std::uint8_t>((rh_ih >> 16) & 0xff), static_cast<std::uint8_t>((rh_ih >> 24) & 0xff),
        0x00, 0, 0, 0, 0, 0, 0, 0, 0
    });
    std::array<std::uint8_t, 58> rh_blk{};
    rh_blk[0] = 1;
    rh_blk[20] = 0x00; rh_blk[21] = 0x10;
    rh_blk[48] = 0x18; rh_blk[49] = 0xfc;  // -1000 milli-g
    rh_input.insert(rh_input.end(), rh_blk.begin(), rh_blk.end());

    return {
        pose,
        compact_pose,
        rh_connect,
        rh_input,
        motion::remotehid_host_connect(1),
        motion::remotehid_set_report(7, 0, 20'000, 2),
        battery,
        motion::service_request(16, 20'000, 1),
        std::vector<std::uint8_t>(aap::hello.begin(), aap::hello.end()),
        composite_cfg,
        urb,
        {0x0e, 11, 1, 5, 0x10, 0, 0xfd, 3, 0, 8, 0, 0, 0},
        {3, 11, 0, 0x27, 0, 0xff, 0xee, 0xdd, 0xcc, 0xbb, 0xaa, 1, 1},
        {0x27, 0x20, 12, 0, 8, 0, 1, 0, 2, 1, 4, 0, 1, 0x10, 0x44, 0},
    };
}

std::size_t configured_iterations(int argc, char** argv) {
    std::string_view raw;
    if (argc > 1) raw = argv[1];
    else if (const char* env = std::getenv("FUZZ_ITERATIONS")) raw = env;
    if (raw.empty()) return 200'000;
    std::size_t count = 0;
    const auto [end, ec] = std::from_chars(raw.data(), raw.data() + raw.size(), count);
    return (ec == std::errc{} && end == raw.data() + raw.size() && count > 0) ? count : 200'000;
}

void check_telemetry(Rng& rng) {
    const auto random_double = [&] { return std::bit_cast<double>(rng.next()); };
    const auto mode = static_cast<std::uint32_t>(rng.index(5));
    const auto opentrack_port = static_cast<std::uint32_t>(rng.index(70'000));
    const auto json_port = rng.index(3) == 0 ? opentrack_port : static_cast<std::uint32_t>(rng.index(70'000));
    const auto config = telemetry::udp_config_from_profile(mode, opentrack_port, json_port);
    check(telemetry::valid_udp_config(config), "mutated UDP profile values produce a valid configuration");
    check(telemetry::unpack_udp_config(telemetry::pack_udp_config(config)) == config,
          "UDP configuration round-trips through the packed representation");

    const auto service = rng.byte();
    const telemetry::FramePacket frame{
        rng.next(), rng.next(), service,
        {0, 0, 0, random_double(), random_double(), random_double()},
        {service, random_double(), random_double(), random_double(), random_double()},
        {service, random_double(), random_double(), random_double(), random_double()},
        {},
    };
    std::array<char, 512> output{};
    const auto size = telemetry::format_json_packet(frame, output);
    check(size > 0 && size <= output.size(), "mutated values fit in the telemetry buffer");
    const std::string_view json(output.data(), size);
    check(json.starts_with("{\"app\":\"PodMotion\",") && json.ends_with("}\n") &&
          json.find("nan") == std::string_view::npos && json.find("inf") == std::string_view::npos,
          "telemetry encoding retains a finite newline-delimited JSON object");
    const auto capacity = rng.index(output.size() + 1);
    output.fill('\x7f');
    const auto limited = telemetry::format_json_packet(frame, std::span(output).first(capacity));
    check(limited == (capacity < size ? 0 : size), "telemetry reports insufficient buffer space");
    check(std::all_of(output.begin() + static_cast<std::ptrdiff_t>(capacity), output.end(),
                      [](char value) { return value == '\x7f'; }),
          "telemetry writes are limited to the supplied span");
}
}  // namespace

int main(int argc, char** argv) {
    const std::size_t iterations = configured_iterations(argc, argv);
    const auto corpus = build_corpus();
    const std::array<std::uint8_t, 18> valid_dev_desc{18, 1, 0, 2, 0xe0, 1, 1, 64, 0x89, 0x04, 0x11, 0xe1, 0, 1, 0, 0, 0, 1};
    Rng rng(0x20261129a170dc5ULL);
    Rng telemetry_rng(0x20261130d6f0c3ULL);

    radio::HciMux mux;
    airpods::BatteryLevels battery{};
    const auto fuzz_axes = head_pose::calibrate({0, 0, -1}, {0, -1, 0});
    const auto fuzz_ref = head_pose::recenter(fuzz_axes, {16, 0, 0, 0, 1});
    inertial_6dof::Estimator lean_est;
    head_pose::EquatorStabilizer eq_stab;
    head_pose::YawDriftCompensator yaw_comp;
    auto fuzz_clock = head_pose::YawDriftCompensator::Clock::time_point{};

    for (std::size_t i = 0; i < iterations; ++i) {
        const auto data = (i % 8 == 0) ? std::vector<std::uint8_t>{} : mutate(corpus[rng.index(corpus.size())], rng);
        const std::span<const std::uint8_t> bytes(data);

        for (const auto& imu : motion::decode_imu_frames(bytes)) {
            const auto& q = imu.rotation;
            const double norm = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
            check(std::isfinite(norm) && std::abs(norm - 1.0) < 1e-6, "decoded quaternion is normalized");
            const auto mode = static_cast<inertial_6dof::Mode>(i & 3u);
            const auto ot = head_pose::opentrack(fuzz_ref, q);
            const auto pos = lean_est.update(mode, fuzz_ref, imu, ot[4], 0.02);
            check(std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2]) &&
                  pos[0] == 0.0 && pos[1] == 0.0 && pos[2] <= 0.0 && pos[2] >= -25.0,
                  "6-DOF Z-axis estimator stays finite and within physical bounds");
            fuzz_clock += std::chrono::milliseconds(1 + (i % 60));
            const double gx = imu.f26[0] * inertial_6dof::Estimator::gyro_scale_deg_s;
            const double gy = imu.f26[1] * inertial_6dof::Estimator::gyro_scale_deg_s;
            const double gz = imu.f26[2] * inertial_6dof::Estimator::gyro_scale_deg_s;
            const double g_mag = std::sqrt(gx * gx + gy * gy + gz * gz);
            const auto q_stab = eq_stab.apply(q, g_mag);
            const double stab_norm = q_stab.x * q_stab.x + q_stab.y * q_stab.y + q_stab.z * q_stab.z + q_stab.w * q_stab.w;
            check(std::isfinite(stab_norm) && std::abs(stab_norm - 1.0) < 1e-6 && q_stab.w >= 0.0,
                  "equator-stabilized quaternion stays normalized in canonical w>=0 hemisphere");
            const double yaw_out = yaw_comp.apply(q_stab, ot[3], ot[4], ot[5], fuzz_clock, g_mag,
                                                  imu.ts1 != 0 ? std::optional<std::uint32_t>{imu.ts1} : std::nullopt);
            check(std::isfinite(yaw_out) && yaw_out >= -180.0 && yaw_out <= 180.0 &&
                  std::isfinite(yaw_comp.bias_rate_deg_s()) &&
                  std::abs(yaw_comp.bias_rate_deg_s()) <= head_pose::YawDriftCompensator::max_bias_rate_deg_s,
                  "yaw drift compensator stays finite and within physical MEMS bias bounds");
        }

        (void)motion::find_remotehid_devmotion6(bytes);
        (void)airpods::update_battery(bytes, battery);
        check(!battery.left || *battery.left <= 100, "left battery stays in bounds");
        check(!battery.right || *battery.right <= 100, "right battery stays in bounds");
        check(!battery.charging_case || *battery.charging_case <= 100, "case battery stays in bounds");

        bool starts = false;
        if (aap::allowed_request(bytes, &starts)) {
            const auto sz = bytes.size();
            check(sz == 10 || sz == 14 || sz == 16 || sz == 20 || sz == 26 || sz == 27,
                  "allowlisted AAP request has expected fixed size");
        }

        (void)usbip::operation(bytes);
        if (bytes.size() >= usbip::urb_header_size) {
            if (const auto urb = usbip::parse_urb(bytes.first(usbip::urb_header_size))) {
                if (urb->command == usbip::command_submit) {
                    check(urb->length <= usbip::max_transfer && urb->endpoint <= 15, "parsed URB obeys bounds");
                }
            }
        }
        (void)usbip::from_descriptors(valid_dev_desc, bytes, 2);
        (void)usbip::classic_hci_configuration(bytes, 0x81, 0x82, 0x02, true);
        (void)usbip::mediatek_configuration(bytes);
        (void)usbip::mediatek_control(bytes);

        if (i % 256 == 0) {
            mux = radio::HciMux{};
            mux.controller_event(std::array<std::uint8_t, 13>{0x0e, 11, 1, 5, 0x10, 0, 0xfd, 3, 0, 8, 0, 0, 0});
            mux.controller_event(std::array<std::uint8_t, 13>{3, 11, 0, 0x27, 0, 0xff, 0xee, 0xdd, 0xcc, 0xbb, 0xaa, 1, 1});
            (void)mux.open(0xaabbccddeeffULL);
        }
        switch (i % 4) {
            case 0: (void)mux.controller_event(bytes); break;
            case 1: (void)mux.controller_acl(bytes); break;
            case 2: mux.windows_acl(bytes); break;
            case 3: mux.windows_command(bytes); break;
        }
        (void)mux.next_to_controller();
        (void)mux.receive();

        if (i % 32 == 0) {
            check_telemetry(telemetry_rng);
            std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            std::istringstream stream(text);
            try {
                const auto axes = head_pose::parse_axes(stream);
                const auto pose = head_pose::opentrack(head_pose::recenter(axes, {16, 0, 0, 0, 1}), {16, 0, 0, 0, 1});
                check(std::isfinite(pose[3]) && std::isfinite(pose[4]) && std::isfinite(pose[5]),
                      "parsed calibration axes produce finite Euler angles");
            } catch (const std::exception&) {
                // Malformed text inputs are expected to throw cleanly.
            }
        }
    }

    std::cout << "Deterministic mutation fuzz checks passed (" << iterations << " iterations).\n";
}
