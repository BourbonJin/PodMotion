// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#include "../src/app_metadata.hpp"
#include "../src/aap_requests.hpp"
#include "../src/backend_status.hpp"
#include "../src/battery.hpp"
#include "../src/bluetooth_address.hpp"
#include "../src/client_config.hpp"
#include "../src/client_i18n.hpp"
#include "../src/head_pose.hpp"
#include "../src/inertial_6dof.hpp"
#include "../src/pitch_calibration.hpp"
#include "../src/sensor_service.hpp"
#include "../src/update_check.hpp"
#include "../src/yaw_drift.hpp"

#include <array>
#include <cstdlib>
#include <iostream>

namespace {
void check(bool holds, const char* description) {
    if (!holds) {
        std::cerr << "FAIL: " << description << '\n';
        std::exit(1);
    }
}

void check_sampling() {
    using namespace std::chrono_literals;
    using Clock = motion::RateVerifier::Clock;
    const auto start = Clock::time_point{};
    for (const auto requested : {10'000u, 16'667u}) {
        motion::RateVerifier rate;
        rate.request(requested);
        check(rate.status().requested_interval_us == requested && !rate.status().sent_interval_us,
              "requested interval is not a successful write");
        rate.sent(start);
        const auto generation = rate.status().generation;
        std::uint32_t ts = 0xfffe0000; // Exercise wrap inside a window.
        for (int i = 0; i < 30; ++i) rate.observe(42, start + i * 10ms);
        const auto samples = [&](Clock::time_point since, int count, std::uint32_t ticks) {
            for (int i = 0; i < count; ++i) {
                // Two valid IMU subframes arrive together in each AAP packet.
                rate.observe(ts, since + (i / 2) * 40ms);
                ts += ticks;
            }
        };
        samples(start + 300ms, 100, 78'265);
        check(rate.status().observed_interval_us == 20'000 && !rate.retry_due() && !rate.status().still_50hz,
              "ignore transition and require two complete slow windows");
        rate.observe(ts, start + 2300ms);
        check(rate.retry_due() && rate.status().sent_interval_us == requested && !rate.status().retried,
              "both high targets retry only after two 50 Hz windows");
        rate.sent(start + 2300ms, true);
        check(rate.status().generation == generation && rate.status().retried &&
              !rate.status().observed_interval_us && !rate.retry_due(), "retry restarts observation in the same generation");
        samples(start + 2600ms, 100, 78'265);
        check(!rate.status().still_50hz, "do not warn until retry has two fresh observation windows");
        samples(start + 4600ms, 151, 78'265);
        check(rate.status().still_50hz && !rate.retry_due() && rate.status().requested_interval_us == requested &&
              rate.status().sent_interval_us == requested, "session warning cannot overwrite the request or trigger a retry loop");
        samples(start + 7640ms, 60, requested == 10'000 ? 39'133 : 65'222);
        check(!rate.status().still_50hz && !rate.retry_due(), "late adoption clears warning using hardware cadence");
        rate.sent(start + 9s);
        check(rate.status().generation == generation + 1 && !rate.status().retried && !rate.status().observed_interval_us,
              "source migration clears evidence and grants a new generation");
    }
    motion::RateVerifier rate;
    rate.request(10'000);
    rate.sent(start);
    for (int i = 0; i <= 50; ++i) rate.observe(0, start + 300ms + i * 20ms);
    for (int i = 0; i <= 50; ++i) rate.observe(0, start + 2s + i * 20ms);
    check(!rate.retry_due() && rate.status().observed_interval_us == 20'000, "a long gap breaks consecutive windows");
    for (int i = 1; i <= 50; ++i) rate.observe(0, start + 3s + i * 20ms);
    check(rate.retry_due(), "all-zero timestamps fall back to decoded frame counts");
    rate.request(20'000);
    check(rate.status().sent_interval_us == 10'000, "a pending write keeps the prior sent interval");
    rate.sent(start + 4s);
    for (int i = 0; i <= 150; ++i) rate.observe(0, start + 4300ms + i * 20ms);
    check(!rate.retry_due() && !rate.status().still_50hz, "50 Hz selection cancels any prior retry");
    rate.request(16'667);
    rate.sent(start + 8s);
    for (int i = 0; i <= 180; ++i) rate.observe(65'222u * i, start + 8300ms + i * 16667us);
    check(!rate.retry_due() && rate.status().observed_interval_us == 16'667, "60 Hz quantization is not a 50 Hz refusal");
    check(std::wstring_view(client_i18n::strings(false).sampling_still_50hz).find(L"约 50 Hz") != std::wstring_view::npos &&
          std::wstring_view(client_i18n::strings(true).sampling_still_50hz).find(L"about 50 Hz") != std::wstring_view::npos,
          "both locales explain measured fallback");
}

std::vector<std::uint8_t> packet(std::uint8_t service, int x_q15, int y_q15 = 0) {
    std::vector<std::uint8_t> data(std::begin(motion::sensor_header), std::end(motion::sensor_header));
    // One SensorDataWX field 7 containing a service number and a 58-byte report.
    data.insert(data.end(), {64, 0, 0x3a, 62, 8, service, 0x1a, 58});
    data.resize(76, 0);
    data[18] = 1;
    data[27] = 3;
    const auto put = [&](std::size_t offset, int value) {
        const auto bits = static_cast<std::uint16_t>(value);
        data[offset] = static_cast<std::uint8_t>(bits);
        data[offset + 1] = static_cast<std::uint8_t>(bits >> 8);
    };
    put(38, x_q15);
    put(40, y_q15);
    return data;
}
}  // namespace

int main() {
    check_sampling();
    {
        const auto base = packet(16, 1024);
        const auto expected = motion::decode(base);
        auto extended = base;
        extended.insert(extended.end(), {0xde, 0xad, 0xbe, 0xef});
        for (const auto offset : {10, 13, 17}) extended[offset] += 4;
        const auto decoded = motion::decode(extended);
        check(expected.size() == 1 && decoded.size() == 1 &&
              decoded.front().x == expected.front().x && decoded.front().w == expected.front().w,
              "ignore trailing SensorDataWX firmware extension bytes");
        auto report = std::vector<std::uint8_t>{8, 16, 0x1a, 0x80, 1};
        report.insert(report.end(), base.begin() + 18, base.end());
        report.resize(5 + 128);
        check(motion::decode_report(report).has_value(), "accept the maximum extended pose report length");
        report[3] = 0x81;
        report.push_back(0);
        check(!motion::decode_report(report), "reject an oversized pose report");
    }
    {
        // Compact top-level field 3 format: 2-byte LE service ID + 58-byte IMU block
        // (emitted by AirPods Pro 3 when A2DP audio is playing alongside SensorDataWX).
        const std::array<std::uint8_t, 79> compact_real{
            0x04,0x00,0x04,0x00,0x17,0x00,0x00,0x00,0x10,0x00,0x43,0x00,
            0x08,0x87,0x46,0x10,0x03,0x1a,0x3c,
            0x10,0x00,
            0x01,0xc0,0x18,0x62,0xc2,0xa9,0x08,0x00,0x00,0x03,0x00,0x43,0x11,0xe2,0x53,0x23,0x00,0x00,0x00,0x00,
            0xcb,0x98,0x3b,0xf6,0x0a,0xf2,0x0d,0x00,0x12,0x00,0xef,0xff,0x57,0x85,0x03,0xcd,0x63,0x04,
            0x01,0x00,0x07,0x00,0x02,0x00,0xf1,0xfe,0xaf,0x03,0x44,0x01,0x21,0x14,0xc8,0x38,0xf5,0x8c,0x00,0x00
        };
        const auto decoded = motion::decode(compact_real);
        check(decoded.size() == 1 && decoded[0].service == 16 &&
              std::abs(decoded[0].x - (-26421.0 / 32768.0)) < 1e-6 &&
              std::abs(decoded[0].y - (-2501.0 / 32768.0)) < 1e-6 &&
              std::abs(decoded[0].z - (-3574.0 / 32768.0)) < 1e-6 &&
              decoded[0].w > 0.5 && decoded[0].w < 0.6,
              "decode compact top-level field-3 SensorDataWX pose report");
        const auto imu_frames = motion::decode_imu_frames(compact_real);
        check(imu_frames.size() == 1 &&
              imu_frames[0].f26[0] == 13 && imu_frames[0].f26[1] == 18 && imu_frames[0].f26[2] == -17 &&
              imu_frames[0].user_accel[0] == 1 && imu_frames[0].user_accel[1] == 7 && imu_frames[0].user_accel[2] == 2 &&
              imu_frames[0].gravity[0] == -271 && imu_frames[0].gravity[1] == 943 && imu_frames[0].gravity[2] == 324,
              "decode full IMU frame fields from compact field-3 report");

        auto bad_service = compact_real;
        bad_service[19] = 99;
        check(motion::decode(bad_service).empty(), "reject compact field-3 report with unsupported service");

        auto bad_high_byte = compact_real;
        bad_high_byte[20] = 1;  // service = 272 (> 255)
        check(motion::decode(bad_high_byte).empty(), "reject compact field-3 report with non-zero service high byte");

        auto uninit_compact = compact_real;
        for (std::size_t i = 41; i < 47; ++i) uninit_compact[i] = 0;  // zero quaternion with non-vertical gravity
        check(motion::decode(uninit_compact).empty(), "reject uninitialized zero-quaternion compact field-3 frame");
    }
    const auto config = motion::service_request(16, 40'000, 0x73);
    const std::array<std::uint8_t, 27> documented_request{
        4,0,4,0,0x17,0,0,0,0x10,0,15,0,8,0x73,0x42,11,8,16,0x10,2,0x1a,5,1,0x40,0x9c,0,0
    };
    check(std::equal(config.begin(), config.end(), documented_request.begin(), documented_request.end()),
          "service request matches the documented wire bytes");

    const auto identity = motion::decode(packet(16, 0));
    const auto tilted = motion::decode(packet(16, -16384));
    check(identity.size() == 1 && identity[0].w == 1, "stationary identity quaternion is valid");
    check(tilted.size() == 1 && std::abs(tilted[0].x + 0.5) < 1e-12, "signed little-endian Q15 component");
    check(std::abs(motion::separation_deg(identity[0], tilted[0]) - 60.0) < 0.01,
          "quaternion separation has physical angle units");
    check(motion::decode(packet(33, 0)).empty(), "unknown sensor service is ignored");
    check(motion::decode(packet(16, 32767, 32767)).empty(), "impossible orientation vector is rejected");
    {
        // Real AirPods startup frames: zero quaternion while gravity (offset 44..49 = data[62..67]) is horizontal.
        auto startup_uninit = packet(16, 0, 0);
        startup_uninit[62] = 30;
        startup_uninit[63] = 0;
        startup_uninit[64] = 0xbe;  // gy = 958 milli-g
        startup_uninit[65] = 0x03;
        startup_uninit[66] = 0x4c;  // gz = +332 milli-g (contradicts identity world_up = +Z)
        startup_uninit[67] = 0x01;
        check(motion::decode(startup_uninit).empty(),
              "uninitialized zero-quaternion startup frames with non-vertical gravity are rejected");

        // Genuine level identity attitude has gravity pointing along -Z (gz ~ -1000 milli-g).
        auto valid_level = packet(16, 0, 0);
        const auto neg_g = static_cast<std::uint16_t>(-1000);
        valid_level[66] = static_cast<std::uint8_t>(neg_g);
        valid_level[67] = static_cast<std::uint8_t>(neg_g >> 8);
        check(motion::decode(valid_level).size() == 1,
              "zero-imag identity quaternion with matching -Z gravity is accepted");
    }

    auto malformed = packet(16, 0);
    malformed.pop_back();
    check(motion::decode(malformed).empty(), "truncated payload is rejected");
    malformed = packet(16, 0);
    malformed[15] = 0xff;
    check(motion::decode(malformed).empty(), "malformed protobuf field is rejected");
    auto batch = packet(16, -8192);
    auto next = packet(14, 8192);
    batch.insert(batch.end(), next.begin() + 12, next.end());
    batch[10] = 128;
    const auto samples = motion::decode(batch);
    check(samples.size() == 2 && samples[0].service == 16 && samples[1].service == 14,
          "batched reports from two known service IDs are decoded in order");

    const auto axes = head_pose::calibrate({0, 0, -1}, {0, -1, 0});
    const motion::Rotation neutral{16, 0, 0, 0, 1};
    const auto reference = head_pose::recenter(axes, neutral);
    const std::array<motion::Rotation, 3> positive{{
        {16, 0, 0, -0.5, std::sqrt(0.75)},
        {16, 0, -0.5, 0, std::sqrt(0.75)},
        {16, 0.5, 0, 0, std::sqrt(0.75)},
    }};
    for (std::size_t axis = 0; axis < positive.size(); ++axis) {
        const auto pose = head_pose::opentrack(reference, positive[axis]);
        for (std::size_t i = 0; i < pose.size(); ++i)
            check(std::abs(pose[i] - (i == axis + 3 ? 60.0 : 0.0)) < 1e-9,
                  "positive right turn, up tilt and right roll map to the OpenTrack axes in degrees");
        check(motion::separation_deg(positive[axis], head_pose::rotation_from_opentrack(pose, 16)) < 1e-5,
              "relative quaternion preserves each reported rotation axis");
    }
    for (const double pitch : {-90.1, -90.0, -89.999999, 89.999999, 90.0, 90.1}) {
        for (const double yaw : {-179.0, 30.0, 160.0}) {
            for (const double roll : {-135.0, 15.0, 150.0}) {
                const auto q = head_pose::rotation_from_opentrack({0, 0, 0, yaw, pitch, roll}, 16);
                const auto pose = head_pose::opentrack(reference, q);
                check(motion::separation_deg(q, head_pose::rotation_from_opentrack(pose, 16)) < 1e-4,
                      "both pitch poles and their neighborhoods preserve 3D orientation");
            }
        }
    }
    const std::array<double, 6> reported_pose{0, 0, 0, -178.0, 27.5, -21.0};
    const auto relative = head_pose::rotation_from_opentrack(reported_pose, 14);
    const auto from_relative = head_pose::opentrack(reference, relative);
    for (std::size_t i = 3; i < reported_pose.size(); ++i)
        check(std::abs(from_relative[i] - reported_pose[i]) < 1e-9,
              "combined corrected yaw, pitch and inverted roll round-trip through the relative quaternion");
    check(relative.service == 14 && head_pose::rotation_from_opentrack({}, 14).w == 1,
          "relative quaternion carries the active service and neutral output is identity");
    const auto yaw_half = 35.0 * std::numbers::pi / 360.0;
    {
        using namespace std::chrono_literals;
        head_pose::PoseContinuity continuity;
        const auto time = head_pose::PoseContinuity::Clock::time_point{};
        check(continuity.accept(neutral, time), "the first pose passes immediately");
        check(!continuity.accept(positive[0], time + 20ms) &&
              continuity.accept(neutral, time + 40ms) && !continuity.reference_changed(), "a single outlier is discarded");
        for (auto step = 60ms; step <= 160ms; step += 20ms)
            check(!continuity.accept(positive[0], time + step), "a short burst of large jumps is discarded");
        check(continuity.accept(neutral, time + 180ms), "return from a burst keeps the last good pose");
        check(!continuity.accept(positive[0], time + 1s) &&
              !continuity.accept(positive[0], time + 1080ms) &&
              continuity.accept(positive[0], time + 1160ms) && continuity.reference_changed(),
              "a sustained new pose resumes after confirming continuity");
        check(continuity.accept(positive[0], time + 3s) && !continuity.reference_changed(), "an unchanged pose resumes on the first frame after a gap");

        head_pose::NeutralHold hold;
        for (auto step = 0ms; step < 900ms; step += 100ms)
            check(!hold.settled(neutral, time + step), "centering requires one second of stable samples");
        for (auto step = 900ms; step < 1900ms; step += 100ms)
            check(!hold.settled(positive[0], time + step), "motion restarts the neutral hold");
        check(hold.settled(positive[0], time + 1900ms), "the new stable attitude can be used as neutral");
        check(!hold.settled(positive[0], time + 2100ms), "a frame gap restarts the neutral hold");
        hold.reset();
        check(!hold.settled(positive[0], time + 2200ms), "calibration clears the previous neutral hold");
    }
    const auto pitch_half = 25.0 * std::numbers::pi / 360.0;
    // Turn about vertical, then look up about the turned head's lateral axis.
    const motion::Rotation combined{16, -std::sin(yaw_half)*std::sin(pitch_half),
        -std::cos(yaw_half)*std::sin(pitch_half), -std::sin(yaw_half)*std::cos(pitch_half),
        std::cos(yaw_half)*std::cos(pitch_half)};
    const auto combined_pose = head_pose::opentrack(reference, combined);
    check(std::abs(combined_pose[3] - 35) < 1e-9 && std::abs(combined_pose[4] - 25) < 1e-9 &&
          std::abs(combined_pose[5]) < 1e-9, "level combined yaw and pitch do not introduce roll");

    // Recenter at 25 degrees up, then turn 35 degrees about world vertical.
    const motion::Rotation tilted_center{16, 0, -std::sin(pitch_half), 0, std::cos(pitch_half)};
    const auto off_level = head_pose::recenter(axes, tilted_center);
    const auto turned = head_pose::opentrack(off_level, combined);
    check(std::abs(turned[3] - 35) < 1e-9 && std::abs(turned[4]) < 1e-9 && std::abs(turned[5]) < 1e-9,
          "pure world yaw stays on yaw after recentering while pitched");
    const auto further_pitch_half = 40.0 * std::numbers::pi / 360.0;
    const motion::Rotation turned_and_raised{16, -std::sin(yaw_half)*std::sin(further_pitch_half),
        -std::cos(yaw_half)*std::sin(further_pitch_half), -std::sin(yaw_half)*std::cos(further_pitch_half),
        std::cos(yaw_half)*std::cos(further_pitch_half)};
    const auto raised = head_pose::opentrack(off_level, turned_and_raised);
    check(std::abs(raised[3] - 35) < 1e-9 && std::abs(raised[4] - 15) < 1e-9 && std::abs(raised[5]) < 1e-9,
          "actual pitch still passes through alongside yaw after a tilted recenter");

    const auto roll_half = 18.0 * std::numbers::pi / 360.0;
    const motion::Rotation tilted_sideways{16, std::sin(roll_half), 0, 0, std::cos(roll_half)};
    const motion::Rotation turned_sideways{16, std::cos(yaw_half)*std::sin(roll_half),
        std::sin(yaw_half)*std::sin(roll_half), std::sin(yaw_half)*std::cos(roll_half),
        std::cos(yaw_half)*std::cos(roll_half)};
    const auto rolled_reference = head_pose::recenter(axes, tilted_sideways);
    const auto turned_from_roll = head_pose::opentrack(rolled_reference, turned_sideways);
    check(std::abs(turned_from_roll[3] + 35) < 1e-9 && std::abs(turned_from_roll[4]) < 1e-9 &&
          std::abs(turned_from_roll[5]) < 1e-9, "left yaw stays on yaw after recentering while rolled");

    const auto centered = head_pose::opentrack(head_pose::recenter(axes, positive[1]), positive[1]);
    check(std::all_of(centered.begin(), centered.end(), [](double value) { return std::abs(value) < 1e-9; }),
          "setting the reference to the current pose yields a neutral packet");

    const auto rotate_about = [](const head_pose::Vector& axis, double angle) {
        const auto half = angle * std::numbers::pi / 360;
        const auto s = std::sin(half);
        return motion::Rotation{16, axis[0]*s, axis[1]*s, axis[2]*s, std::cos(half)};
    };
    const head_pose::Vector nod_direction{0.6, -0.8, 0};
    pitch_calibration::Samples calibration;
    calibration[0].assign(50, neutral);
    calibration[1].assign(50, rotate_about(nod_direction, 21));
    calibration[2].assign(50, neutral);
    calibration[3].assign(50, rotate_about(nod_direction, -22));
    calibration[4].assign(50, neutral);
    calibration[5].assign(50, rotate_about(nod_direction, 12));
    calibration[6].assign(50, neutral);
    calibration[7].assign(50, rotate_about(nod_direction, -12));
    pitch_calibration::ValidationMotions motions{calibration[5], calibration[7]};
    // The quaternion sign may flip without a change in attitude.
    auto& flipped = calibration[1].front();
    flipped = {16, -flipped.x, -flipped.y, -flipped.z, -flipped.w};
    const auto result = pitch_calibration::fit(calibration, motions);
    const auto* fit = std::get_if<pitch_calibration::Fit>(&result);
    check(fit && fit->peak_yaw < 1e-9 && fit->held_roll < 1e-9,
          "guided fitting removes wrong-axis roll in a separate nod");
    const auto fitted_ref = head_pose::recenter(head_pose::calibrate(fit->turn_right, fit->look_up), neutral);
    const auto actual_roll = head_pose::opentrack(fitted_ref, rotate_about(fitted_ref.axes.forward, 15));
    const auto pure_yaw = head_pose::opentrack(fitted_ref, rotate_about({0, 0, -1}, 35));
    check(std::abs(actual_roll[5] - 15) < 1e-9 && std::abs(pure_yaw[3] - 35) < 1e-9 &&
          std::abs(pure_yaw[4]) < 1e-9 && std::abs(pure_yaw[5]) < 1e-9,
          "pitch calibration preserves real side tilt and level yaw");
    auto invalid = calibration;
    invalid[5].assign(50, rotate_about({0, -1, 0}, 12));
    check(std::get<pitch_calibration::Failure>(pitch_calibration::fit(invalid, motions)) == pitch_calibration::Failure::verification,
          "an independent nod with excess roll blocks calibration");
    invalid = calibration;
    invalid[3] = calibration[1];
    check(std::get<pitch_calibration::Failure>(pitch_calibration::fit(invalid, motions)) == pitch_calibration::Failure::inconsistent,
          "two upward motions cannot stand in for an up and down pair");
    invalid = calibration;
    invalid[0].resize(10);
    check(std::get<pitch_calibration::Failure>(pitch_calibration::fit(invalid, motions)) == pitch_calibration::Failure::unstable,
          "missing samples block calibration");

    const auto yaw_and_nod = [&](double yaw, double pitch) {
        const auto turn = rotate_about({0, 0, -1}, yaw);
        const auto nod = rotate_about(nod_direction, pitch);
        return motion::Rotation{16, turn.w*nod.x - turn.z*nod.y, turn.w*nod.y + turn.z*nod.x,
                               turn.z*nod.w, turn.w*nod.w};
    };
    calibration[1].assign(50, yaw_and_nod(1.2, 20));
    calibration[3].assign(50, yaw_and_nod(-2.4, -20));
    calibration[5].assign(50, yaw_and_nod(0.6, 10));
    calibration[7].assign(50, yaw_and_nod(-1.2, -10));
    for (int angle = 0; angle <= 10; ++angle) {
        motions[0][angle] = yaw_and_nod(0.06*angle, angle);
        motions[1][angle] = yaw_and_nod(-0.12*angle, -angle);
    }
    std::fill(motions[0].begin() + 11, motions[0].end(), calibration[5].front());
    std::fill(motions[1].begin() + 11, motions[1].end(), calibration[7].front());
    const auto corrected = std::get<pitch_calibration::Fit>(pitch_calibration::fit(calibration, motions));
    check(std::abs(corrected.pitch_yaw.up - 0.06) < 0.003 && std::abs(corrected.pitch_yaw.down - 0.12) < 0.003 &&
          corrected.peak_yaw < 0.04, "repeated pitch-related yaw can be corrected separately above and below neutral");
    auto corrected_axes = head_pose::calibrate(corrected.turn_right, corrected.look_up);
    corrected_axes.pitch_yaw = corrected.pitch_yaw;
    const auto corrected_ref = head_pose::recenter(corrected_axes, neutral);
    check(std::abs(head_pose::opentrack(corrected_ref, yaw_and_nod(36.2, 20))[3] - 35) < 0.04 &&
          std::abs(head_pose::opentrack(corrected_ref, yaw_and_nod(35, 0))[3] - 35) < 1e-9,
          "yaw compensation preserves deliberate turns, including while pitched");
    check(std::abs(corrected.pitch_yaw.offset(-70)) == 3, "calibrated yaw correction is bounded at large pitch angles");

    invalid = calibration;
    invalid[7].assign(50, yaw_and_nod(1.2, -10));
    motions[1] = invalid[7];
    const auto contradicted = std::get<pitch_calibration::Fit>(pitch_calibration::fit(invalid, motions));
    check(contradicted.pitch_yaw.up > 0 && contradicted.pitch_yaw.down == 0,
          "a repeated nod in the opposite yaw direction prevents saving that correction");
    motions[0][5] = yaw_and_nod(7, 5);
    check(std::get<pitch_calibration::Failure>(pitch_calibration::fit(invalid, motions)) ==
          pitch_calibration::Failure::moving_yaw, "transient yaw during a nod is detected even when a held sample passes");

    {
        using namespace std::chrono_literals;
        pitch_calibration::QuickTracker qt;
        const auto held = [&](double degrees) {
            return std::vector<motion::Rotation>(40, rotate_about(nod_direction, degrees));
        };
        check(std::holds_alternative<pitch_calibration::Fit>(pitch_calibration::fit_quick(held(0), held(39), held(-39))),
              "39 degree nods remain valid");
        for (const auto angle : {41.0, 48.0}) {
            for (const bool upward : {false, true})
                check(std::get<pitch_calibration::Failure>(pitch_calibration::fit_quick(
                          held(0), held(upward ? angle : 20), held(upward ? -20 : -angle))) ==
                          pitch_calibration::Failure::excessive_nod, "large nods have a specific diagnostic on either side");
        }
        auto t = pitch_calibration::QuickTracker::Clock::now();
        qt.start(t);
        const auto step0_expected_deadline = t + pitch_calibration::QuickTracker::step_timeout;
        pitch_calibration::QuickTracker::StepResult res{};
        // Step 0: neutral hold (~0.9 s at 50 Hz) — deadline must remain fixed rather than sliding forward
        for (int i = 0; i < 46; ++i) {
            res = qt.update(neutral, t);
            if (res.step == 0) {
                check(res.deadline == step0_expected_deadline,
                      "step 0 countdown deadline stays anchored to step start time");
            }
            t += 20ms;
            if (res.step == 1) break;
        }
        check(res.step == 1 && res.status == pitch_calibration::QuickTracker::Status::waiting &&
                  qt.neutral_mean().has_value() && res.deadline > step0_expected_deadline,
              "quick calibration locks neutral_mean and resets deadline when advancing to step 1");
        // Step 1: pitch up 20 deg and hold (~0.8 s)
        const auto up_pose = rotate_about(nod_direction, 20);
        for (int i = 0; i < 45; ++i) {
            res = qt.update(up_pose, t);
            t += 20ms;
            if (res.step == 2) break;
        }
        check(res.step == 2 && res.status == pitch_calibration::QuickTracker::Status::waiting,
              "quick calibration auto-advances from pitch-up hold to pitch-down");
        // Continuing to hold pitch-up must NOT trigger step 2 completion.
        for (int i = 0; i < 45; ++i) {
            res = qt.update(up_pose, t);
            t += 20ms;
        }
        check(res.step == 2 && res.status == pitch_calibration::QuickTracker::Status::waiting && !res.outcome,
              "holding pitch-up does not falsely trigger pitch-down step");
        // Step 2: pitch down 21 deg and hold (~0.8 s) -> advances to step 3 (return level)
        const auto down_pose = rotate_about(nod_direction, -21);
        for (int i = 0; i < 45; ++i) {
            res = qt.update(down_pose, t);
            t += 20ms;
            if (res.step == 3) break;
        }
        check(res.step == 3 && res.status == pitch_calibration::QuickTracker::Status::waiting,
              "quick calibration auto-advances from pitch-down hold to return-level");
        // Step 3: return to level and hold (~0.6 s) -> completes
        for (int i = 0; i < 35; ++i) {
            res = qt.update(neutral, t);
            t += 20ms;
            if (res.status == pitch_calibration::QuickTracker::Status::finished) break;
        }
        check(res.status == pitch_calibration::QuickTracker::Status::finished && res.outcome.has_value(),
              "quick calibration finishes automatically after returning to level");
        const auto* qfit = std::get_if<pitch_calibration::Fit>(&*res.outcome);
        check(qfit && qfit->peak_yaw < 1e-6 && qfit->held_roll < 1e-6,
              "quick calibration accurately fits pitch axis with zero roll/yaw leakage");

        // Timeout check
        qt.start(t);
        const auto timed_out = qt.update(neutral, t + 13s);
        check(timed_out.status == pitch_calibration::QuickTracker::Status::finished &&
                  std::get<pitch_calibration::Failure>(*timed_out.outcome) == pitch_calibration::Failure::unstable,
              "quick calibration times out cleanly when no steady hold is achieved");
    }

    airpods::BatteryLevels battery;
    const std::array<std::uint8_t, 22> battery_packet{
        4,0,4,0,4,0,3,  2,1,79,2,1,  4,1,83,2,1,  8,1,0,4,1
    };
    check(airpods::update_battery(battery_packet, battery) && battery.left == 83 && battery.right == 79 &&
          !battery.charging_case, "battery notification reports left and right and omits the sleeping case");
    check(!airpods::update_battery(battery_packet, battery), "an identical battery frame does not trigger an update");
    check(!airpods::update_battery(motion::Bytes(battery_packet).first(12), battery) && battery.left == 83,
          "truncated battery notifications preserve previous values");
    const std::array<std::uint8_t, 12> missing_right{4,0,4,0,4,0,1,  2,1,255,4,1};
    check(airpods::update_battery(missing_right, battery) && battery.left == 83 && !battery.right,
          "component updates clear absent levels without replacing the other earbud");

    check(bluetooth::format_address(0x001122aabbccULL) == L"001122AABBCC", "format Bluetooth MAC as 12 uppercase hex digits");
    check(bluetooth::parse_address(L"aa:bb:cc:dd:ee:ff") == 0xaabbccddeeffULL &&
          bluetooth::parse_address(L"AA-BB-CC-DD-EE-FF") == 0xaabbccddeeffULL &&
          bluetooth::parse_address(L"AABBCCDDEEFF") == 0xaabbccddeeffULL &&
          !bluetooth::parse_address(L"000000000000") &&
          !bluetooth::parse_address(L"AABBCCDDEEFG"),
          "parse valid and reject invalid Bluetooth addresses");
    const std::array<bluetooth::DeviceSummary, 3> paired{{
        {0x111111111111ULL, L"Desk Speaker", true},
        {0x222222222222ULL, L"My Renamed Buds", true},
        {0x333333333333ULL, L"AirPods Pro", false},
    }};
    check(bluetooth::select_preferred_device(paired, 0, 0x222222222222ULL) == 1,
          "prefer remembered Bluetooth MAC over generic connected devices");
    check(bluetooth::allow_auto_start(paired[1], 0x222222222222ULL),
          "remembered renamed headset is allowed to auto-start");
    check(!bluetooth::allow_auto_start(paired[0], 0x222222222222ULL),
          "unrelated connected Bluetooth device does not auto-start when another MAC is remembered");
    check(!bluetooth::allow_auto_start(paired[1], 0),
          "unremembered non-AirPods name does not auto-start before user selects it");
    check(bluetooth::allow_auto_start({0x333333333333ULL, L"My airpods pro", true}, 0),
          "first-run fallback matches AirPods name case-insensitively");
    check(bluetooth::allow_auto_start({0x444444444444ULL, L"Beats Fit Pro", true}, 0),
          "first-run fallback also matches Beats spatial audio headsets");
    {
        const std::array<bluetooth::DeviceSummary, 2> controller_and_beats{{
            {0x111111111111ULL, L"Xbox Wireless Controller", true},
            {0x444444444444ULL, L"Beats Fit Pro", true},
        }};
        check(bluetooth::select_preferred_device(controller_and_beats, 0, 0) == 1,
              "prefer connected spatial headset over generic Bluetooth controller on first launch");
    }
    check(std::wstring_view(client_i18n::strings(false).tab_monitor) == L"监视" &&
          std::wstring_view(client_i18n::strings(true).tab_monitor) == L"Monitor" &&
          std::wstring_view(client_i18n::strings(false).lang_toggle_badge) == L"EN" &&
          std::wstring_view(client_i18n::strings(true).lang_toggle_badge) == L"中文",
          "bilingual UI string table resolves Chinese and English labels");
    {
        const client_config::JoystickButtonSpec legacy_pad{0x045E, 0x028E, 0x09, 4, L"手柄 045E:028E"};
        check(client_config::format_joystick_hotkey({}, false, true) == L"No Controller" &&
              client_config::format_joystick_hotkey(legacy_pad, false, true) == L"HID 045E:028E #4",
              "English joystick hotkey formatter translates empty state and legacy prefix");
    }

    using Clock = motion::ServiceProbe::Clock;
    const auto t0 = Clock::now();
    motion::ServiceProbe probe(16, t0);
    check(probe.current() == 16 && !probe.locked(), "default probe starts on service 16");
    check(probe.poll_fallback(t0 + std::chrono::seconds(3)) == motion::ServiceProbe::FallbackAction::none,
          "do not switch service before 4 seconds");
    check(probe.poll_fallback(t0 + std::chrono::seconds(4)) == motion::ServiceProbe::FallbackAction::switch_service &&
          probe.current() == 15, "fallback from service 16 to 15 (AirPods 5) after 4 seconds");
    check(probe.poll_fallback(t0 + std::chrono::seconds(8)) == motion::ServiceProbe::FallbackAction::switch_service &&
          probe.current() == 14, "fallback from service 15 to 14 after 8 seconds");
    check(probe.poll_fallback(t0 + std::chrono::seconds(12)) == motion::ServiceProbe::FallbackAction::switch_service &&
          probe.current() == 6, "fallback from service 14 to 6 after 12 seconds");
    check(probe.poll_fallback(t0 + std::chrono::seconds(16)) == motion::ServiceProbe::FallbackAction::exhausted,
          "report exhaustion after all four candidate services time out");

    {
        using namespace std::chrono_literals;
        motion::ServiceProbe switcher(16, t0);
        check(switcher.accept_frame(16, t0), "lock WX before a handover");
        for (auto elapsed = 100ms; elapsed <= 1500ms; elapsed += 100ms)
            check(!switcher.accept_frame(15, t0 + elapsed), "keep old service through the entire silence threshold");
        check(switcher.accept_frame(16, t0 + 1510ms) && !switcher.accept_frame(15, t0 + 1520ms),
              "a returning original source cancels the pending handover");
        check(!switcher.accept_frame(15, t0 + 3100ms) && !switcher.accept_frame(31, t0 + 3200ms) &&
              !switcher.accept_frame(15, t0 + 3300ms) && switcher.accept_frame(15, t0 + 3400ms) &&
              switcher.current() == 15, "a lone late alternate cannot take over but sustained valid WX frames can");

        motion::SensorControl control(16);
        std::vector<std::vector<std::uint8_t>> writes;
        const auto send = [&](motion::Bytes packet) { writes.emplace_back(packet.begin(), packet.end()); };
        const motion::RemoteHidTarget hid{9,2};
        control.select({motion::remotehid_service_marker, hid}, 10'000, send);
        check(writes.size() == 2 && writes[0] == motion::service_request(16, 0, 1) &&
              writes[1] == motion::remotehid_set_report(9, 2, 10'000, 1), "stop WX before a RemoteHID probe");
        control.select(switcher.source(), 10'000, send);
        check(writes.size() == 4 && writes[2] == motion::remotehid_set_report(9, 2, 0, 2) &&
              writes[3] == motion::service_request(15, 10'000, 2) &&
              control.request(16'667) == motion::service_request(15, 16'667, 3),
              "a late WX lock redirects both stop and frequency commands to the actual source");
        for (auto elapsed = 3500ms; elapsed <= 4900ms; elapsed += 100ms)
            check(!switcher.accept_frame(128, t0 + elapsed, hid), "HID must also wait for WX silence");
        check(switcher.accept_frame(128, t0 + 5s, hid), "migrate from WX to the observed HID device and side");
        control.select(switcher.source(), 16'667, send);
        control.select(switcher.source(), 16'667, send);
        check(writes.size() == 6 && writes[4] == motion::service_request(15, 0, 4) &&
              writes[5] == motion::remotehid_set_report(9, 2, 16'667, 3) &&
              control.request(10'000) == motion::remotehid_set_report(9, 2, 10'000, 4) &&
              control.request(0) == motion::remotehid_set_report(9, 2, 0, 5),
              "a selected HID source is idempotent and receives all later rate and stop reports");
    }
    motion::ServiceProbe airpods5_probe(15, t0);
    check(airpods5_probe.current() == 15 && airpods5_probe.accept_frame(15) && airpods5_probe.locked(),
          "cached AirPods 5 service 15 is tried first and locks cleanly");

    motion::ServiceProbe cached_probe(14, t0);
    check(cached_probe.current() == 14, "cached service 14 is tried first");
    check(cached_probe.accept_frame(14) && cached_probe.locked() && !cached_probe.accept_frame(16),
          "locking onto an active service accepts matching frames and ignores others");
    check(cached_probe.poll_fallback(t0 + std::chrono::seconds(20)) == motion::ServiceProbe::FallbackAction::none,
          "locked service never triggers fallback probing");

    check(client_config::valid_hotkey({client_config::mod_control | client_config::mod_shift, 0x7A}) &&
          client_config::format_hotkey({client_config::mod_control | client_config::mod_shift, 0x7A}) == L"Ctrl+Shift+F11",
          "default recenter hotkey validates and formats cleanly");
    check(client_config::valid_hotkey({0, 0x78}) && client_config::format_hotkey({0, 0x78}) == L"F9",
          "standalone function key is allowed as recenter hotkey");
    check(!client_config::valid_hotkey({0, 'R'}) &&
          client_config::valid_hotkey({client_config::mod_alt, 'R'}) &&
          client_config::format_hotkey({client_config::mod_alt, 'R'}) == L"Alt+R",
          "letter keys require a modifier for global hotkeys");
    {
        const client_config::JoystickButtonSpec empty_joy{};
        check(!empty_joy.valid() && client_config::format_joystick_hotkey(empty_joy) == L"未绑定手柄",
              "default joystick spec is invalid and formats safely");
        const client_config::JoystickButtonSpec hotas{0x231D, 0x0200, 0x09, 1, L"VKBsim Gladiator NXT"};
        const client_config::JoystickButtonSpec hotas_same_btn{0x231D, 0x0200, 0x09, 1, L"Other Label"};
        const client_config::JoystickButtonSpec hotas_diff_btn{0x231D, 0x0200, 0x09, 2, L"VKBsim Gladiator NXT"};
        check(hotas.valid() && hotas.matches_input(hotas_same_btn) && !hotas.matches_input(hotas_diff_btn),
              "joystick hotkey matches by VID/PID/usage-page/button regardless of display name");
        check(client_config::format_joystick_hotkey(hotas, false) == L"VKBsim Gladiator NXT #1" &&
              client_config::format_joystick_hotkey(hotas, true) == L"VKBsim Gl… #1",
              "joystick hotkey formats full and compact labels cleanly");
    }
    const auto injected = client_config::opentrack_udp_profile(
        "[opentrack-ui]\nuse-system-tray=true\nstart-in-tray=true\ncenter-at-startup=false\n", 4242, true);
    check(injected.find("use-system-tray=") == std::string::npos &&
          injected.find("start-in-tray=") == std::string::npos &&
          injected.find("center-at-startup=false") != std::string::npos,
          "Imported OpenTrack profile drops managed tray flags and retains other settings");
    const auto appended = client_config::opentrack_udp_profile(
        "[modules]\ntracker-dll=neuralnet\nprotocol-dll=udp\nfilter-dll=accela\n[opentrack-ui]\nuse-system-tray=false\n", 4242);
    check(appended.find("tracker-dll=udp\r\nprotocol-dll=freetrack\r\nfilter-dll=accela") != std::string::npos &&
          appended.find("neuralnet") == std::string::npos &&
          appended.find("use-system-tray=false") != std::string::npos,
          "OpenTrack profile chooses UDP and FreeTrack and preserves filter and native tray settings");
    const auto chime = client_config::build_recenter_chime_wav();
    check(chime.size() > 44 && chime[0] == 'R' && chime[1] == 'I' && chime[2] == 'F' && chime[3] == 'F' &&
          chime[8] == 'W' && chime[9] == 'A' && chime[10] == 'V' && chime[11] == 'E',
          "synthesized recenter confirmation sound has a valid RIFF/WAVE header");

    // Online stationary yaw gyro-bias estimation and subtraction checks.
    {
        head_pose::YawDriftCompensator comp;
        const auto start = head_pose::YawDriftCompensator::Clock::now();
        constexpr double true_bias_deg_s = 0.12;  // 7.2 deg/min constant gyro drift
        double last_out = 0.0;
        // 1) Sit still for 16 seconds at 50 Hz WITH realistic +-0.03 deg 50Hz IMU micro-jitter -> learns ~0.12 deg/s.
        for (int i = 0; i <= 800; ++i) {
            const double t = i * 0.02;
            const double jitter = (i % 2 == 0 ? 0.015 : -0.015);
            const double raw_yaw = true_bias_deg_s * t + jitter;
            const auto q = rotate_about({0, 0, -1}, raw_yaw);
            last_out = comp.apply(q, raw_yaw, jitter, -jitter, start + std::chrono::milliseconds(i * 20));
        }
        check(comp.has_estimate() && std::abs(comp.bias_rate_deg_s() - true_bias_deg_s) < 0.015,
              "stationary window estimates constant yaw gyro bias even with 50Hz sensor micro-jitter");

        // 2) Recenter preserves learned bias -> next 60 seconds drift stays near 0 deg (vs +7.2 deg raw).
        comp.on_recenter();
        const auto t_rec = start + std::chrono::seconds(17);
        for (int i = 0; i <= 3000; ++i) {
            const double t = i * 0.02;
            const double raw_yaw = true_bias_deg_s * t;
            const auto q = rotate_about({0, 0, -1}, raw_yaw);
            last_out = comp.apply(q, raw_yaw, 0.0, 0.0, t_rec + std::chrono::milliseconds(i * 20));
        }
        check(std::abs(last_out) < 0.25, "learned yaw bias cancels 60s of drift after recenter");
        const auto compensated = head_pose::rotation_from_opentrack({0, 0, 0, last_out, 0, 0}, 16);
        check(motion::separation_deg(neutral, compensated) < 0.25,
              "relative quaternion reflects the compensated yaw instead of the drifting sensor reading");

        // 3) Deliberate 60-deg off-center hold is NOT pulled back to 0 deg.
        const auto t_hold = t_rec + std::chrono::seconds(61);
        double held_out = 0.0;
        for (int i = 0; i <= 500; ++i) {
            const double t = i * 0.02;
            const double raw_yaw = 60.0 + true_bias_deg_s * (61.0 + t);
            const auto q = rotate_about({0, 0, -1}, raw_yaw);
            held_out = comp.apply(q, raw_yaw, 0.0, 0.0, t_hold + std::chrono::milliseconds(i * 20));
        }
        check(std::abs(held_out - 60.0) < 0.4, "deliberate 60-deg off-center hold stays locked and is not pulled toward zero");

        // 4) Downward MFD glance (-20 deg pitch, +3 deg yaw) is NOT pulled toward 0 deg by HUD bleed.
        const auto t_mfd = t_hold + std::chrono::seconds(11);
        double mfd_out = 0.0;
        for (int i = 0; i <= 400; ++i) {
            const double t = i * 0.02;
            const double raw_yaw = 3.0 + true_bias_deg_s * (72.0 + t);
            const auto q = rotate_about({0, 0, -1}, raw_yaw);
            mfd_out = comp.apply(q, raw_yaw, -20.0, 0.0, t_mfd + std::chrono::milliseconds(i * 20));
        }
        check(std::abs(mfd_out - 3.0) < 0.4, "downward MFD glance is untouched by HUD-cone residual bleed");

        // 5) Small residual (+2.5 deg) while looking level at HUD gently bleeds toward 0 after 3s stillness.
        const auto t_hud = t_mfd + std::chrono::seconds(9);
        double hud_out = 2.5;
        for (int i = 0; i <= 1250; ++i) {
            const double t = i * 0.02;
            const double raw_yaw = 2.5 + true_bias_deg_s * (81.0 + t);
            const auto q = rotate_about({0, 0, -1}, raw_yaw);
            hud_out = comp.apply(q, raw_yaw, 0.0, 0.0, t_hud + std::chrono::milliseconds(i * 20));
        }
        check(std::abs(hud_out) < 0.3, "tiny residual yaw offset gently bleeds toward zero when flying level at HUD");

        // 6) Deliberate slow 2 deg/s head pan does NOT corrupt bias estimate.
        const double bias_before = comp.bias_rate_deg_s();
        const auto t_pan = t_hud + std::chrono::seconds(26);
        for (int i = 0; i <= 250; ++i) {
            const double t = i * 0.02;
            const double raw_yaw = 10.0 + 2.0 * t;
            const auto q = rotate_about({0, 0, -1}, raw_yaw);
            (void)comp.apply(q, raw_yaw, 0.0, 0.0, t_pan + std::chrono::milliseconds(i * 20));
        }
        check(std::abs(comp.bias_rate_deg_s() - bias_before) < 1e-9,
              "deliberate slow head panning is ignored by stationary bias estimator");

        // 7) Stationary estimation survives 40 ms Bluetooth A2DP stall intervals without false motion resets.
        head_pose::YawDriftCompensator jitter_comp;
        for (int i = 0; i <= 400; ++i) {
            const double t = i * 0.04;
            const double raw_yaw = true_bias_deg_s * t + (i % 2 == 0 ? 0.18 : -0.18);  // 0.36 deg step over 40 ms
            const auto q = rotate_about({0, 0, -1}, raw_yaw);
            (void)jitter_comp.apply(q, raw_yaw, 0.0, 0.0, start + std::chrono::milliseconds(i * 40));
        }
        check(jitter_comp.has_estimate() && std::abs(jitter_comp.bias_rate_deg_s() - true_bias_deg_s) < 0.02,
              "arrival-scaled jump threshold preserves bias estimation across 40 ms Bluetooth packet gaps");

        // 8) Large check-six / lookup hold with 0.55 deg/s muscular neck creep does NOT poison gyro bias,
        //    so turning back to physical 0 deg returns cleanly to center.
        head_pose::YawDriftCompensator turn_comp;
        turn_comp.on_recenter();
        auto t_turn = start;
        (void)turn_comp.apply(neutral, 0.0, 0.0, 0.0, t_turn, 2.0);
        // Fast turn out to +38 deg yaw (hardware gyro = 160 deg/s)
        for (int i = 1; i <= 12; ++i) {
            t_turn += std::chrono::milliseconds(20);
            const double y = 38.0 * (static_cast<double>(i) / 12.0);
            (void)turn_comp.apply(rotate_about({0, 0, -1}, y), y, 0.0, 0.0, t_turn, 160.0);
        }
        // Hold off-center for 3.5 s while neck creeps at +0.55 deg/s (previously poisoned bias to ~0.4+ deg/s!)
        for (int i = 0; i < 175; ++i) {
            t_turn += std::chrono::milliseconds(20);
            const double y = 38.0 + 0.55 * (i * 0.02);
            (void)turn_comp.apply(rotate_about({0, 0, -1}, y), y, 0.0, 0.0, t_turn, 2.5);
        }
        // Steep upward pitch hold (+28 deg pitch) with +0.45 deg/s yaw creep for another 3.0 s
        for (int i = 0; i < 150; ++i) {
            t_turn += std::chrono::milliseconds(20);
            const double y = 5.0 + 0.45 * (i * 0.02);
            (void)turn_comp.apply(rotate_about({0, 0, -1}, y), y, 28.0, 0.0, t_turn, 2.5);
        }
        check(!turn_comp.has_estimate() && turn_comp.bias_rate_deg_s() == 0.0,
              "large off-center yaw/pitch holds with muscular neck creep never poison bias_rate_deg_s");
        t_turn += std::chrono::milliseconds(20);
        const double return_center = turn_comp.apply(neutral, 0.0, 0.0, 0.0, t_turn, 40.0);
        check(std::abs(return_center) < 1e-9,
              "returning to neutral attitude after large off-center holds lands exactly at 0.0 deg");

        // 9) UFC / upper-MFD glance (+2.2 deg yaw, -5.0 deg pitch — inside old +-4x+-8 cone!) is NOT dragged by HUD bleed.
        head_pose::YawDriftCompensator ufc_comp;
        auto t_ufc = start;
        double ufc_out = 2.2;
        for (int i = 0; i <= 750; ++i) {
            ufc_out = ufc_comp.apply(rotate_about({0, 0, -1}, 2.2), 2.2, -5.0, 0.0, t_ufc, 1.5);
            t_ufc += std::chrono::milliseconds(20);
        }
        check(std::abs(ufc_out - 2.2) < 0.05,
              "UFC/upper-MFD downward glance (-5 deg physical pitch) is untouched by narrowed HUD cone");

        // 10) Hardware gyro gate and non-linear wiggle residual gate block false stationary learning near center.
        head_pose::YawDriftCompensator gyro_gate_comp;
        auto t_gg = start;
        for (int i = 0; i <= 200; ++i) {
            const double t = i * 0.02;
            // Smooth sinusoidal wiggle (+-0.45 deg) with small net slope, plus elevated raw gyro on second pass
            const double wiggle = 0.45 * std::sin(2.2 * t);
            (void)gyro_gate_comp.apply(rotate_about({0, 0, -1}, wiggle), wiggle, 0.0, 0.0, t_gg, 15.0);
            t_gg += std::chrono::milliseconds(20);
        }
        check(!gyro_gate_comp.has_estimate() && gyro_gate_comp.bias_rate_deg_s() == 0.0,
              "elevated hardware gyro magnitude prevents stationary bias updates");

        // 11) Equator Q15 quantization cliff (w ~ 0): 1-LSB toggles (18918 <-> 18919) are accepted
        //     without frame drops and damped ~10x while stationary, without lagging active turns.
        auto eq_pkt_a = packet(16, 18918, 18918);
        auto eq_pkt_b = packet(16, 18919, 18919);  // x^2+y^2+z^2 = 1.0000064 (> 1.0000)
        eq_pkt_a[42] = static_cast<std::uint8_t>(18918 & 0xff);
        eq_pkt_a[43] = static_cast<std::uint8_t>(18918 >> 8);
        eq_pkt_b[42] = static_cast<std::uint8_t>(18918 & 0xff);
        eq_pkt_b[43] = static_cast<std::uint8_t>(18918 >> 8);
        const auto dec_a = motion::decode(eq_pkt_a);
        const auto dec_b = motion::decode(eq_pkt_b);
        check(dec_a.size() == 1 && dec_b.size() == 1,
              "Q15 equator rounding slightly above 1.0 is accepted without dropping frames");
        const double raw_cliff_deg = motion::separation_deg(dec_a[0], dec_b[0]);
        check(raw_cliff_deg > 0.85, "raw Q15 1-LSB toggle at w=0 exhibits ~0.92 deg square-root cliff");
        head_pose::EquatorStabilizer eq_stab;
        motion::Rotation prev_stab = eq_stab.apply(dec_a[0], 2.5);
        double steady_max_jump_deg = 0.0;
        for (int i = 0; i < 30; ++i) {
            const auto cur = eq_stab.apply((i % 2 == 0) ? dec_b[0] : dec_a[0], 2.5);
            if (i >= 10) {
                steady_max_jump_deg = std::max(steady_max_jump_deg, motion::separation_deg(prev_stab, cur));
            }
            prev_stab = cur;
        }
        check(steady_max_jump_deg < 0.12,
              "EquatorStabilizer damps 1-LSB w=0 quantization flicker by >8x while stationary");
        // Active turn (gyro = 25 deg/s) and non-equator pose pass through untouched.
        const auto fast_pass = eq_stab.apply(dec_b[0], 25.0);
        check(fast_pass.x == dec_b[0].x && fast_pass.y == dec_b[0].y &&
              fast_pass.z == dec_b[0].z && fast_pass.w == dec_b[0].w,
              "EquatorStabilizer adds zero lag during active head turns");
        const auto away_pass = eq_stab.apply(tilted[0], 2.0);
        check(away_pass.x == tilted[0].x && away_pass.y == tilted[0].y &&
              away_pass.z == tilted[0].z && away_pass.w == tilted[0].w,
              "EquatorStabilizer passes non-equator attitudes bit-identically");

        // 12) Adversarial checks:
        //   a) Slow deliberate HUD pan (0.45 deg/s inside +-2.5 deg) must NOT be fought by hud_bleed;
        //   b) Slow return from +35 deg into HUD cone must wait a fresh 3s before any hud_bleed;
        //   c) Equator turn with missing/zero f26 gyro still passes bit-identically via 3-vector speed.
        head_pose::YawDriftCompensator aim_comp;
        auto t_aim = start;
        for (int i = 0; i <= 300; ++i) {
            const double y = -1.5 + 0.45 * (i * 0.02);  // slow 0.45 deg/s tracking across HUD for 6s
            const double out = aim_comp.apply(rotate_about({0, 0, -1}, y), y, 0.0, 0.0, t_aim, 2.0);
            check(std::abs(out - y) < 1e-9,
                  "slow deliberate 0.45 deg/s HUD tracking is never pulled or fought by hud_bleed");
            t_aim += std::chrono::milliseconds(20);
        }
        head_pose::YawDriftCompensator ret_comp;
        auto t_ret = start;
        for (int i = 0; i <= 1000; ++i) {
            const double y = 30.0 - 1.4 * (i * 0.02);  // slow 1.4 deg/s return from +30 deg to +2.0 deg
            (void)ret_comp.apply(rotate_about({0, 0, -1}, std::max(2.0, y)), std::max(2.0, y), 0.0, 0.0, t_ret, 2.0);
            t_ret += std::chrono::milliseconds(20);
        }
        const double right_after_return = ret_comp.apply(rotate_about({0, 0, -1}, 2.0), 2.0, 0.0, 0.0, t_ret, 1.5);
        check(std::abs(right_after_return - 2.0) < 1e-9,
              "entering HUD cone after an off-center pan does not prematurely trigger hud_bleed");

        // Zero-gyro 3-vector motion bypass across equator (25 deg/s = 0.5 deg/frame in x/y plane at w~0)
        head_pose::EquatorStabilizer no_gyro_eq;
        const motion::Rotation eq1{16, 1.0, 0.0, 0.0, 0.0};
        for (const double hz : {50.0, 60.0, 100.0}) {
            const double dt = 1.0 / hz;
            const motion::Rotation step{16, std::sqrt(1.0 - 0.01 * 0.01), 0, 0, 0.01};
            head_pose::EquatorStabilizer filter;
            filter.apply(eq1);
            int frames = 0;
            double w = 0;
            while (w < 0.009 && frames < 100) {
                w = filter.apply(step, 0.0, dt).w;
                ++frames;
                check(std::abs(w - 0.01 * (1 - std::pow(0.9, frames * dt / 0.02))) < 1e-12,
                      "equator step follows the same exponential at each sample rate");
            }
            check(std::abs(frames * dt - 0.44) <= dt, "90 percent response stays within one frame of 440 ms");
            filter.reset();
            filter.apply(eq1);
            const double angle = 25 * dt * std::numbers::pi / 360;
            const motion::Rotation turn{16, step.x * std::cos(angle), step.x * std::sin(angle), 0, step.w};
            check(filter.apply(turn, std::nullopt, dt).w == turn.w,
                  "25 deg/s turn bypasses damping without gyro at all three rates");
        }
        const double dtheta = 0.5 * std::numbers::pi / 180.0;
        const motion::Rotation eq2{16, std::cos(dtheta), std::sin(dtheta), 0.0, 0.005};
        (void)no_gyro_eq.apply(eq1, 0.0);
        const auto eq2_out = no_gyro_eq.apply(eq2, 0.0);
        check(eq2_out.x == eq2.x && eq2_out.y == eq2.y && eq2_out.w == eq2.w,
              "EquatorStabilizer passes active turns bit-identically via 3-vector speed even if raw gyro is zero");

        // 13) Real-human breathing regression (fixes v0.3.7 e6b5b94 starvation bug):
        //     With +-0.30 deg yaw and +-0.25 deg pitch breathing micro-sway at 0.40 Hz (whose 0.8s half-breath
        //     slope reaches ~0.55 deg/s > 0.25 deg/s!), the pilot must STILL:
        //       a) learn a +0.10 deg/s constant thermal gyro bias over full 2.5s breathing cycles, AND
        //       b) reliably trigger 3s hud_bleed to self-heal a +1.8 deg post-turn 6-axis residual!
        head_pose::YawDriftCompensator human_comp;
        auto t_hum = start;
        std::uint32_t hw_ts = 1'000'000u;
        constexpr double thermal_bias = 0.10;
        for (int i = 0; i <= 750; ++i) {  // 15 seconds sitting facing forward while breathing
            const double t = i * 0.02;
            const double breath_y = 0.30 * std::sin(2.0 * std::numbers::pi * 0.40 * t);
            const double breath_p = 0.25 * std::cos(2.0 * std::numbers::pi * 0.40 * t);
            const double raw_y = thermal_bias * t + breath_y;
            // Add realistic Bluetooth arrival jitter (+-12 ms wall-clock) while hw_ts1 ticks steadily at 20 ms
            const auto jittered_now = t_hum + std::chrono::milliseconds(i * 20 + ((i % 3 == 0) ? 12 : -6));
            (void)human_comp.apply(rotate_about({0, 0, -1}, raw_y), raw_y, breath_p, 0.0, jittered_now, 3.2, hw_ts);
            hw_ts += 78'265u;
        }
        check(human_comp.has_estimate() && std::abs(human_comp.bias_rate_deg_s() - thermal_bias) < 0.02,
              "full-cycle OLS + hardware ts1 learns thermal gyro bias accurately despite human breathing and BT jitter");

        // Now simulate a vigorous +38 deg check-six turn that leaves a +1.8 deg 6-axis IMU dynamic residual
        double post_turn_out = 1.8;
        for (int i = 1; i <= 25; ++i) {
            const double t = 15.0 + i * 0.02;
            const double turn_y = (i <= 12) ? (38.0 * i / 12.0) : (1.8 + 36.2 * (25 - i) / 13.0);
            const double raw_y = thermal_bias * t + turn_y;
            post_turn_out = human_comp.apply(rotate_about({0, 0, -1}, raw_y), raw_y, 0.0, 0.0,
                                             t_hum + std::chrono::milliseconds(15000 + i * 20), 180.0, hw_ts);
            hw_ts += 78'265u;
        }
        check(post_turn_out > 1.5, "immediately after returning from check-six, +1.8 deg physical IMU residual is present");

        // Pilot looks at HUD for 16 seconds while breathing normally (+-0.30 deg yaw, +-0.25 deg pitch):
        // bounded-box stillness must keep bleed_seconds alive and self-heal the +1.8 deg residual back near 0!
        for (int i = 1; i <= 800; ++i) {
            const double t = 15.5 + i * 0.02;
            const double breath_y = 0.30 * std::sin(2.0 * std::numbers::pi * 0.40 * t);
            const double breath_p = 0.25 * std::cos(2.0 * std::numbers::pi * 0.40 * t);
            const double raw_y = 1.8 + thermal_bias * t + breath_y;
            post_turn_out = human_comp.apply(rotate_about({0, 0, -1}, raw_y), raw_y, breath_p, 0.0,
                                             t_hum + std::chrono::milliseconds(15500 + i * 20), 3.0, hw_ts);
            hw_ts += 78'265u;
        }
        check(std::abs(post_turn_out) <= 0.38,
              "post-turn +1.8 deg 6-axis residual self-heals to zero despite continuous +-0.30 deg human breathing");

        // 14) Zero-drift headset anti-poisoning regression (fixes v0.3.8 4.0s Hann breathing leakage & slouch bias):
        //   a) 0.25 Hz resting human breathing (+-0.30 deg, which leaked +-0.274 deg/s in 4s Hann) keeps bias at 0.0;
        //   b) Localized 4s slow head slouches (+0.08 / +0.15 deg/s) during a 12s hold keep bias at exact 0.0;
        //   c) Once locked to +0.10 deg/s, a single 12s outlier window (+0.22 deg/s) cannot corrupt the estimate;
        //   d) When hardware drift later settles back to 0.00 deg/s, a 12s zero-drift window snaps bias back to 0.0.
        for (const double breath_hz : {0.20, 0.25, 0.30, 0.40}) {
            head_pose::YawDriftCompensator breath_zero_comp;
            auto t_bz = start;
            std::uint32_t bz_ts = 3'000'000u;
            for (int i = 0; i <= 1400; ++i) {  // 28 s (> 2 full 12s windows)
                const double t = i * 0.02;
                const double by = 0.30 * std::sin(2.0 * std::numbers::pi * breath_hz * t);
                const double bp = 0.25 * std::cos(2.0 * std::numbers::pi * breath_hz * t);
                (void)breath_zero_comp.apply(rotate_about({0, 0, -1}, by), by, bp, 0.0, t_bz, 2.5, bz_ts);
                t_bz += std::chrono::milliseconds(20);
                bz_ts += 78'265u;
            }
            check(!breath_zero_comp.has_estimate() && breath_zero_comp.bias_rate_deg_s() == 0.0,
                  "12s Hann-WLS keeps zero-drift headset at exact 0.0 across 0.20-0.40 Hz human breathing");
        }

        // Localized 4s posture slouches (+0.08 and +0.15 deg/s) in the middle or start of a 12s hold stay at 0.0.
        for (const double slouch_start : {0.6, 4.6}) {
            head_pose::YawDriftCompensator slouch_comp;
            auto t_sl = start;
            std::uint32_t sl_ts = 2'000'000u;
            for (int i = 0; i <= 700; ++i) {  // 14 s
                const double t = i * 0.02;
                const double raw_y = t < slouch_start ? 0.0
                                   : t < slouch_start + 4.0 ? 0.08 * (t - slouch_start)
                                   : 0.08 * 4.0;
                (void)slouch_comp.apply(rotate_about({0, 0, -1}, raw_y), raw_y, 0.0, 0.0, t_sl, 1.5, sl_ts);
                t_sl += std::chrono::milliseconds(20);
                sl_ts += 78'265u;
            }
            check(!slouch_comp.has_estimate() && slouch_comp.bias_rate_deg_s() == 0.0,
                  "localized 4s posture slouch never poisons a zero-drift headset with synthetic drift");
        }

        // Locked +0.10 deg/s resists a single 12s outlier window (+0.22 deg/s) and later heals back to 0.0.
        const double locked_before = human_comp.bias_rate_deg_s();
        auto t_heal = t_hum + std::chrono::milliseconds(32000);
        double yaw_base = 1.8 + thermal_bias * 32.0;
        human_comp.on_recenter();
        for (int i = 1; i <= 650; ++i) {  // 13.0 s: one 12s outlier window at +0.22 deg/s
            const double raw_y = yaw_base + 0.22 * (i * 0.02);
            (void)human_comp.apply(rotate_about({0, 0, -1}, raw_y), raw_y, 0.0, 0.0, t_heal, 1.5, hw_ts);
            t_heal += std::chrono::milliseconds(20);
            hw_ts += 78'265u;
        }
        check(std::abs(human_comp.bias_rate_deg_s() - locked_before) < 1e-9,
              "single 12s outlier window cannot corrupt an already-locked gyro bias estimate");
        yaw_base += 0.22 * 13.0;
        human_comp.on_recenter();
        for (int i = 1; i <= 650; ++i) {  // 13.0 s completely zero hardware drift -> 12s zero window snaps back to 0.0
            (void)human_comp.apply(rotate_about({0, 0, -1}, yaw_base), yaw_base, 0.0, 0.0, t_heal, 1.0, hw_ts);
            t_heal += std::chrono::milliseconds(20);
            hw_ts += 78'265u;
        }
        check(!human_comp.has_estimate() && human_comp.bias_rate_deg_s() == 0.0,
              "verified 12s zero-drift window snaps a previously learned bias cleanly back to 0.0");
    }

    check(client_config::sample_rate_interval_us(client_config::SampleRateTier::hz_50) == 20'000u &&
          client_config::sample_rate_interval_us(client_config::SampleRateTier::hz_60) == 16'667u &&
          client_config::sample_rate_interval_us(client_config::SampleRateTier::hz_100) == 10'000u &&
          client_config::parse_sample_rate_tier(60, false) == client_config::SampleRateTier::hz_60 &&
          client_config::parse_sample_rate_tier(0, true) == client_config::SampleRateTier::hz_100 &&
          aap::allowed_request(motion::service_request(16, 16'667u, 3)),
          "60 Hz (~67 Hz hardware tier) maps to 16,667 us and passes AAP relay allowlist");

    // Universal UDP JSON telemetry formatting, port validation, URL sanitization, and privacy redaction checks.
    {
        telemetry::FramePacket frame{};
        frame.seq = 42;
        frame.elapsed_ms = 840;
        frame.service = 14;
        frame.opentrack_pose = {0.0, 0.0, 0.0, 12.346, -5.6, 0.05};
        frame.relative_quat = {14, -0.01234, 0.05000, -0.10000, 0.99365};
        frame.raw_quat = {14, 0.1, -0.2, 0.3, 0.92736};
        frame.battery = {85u, 80u, std::nullopt};

        std::array<char, 512> json_buf{};
        const std::size_t n = telemetry::format_json_packet(frame, json_buf);
        const std::string_view json(json_buf.data(), n);
        check(n > 100 && json.ends_with("}\n"), "JSON telemetry packet ends with newline-delimited object");
        check(json.find("\"app\":\"PodMotion\",\"seq\":42,\"t_ms\":840,\"service\":14") != std::string_view::npos,
              "JSON telemetry packet encodes header fields");
        check(json.find("\"euler_deg\":{\"yaw\":12.35,\"pitch\":-5.60,\"roll\":0.05}") != std::string_view::npos,
              "JSON telemetry packet rounds Euler angles to 2 locale-independent decimals");
        check(json.find("\"quat_rel\":[-0.01234,0.05000,-0.10000,0.99365]") != std::string_view::npos,
              "JSON telemetry packet encodes 5-decimal relative quaternion");
        check(json.find("\"battery\":{\"left\":85,\"right\":80,\"case\":null}") != std::string_view::npos,
              "JSON telemetry packet encodes battery levels and null case");

        std::array<char, 32> tiny_buf{};
        check(telemetry::format_json_packet(frame, tiny_buf) == 0,
              "JSON telemetry formatter safely returns 0 on small buffer overflow");

        check(telemetry::valid_udp_config({telemetry::OutputMode::dual_stream, 4242, 4243}),
              "dual-stream UDP config accepts distinct valid ports");
        check(!telemetry::valid_udp_config({telemetry::OutputMode::dual_stream, 4242, 4242}),
              "dual-stream UDP config rejects colliding ports");
        check(!telemetry::valid_udp_config({telemetry::OutputMode::json_stream, 4242, 80}),
              "UDP config rejects privileged port < 1024");
        const auto configured = telemetry::udp_config_from_profile(2, 1024, 65535);
        check(configured == telemetry::UdpConfig{telemetry::OutputMode::dual_stream, 1024, 65535} &&
              telemetry::unpack_udp_config(telemetry::pack_udp_config(configured)) == configured,
              "profile values and atomic representation preserve both full-width ports");
        check(telemetry::udp_config_from_profile(256, 4242, 4243) == telemetry::UdpConfig{} &&
              telemetry::udp_config_from_profile(2, 4242, 4242) == telemetry::UdpConfig{} &&
              telemetry::udp_config_from_profile(1, 4242, 65536 + 4243) == telemetry::UdpConfig{},
              "invalid profile modes, port collisions and oversized integers fall back to defaults");

        check(client_config::sanitize_https_url(L"  HTTPS://github.com/podmotion/podmotion  ") == L"https://github.com/podmotion/podmotion",
              "HTTPS URL sanitizer trims and normalizes scheme");
        check(client_config::sanitize_https_url(L"http://github.com/podmotion/podmotion").empty() &&
              client_config::sanitize_https_url(L"file:///C:/Windows/System32/cmd.exe").empty() &&
              client_config::sanitize_https_url(L"https://localhost").empty() &&
              client_config::sanitize_https_url(L"https://example.com/\"bad").empty(),
              "HTTPS URL sanitizer blocks non-HTTPS, bare hosts, and unsafe characters");

        const auto custom_ot = client_config::opentrack_udp_profile(
            "[modules]\ntracker-dll=udp\n\n[udp-tracker]\nport=4242\n", 5123);
        check(custom_ot.find("port=5123\r\n") != std::string::npos &&
              custom_ot.find("port=4242") == std::string::npos,
              "OpenTrack profile injector updates custom UDP port");

        check(client_config::next_theme_mode(client_config::ThemeMode::dark_studio) == client_config::ThemeMode::light_modern &&
              client_config::next_theme_mode(client_config::ThemeMode::light_modern) == client_config::ThemeMode::system_auto &&
              client_config::next_theme_mode(client_config::ThemeMode::system_auto) == client_config::ThemeMode::dark_studio,
              "theme mode cycles cleanly across dark, light, and system_auto");

        app_meta::DiagnosticInput diag_in{};
        diag_in.os_summary = L"Windows 11 x64";
        diag_in.backend_status = L"stopped";
        diag_in.backend_phase = L"rolled_back";
        diag_in.backend_stage = L"oem-restored";
        diag_in.pipe_ready = false;
        diag_in.rollback_latched = true;
        diag_in.legacy_backend_present = true;
        diag_in.device_paired = true;
        diag_in.device_connected = true;
        diag_in.redacted_address_hint = 0xAABBCC112233ULL;
        diag_in.raw_device_name = L"JinSecretAirPods";
        diag_in.active_service = 16;
        diag_in.fps = 66.8;
        diag_in.longest_gap_ms = 29;
        diag_in.target_rate_hz = 60;
        diag_in.sampling = {16'667, 16'667, 20'000, 3, true, true};
        diag_in.udp_error = 10013;
        diag_in.udp = {telemetry::OutputMode::dual_stream, 4242, 4243};
        std::istringstream service_log(
            "WinUSB PnP: usb=8087:0026 status=0x180200A prob=10 winusb_if=missing usb_dev_if=present\r\n"
            "Virtual Bluetooth enumeration timed out; children=[port=0 sub=(0x1806400/p10 port=1 usb=8087:0026 svc=BTHUSB)]\r\n"
            "USB\\VID_8087&PID_0026&MI_00\\SyntheticUsbNode and AABBCCDDEEFF\r\n"
            "USB#VID_8087&PID_0026#SyntheticUsbPath#{00000000-0000-0000-0000-000000000000}\r\n"
            "Address AA:BB:CC:DD:EE:FF / AA-BB-CC-DD-EE-FF\r\n"
            "CTRL seq=3 OUT 42/2 idx=0 st=-5 data=aa bb cc dd ee ff\r\n"
            "CTRL OUT 21/00 op=0xfc05 len=6 data=aa bb cc dd ee ff\r\n"
            "Error in C:\\Users\\Synthetic User\\private.txt\r\n"
            "Partial line waiting to finish");
        const auto diag_text = app_meta::build_redacted_diagnostics(diag_in, &service_log);
        const bool ascii_only = std::all_of(diag_text.begin(), diag_text.end(),
                                            [](wchar_t ch) { return ch < 0x80; });
        check(ascii_only &&
              diag_text.find(L"AABBCC") == std::wstring::npos &&
              diag_text.find(L"112233") == std::wstring::npos &&
              diag_text.find(L"JinSecretAirPods") == std::wstring::npos &&
              diag_text.find(L"MAC=XX:XX:XX:XX:XX:XX") != std::wstring::npos &&
              diag_text.find(L"phase=rolled_back, stage=oem-restored, rollback=latched") != std::wstring::npos &&
              diag_text.find(L"target=60 Hz") != std::wstring::npos &&
              diag_text.find(L"[sendto_err=10013]") != std::wstring::npos &&
              diag_text.find(L"requested_interval_us=16667 sent_interval_us=16667 observed_interval_us=20000 generation=3 retries=1") != std::wstring::npos &&
              diag_text.find(L"PodMotion v0.3.9") != std::wstring::npos,
              "diagnostic summary is pure English ASCII, strips PII, and exposes target rate and UDP error");
        check(diag_text.find(L"ServiceLogTail:") != std::wstring::npos &&
              diag_text.find(L"usb=8087:0026 status=0x180200A prob=10") != std::wstring::npos &&
              diag_text.find(L"winusb_if=missing usb_dev_if=present") != std::wstring::npos &&
              diag_text.find(L"0x1806400/p10 port=1 usb=8087:0026 svc=BTHUSB") != std::wstring::npos &&
              diag_text.find(L"USB\\VID_8087&PID_0026&MI_00\\<redacted>") != std::wstring::npos &&
              diag_text.find(L"USB#VID_8087&PID_0026#<redacted>") != std::wstring::npos &&
              diag_text.find(L"Address XX:XX:XX:XX:XX:XX / XX:XX:XX:XX:XX:XX") != std::wstring::npos &&
              diag_text.find(L"CTRL seq=3 OUT 42/2 idx=0 st=-5 data=<redacted>") != std::wstring::npos &&
              diag_text.find(L"CTRL OUT 21/00 op=0xfc05 len=6 data=<redacted>") != std::wstring::npos &&
              diag_text.find(L"aa bb cc dd ee ff") == std::wstring::npos &&
              diag_text.find(L"Synthetic") == std::wstring::npos &&
              diag_text.find(L"Partial line") == std::wstring::npos,
              "recent service diagnostics keep hardware and failure data and strip private fields");
        std::string log_lines = std::string(9000, 'a') + "\nold\n\n";
        for (int i = 0; i < 36; ++i) log_lines += "recent\n";
        std::istringstream long_log(log_lines);
        const auto tail = app_meta::redacted_service_log_tail(long_log);
        check(tail.size() == 32 * std::string_view("recent\r\n").size() &&
              tail.find("old") == std::string::npos, "service diagnostics keep only the last 32 nonempty lines");
        std::istringstream wide_log(std::string(1790, 'x') + "\n" + std::string(1790, 'y') + "\n");
        check(app_meta::redacted_service_log_tail(wide_log).size() == 3584, "service diagnostics allow 3584 clipboard bytes");
        std::istringstream over_budget(std::string(1791, 'x') + "\n" + std::string(1790, 'y') + "\n");
        check(app_meta::redacted_service_log_tail(over_budget) == std::string(1790, 'y') + "\r\n",
              "service diagnostics omit the oldest whole line when the byte limit would be exceeded");

        std::string last_attempt =
            "Virtual Bluetooth enumeration timed out; usbip2_ude(status=0x180200b,prob=0) "
                "children=[port=0 status=0x180200a prob=0 sub=(0x1806400/p10 port=1 usb=8087:0026 svc=BTHUSB)]\n"
            "Relay output: WinUSB radio: usb=8087:0026 bcd=0x0201 pkt0=64 speed=1->2 cfg=177->177 ifaces=2\n"
            "USB/IP 127.0.0.1:12345 bus ID 1-1\n"
            "USB/IP import response sent at boot uptime 100000 ms\n"
            "First USB/IP transfer received, endpoint 0, request 6 at boot uptime 100003 ms\n";
        for (int i = 0; i < 8; ++i) {
            last_attempt += "  CTRL OUT 21/00 val=0 idx=0 req=9 act=9 st=0 w32=0 op=0xfc05 len=6\n"
                            "  PIPE ep=0x81 act=12 st=0 w32=0 evt=0x0e op=0xfc05 rc=0x00\n";
        }
        last_attempt += "The USB/IP Bluetooth adapter did not enumerate or no longer responds\n"
                        "Bluetooth takeover failed three times. Rolling back to OEM Bluetooth.\n"
                        "Restored the original Windows Bluetooth driver\n";
        std::istringstream attempt_log(last_attempt);
        const auto attempt_tail = app_meta::redacted_service_log_tail(attempt_log);
        check(std::count(attempt_tail.begin(), attempt_tail.end(), '\n') == std::count(last_attempt.begin(), last_attempt.end(), '\n') &&
              attempt_tail.find("bcd=0x0201 pkt0=64 speed=1->2 cfg=177->177 ifaces=2") != std::string::npos &&
              attempt_tail.find("usb=8087:0026 svc=BTHUSB") != std::string::npos,
              "copied diagnostics include the descriptor, all 16 startup transfers, and the PnP failure from one attempt");

        // Backend runtime status contract (PM-002, PM-005, PM-007)
        backend_status::RadioReadiness health(0);
        check(!health.stable(true, 0) && !health.stable(true, 2499) && health.stable(true, 3000),
              "initial enumeration needs 2.5 continuous healthy seconds");
        health.published_ready = true;
        check(!health.stable(false, 8000) && health.ready && !health.published_ready,
              "transient failure withdraws ready without losing session history");
        check(!health.stable(true, 8250) && health.stable(true, 10750) && !health.published_ready,
              "recovery requires a new ready publication");
        check(health.stable(true, 11000) && !health.published_ready,
              "failed snapshot replacement can be retried");
        health.published_ready = true;
        for (unsigned ms = 12000; ms <= 26000; ms += 1000)
            check(!health.stable(ms % 2000 != 0, ms), "flapping radio never qualifies as stable");
        check(!health.timed_out(26999) && health.timed_out(27000),
              "full 15 seconds from the first bad poll, without extension from isolated good polls");

        const backend_status::RuntimeSnapshot snap_in{
            4321, 7, 45120, backend_status::Phase::ready, 1, 0, "bluetooth-ready"
        };
        const auto serialized = backend_status::format_runtime_status(snap_in);
        const auto parsed = backend_status::parse_runtime_status(serialized);
        check(parsed.has_value() && parsed->pid == 4321 && parsed->session == 7 &&
              parsed->boot_uptime_ms == 45120 && parsed->phase == backend_status::Phase::ready &&
              parsed->usbip_port == 1 && parsed->stage == "bluetooth-ready",
              "runtime-status.ini round-trips cleanly");

        using backend_status::ObservedBackend;
        using backend_status::UiBackendStatus;
        // PM-002: Pipe open before virtual Bluetooth enumeration finishes (or stale PID) must NOT report ready.
        check(backend_status::resolve_ui_status(ObservedBackend{
                  4, 4321, true, false, false, false, false,
                  backend_status::RuntimeSnapshot{4321, 1, 1000, backend_status::Phase::enumerating, 1, 0, "usbip-attached"}
              }) == UiBackendStatus::enumerating,
              "pipe open while virtual device is still enumerating is not reported ready");
        check(backend_status::resolve_ui_status(ObservedBackend{
                  4, 9999, true, false, false, false, false, snap_in
              }) == UiBackendStatus::enumerating,
              "stale runtime-status.ini from an older service PID is not reported ready");
        check(backend_status::resolve_ui_status(ObservedBackend{
                  4, 4321, true, false, false, false, false, snap_in
              }) == UiBackendStatus::ready,
              "matching service PID + ready phase + live pipe reports ready");
        check(backend_status::resolve_ui_status(ObservedBackend{
                  4, 4321, false, false, false, false, false, snap_in
              }) == UiBackendStatus::enumerating,
              "ready snapshot without live pipe stays unready");

        // PM-005 & PM-007: Distinguish normal stopped, rolled back, OEM reboot pending, and WinUSB reboot pending.
        check(backend_status::resolve_ui_status(ObservedBackend{
                  1, 0, false, false, true, false, false, std::nullopt
              }) == UiBackendStatus::rolled_back,
              "stopped service with rollback.flag reports rolled_back");
        check(backend_status::resolve_ui_status(ObservedBackend{
                  1, 0, false, false, true, true, false, std::nullopt
              }) == UiBackendStatus::rolled_back,
              "stopped service after rollback ignores an obsolete WinUSB reboot marker");
        check(backend_status::resolve_ui_status(ObservedBackend{
                  1, 0, false, false, true, false, true, std::nullopt
              }) == UiBackendStatus::oem_reboot_required,
              "oem-reboot-required.flag takes precedence over plain rolled_back");
        check(backend_status::resolve_ui_status(ObservedBackend{
                  1, 0, false, false, false, true, false, std::nullopt
              }) == UiBackendStatus::winusb_reboot_required,
              "reboot-required.flag reports winusb_reboot_required");
        check(backend_status::resolve_ui_status(ObservedBackend{
                  1, 0, false, false, false, false, false, std::nullopt
              }) == UiBackendStatus::stopped,
              "plain stopped service without recovery markers reports stopped");
    }

    {
        // Z-axis 6-DOF preset checks: Pitch Link, Lean Latch (pulse state machine), and Hybrid.
        const auto cal_axes = head_pose::calibrate({0, 0, -1}, {0, -1, 0});
        const auto ref = head_pose::recenter(cal_axes, {16, 0, 0, 0, 1});
        inertial_6dof::Estimator est;
        std::uint32_t ts = 1'000'000;
        auto make_imu = [&](int ax, int ay, int az, int gx = 0, int gy = 0, int gz = 0) {
            ts += 78'265;  // 20 ms
            motion::ImuFrame f{};
            f.rotation = {16, 0, 0, 0, 1};
            f.ts1 = ts;
            f.f26[0] = gx; f.f26[1] = gy; f.f26[2] = gz;
            f.user_accel[0] = ax; f.user_accel[1] = ay; f.user_accel[2] = az;
            return f;
        };

        // 1) Pitch Link: unilateral look-down mapping (+pitch looking up stays strictly 0)
        for (int i = 0; i < 30; ++i) est.update(inertial_6dof::Mode::pitch_link, ref, make_imu(0, 0, 0), +30.0);
        check(est.position_cm()[2] == 0.0 && est.position_cm()[0] == 0.0 && est.position_cm()[1] == 0.0,
              "pitch-link stays strictly 0 cm when looking up");
        for (int i = 0; i < 30; ++i) est.update(inertial_6dof::Mode::pitch_link, ref, make_imu(0, 0, 0), -10.0);
        check(est.position_cm()[2] == 0.0,
              "pitch-link stays 0 cm inside look-down deadzone");
        for (int i = 0; i < 60; ++i) est.update(inertial_6dof::Mode::pitch_link, ref, make_imu(0, 0, 0), -40.0);
        check(est.position_cm()[2] < -13.5 && est.position_cm()[2] > -14.5,
              "pitch-link smoothly reaches -14 cm at -40 deg look-down");

        // 2) Lean Latch: bi-stable pulse state machine
        est.reset();
        for (int i = 0; i < 20; ++i) est.update(inertial_6dof::Mode::lean_latch, ref, make_imu(2, -1, 1), 0.0);
        check(!est.latched() && est.position_cm()[2] == 0.0,
              "lean-latch stays idle and zero while stationary");

        // Crisp forward lean pulse (-154 LSB) followed immediately by +40% stronger braking (+215 LSB)
        for (int i = 0; i < 10; ++i) est.update(inertial_6dof::Mode::lean_latch, ref, make_imu(-154, 40, -30, 0, 180, 0), -5.0);
        for (int i = 0; i < 12; ++i) est.update(inertial_6dof::Mode::lean_latch, ref, make_imu(215, -40, 30, 0, 0, 0), -5.0);
        check(est.latched(), "forward lean pulse latches and braking cooldown prevents immediate unlatch");

        // Hold still for 1.5 s: glides to -16 cm and holds rock-solid with zero drift
        for (int i = 0; i < 75; ++i) est.update(inertial_6dof::Mode::lean_latch, ref, make_imu(2, -1, 1), -5.0);
        check(est.latched() && est.position_cm()[2] < -15.5 && est.position_cm()[2] > -16.5 &&
              est.position_cm()[0] == 0.0 && est.position_cm()[1] == 0.0,
              "lean-latch glides to -16 cm and holds steady without drift");

        // Fast horizontal head turn (150 deg/s yaw -> 1340 LSB) with +220 mg lever-arm accel must NOT unlatch
        for (int i = 0; i < 20; ++i) est.update(inertial_6dof::Mode::lean_latch, ref, make_imu(220, 0, 0, 0, 0, 1340), -5.0);
        check(est.latched(), "yaw turn-gating prevents fast head turns from falsely unlatching");

        // Crisp lean-back pulse (+154 LSB) unlocks cleanly and glides back to exact 0.0 cm
        for (int i = 0; i < 15; ++i) est.update(inertial_6dof::Mode::lean_latch, ref, make_imu(2, -1, 1), 0.0);
        for (int i = 0; i < 10; ++i) est.update(inertial_6dof::Mode::lean_latch, ref, make_imu(154, 0, 0), 0.0);
        check(!est.latched(), "lean-back pulse cleanly unlocks lean-latch");
        for (int i = 0; i < 80; ++i) est.update(inertial_6dof::Mode::lean_latch, ref, make_imu(2, -1, 1), 0.0);
        check(std::abs(est.position_cm()[2]) < 0.05, "unlocked lean-latch glides back to exact zero");

        // 3) Hybrid: pitch base (-10 cm) + latched boost (-10 cm) = -20 cm
        est.reset();
        for (int i = 0; i < 20; ++i) est.update(inertial_6dof::Mode::hybrid, ref, make_imu(2, -1, 1), -40.0);
        for (int i = 0; i < 10; ++i) est.update(inertial_6dof::Mode::hybrid, ref, make_imu(-154, 0, 0), -40.0);
        for (int i = 0; i < 70; ++i) est.update(inertial_6dof::Mode::hybrid, ref, make_imu(2, -1, 1), -40.0);
        check(est.latched() && est.position_cm()[2] < -19.5 && est.position_cm()[2] > -20.5,
              "hybrid mode combines pitch base (-10 cm) and lean-latch boost (-10 cm)");

        est.reset();
        const auto zeroed = est.position_cm();
        check(!est.latched() && zeroed[0] == 0.0 && zeroed[1] == 0.0 && zeroed[2] == 0.0,
              "reset clears latch state and position immediately");

        // 4) Duplicate ts1 frames must be skipped (never double-integrated into pulse_vel)
        est.reset();
        for (int i = 0; i < 15; ++i) est.update(inertial_6dof::Mode::lean_latch, ref, make_imu(0, 0, 0), 0.0);
        auto single_impulse = make_imu(-154, 0, 0);
        // Feed the exact same ts1 15 times: only the first frame integrates (~0.03 m/s), must NOT latch
        for (int i = 0; i < 15; ++i) est.update(inertial_6dof::Mode::lean_latch, ref, single_impulse, 0.0);
        check(!est.latched(), "duplicate ts1 frames are skipped without double-integrating");

        // 5) Switching active modes glides smoothly without abruptly snapping z_out_cm to 0
        est.reset();
        for (int i = 0; i < 60; ++i) est.update(inertial_6dof::Mode::pitch_link, ref, make_imu(0, 0, 0), -40.0);
        const double z_before = est.position_cm()[2];
        est.on_mode_change(inertial_6dof::Mode::hybrid);
        check(est.position_cm()[2] == z_before && z_before < -13.0,
              "on_mode_change between active modes preserves z_out_cm for smooth gliding");

        // 6) JSON telemetry includes pos_cm and diagnostics includes lean mode
        const telemetry::FramePacket json_frame{
            42, 1234, 16, {0.0, 0.0, -14.25, 12.5, -20.0, 3.0},
            {16, 0, 0, 0, 1}, {16, 0, 0, 0, 1}, {}
        };
        std::array<char, 512> json_buf{};
        const auto json_len = telemetry::format_json_packet(json_frame, json_buf);
        const std::string_view json_sv(json_buf.data(), json_len);
        check(json_len > 0 && json_sv.find("\"pos_cm\":{\"x\":0.00,\"y\":0.00,\"z\":-14.25}") != std::string_view::npos,
              "JSON telemetry includes pos_cm translation fields");

        app_meta::DiagnosticInput lean_diag{};
        lean_diag.os_summary = L"Windows 10 x64 (Build 19045.5131)";
        lean_diag.backend_status = L"running";
        lean_diag.translation_mode = 3;
        const auto lean_diag_text = app_meta::build_redacted_diagnostics(lean_diag);
        check(lean_diag_text.find(L"lean=hybrid") != std::wstring::npos,
              "redacted diagnostics reports active 6-DOF lean mode");
    }

    // Update check version parsing, GitHub Release JSON extraction, and pinned URL construction
    {
        static_assert(std::wstring_view(app_meta::version_string) == L"0.3.9");
        static_assert(update_check::is_newer_version("0.3.8", "v0.3.9"));
        static_assert(!update_check::is_newer_version("0.3.9", "v0.3.9"));
        static_assert(!update_check::is_newer_version("0.3.9", "v0.3.8"));
        static_assert(update_check::parse_semver("v0.3.5") == update_check::SemVer{0, 3, 5});
        static_assert(update_check::parse_semver("0.3.4") == update_check::SemVer{0, 3, 4});
        static_assert(update_check::parse_semver("v1.2.3-rc1") == update_check::SemVer{1, 2, 3});
        static_assert(!update_check::parse_semver("invalid").has_value());
        static_assert(!update_check::parse_semver("v1").has_value());
        static_assert(update_check::is_newer_version("0.3.4", "v0.3.5"));
        static_assert(update_check::is_newer_version("0.3.5", "v0.4.0"));
        static_assert(!update_check::is_newer_version("0.3.5", "v0.3.5"));
        static_assert(!update_check::is_newer_version("0.3.5", "v0.3.4"));

        const std::string_view github_json =
            R"({"url":"https://api.github.com/repos/BourbonJin/PodMotion/releases/1","assets":[{"tag_name":"v9.9.9"}],"tag_name":"v0.3.6","html_url":"https://evil.example/phish"})";
        const auto extracted = update_check::extract_release_tag(github_json);
        check(extracted && *extracted == "v0.3.6", "extract_release_tag reads top-level tag_name and ignores nested keys");
        check(update_check::canonical_release_url(*extracted) == L"https://github.com/BourbonJin/PodMotion/releases/tag/v0.3.6",
              "canonical_release_url pins official GitHub Releases tag URL");
        check(update_check::canonical_release_url("v0.3.6/../../evil") == L"https://github.com/BourbonJin/PodMotion/releases/latest",
              "canonical_release_url rejects unsafe tag characters");
        check(!update_check::extract_release_tag(R"({"name":"no-tag"})").has_value(),
              "extract_release_tag returns nullopt when tag_name is absent");
    }

    // Apple RemoteHID (0x00000800) protocol: AirPods 3 / H1 HostConnect, SetReport, DeviceConnect, InputReport
    {
        // 1) Exact wire bytes for HostConnect (20 bytes) and SetReport (26 bytes)
        const auto hc = motion::remotehid_host_connect(1, 0);
        const std::array<std::uint8_t, 20> expected_hc{
            0x04, 0x00, 0x04, 0x00, 0x17, 0x00, 0x00, 0x08, 0x00, 0x00,
            0x08, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00
        };
        check(std::ranges::equal(hc, expected_hc), "RemoteHID HostConnect matches exact wire format");
        bool starts = true;
        check(aap::allowed_request(hc, &starts) && !starts, "aap::allowed_request permits RemoteHID HostConnect");

        const auto sr = motion::remotehid_set_report(7, 0, 10'000, 2);
        const std::array<std::uint8_t, 26> expected_sr{
            0x04, 0x00, 0x04, 0x00, 0x17, 0x00, 0x00, 0x08, 0x00, 0x00,
            0x0e, 0x00, 0x00, 0x02, 0x00, 0x00, 0x07, 0x05, 0x06, 0x00,
            0x02, 0x01, 0x10, 0x27, 0x00, 0x00
        };
        check(std::ranges::equal(sr, expected_sr), "RemoteHID SetReport(dev=7, 10000us) matches exact wire format");
        check(aap::allowed_request(sr, &starts) && starts, "aap::allowed_request permits RemoteHID SetReport start");
        const auto sr_stop = motion::remotehid_set_report(7, 2, 0, 3);
        check(aap::allowed_request(sr_stop, &starts) && !starts, "aap::allowed_request permits RemoteHID SetReport stop");
        check(!aap::allowed_request(motion::remotehid_set_report(0, 0, 20'000, 1)),
              "aap::allowed_request rejects RemoteHID SetReport with device_id=0");
        check(!aap::allowed_request(motion::remotehid_set_report(7, 0, 5'000, 1)),
              "aap::allowed_request rejects RemoteHID SetReport with interval < 10000us");

        // 2) DeviceConnect discovery for "devmotion6"
        std::vector<std::uint8_t> dev_connect(std::begin(motion::remotehid_header), std::end(motion::remotehid_header));
        const std::string plist = "<plist><key>Product</key><string>devmotion6</string></plist>";
        const std::size_t sub_len = 4 + plist.size();
        const std::size_t body_len = 4 + sub_len;
        dev_connect.push_back(static_cast<std::uint8_t>(body_len & 0xff));
        dev_connect.push_back(static_cast<std::uint8_t>((body_len >> 8) & 0xff));
        dev_connect.insert(dev_connect.end(), {0x00, 0x01, 0x00, 0x02});  // side=1 -> side_flag=2
        const std::uint32_t dc_h = 7u | (static_cast<std::uint32_t>(sub_len) << 7) | (0u << 17);
        dev_connect.push_back(static_cast<std::uint8_t>(dc_h & 0xff));
        dev_connect.push_back(static_cast<std::uint8_t>((dc_h >> 8) & 0xff));
        dev_connect.push_back(static_cast<std::uint8_t>((dc_h >> 16) & 0xff));
        dev_connect.push_back(static_cast<std::uint8_t>((dc_h >> 24) & 0xff));
        dev_connect.insert(dev_connect.end(), plist.begin(), plist.end());
        const auto found_rh = motion::find_remotehid_devmotion6(dev_connect);
        check(found_rh && found_rh->device_id == 7 && found_rh->side_flag == 2,
              "find_remotehid_devmotion6 extracts device_id and side_flag from DeviceConnect");

        // 3) InputReport (kind=2, with bit-20 u64 timestamp) decoding into ImuFrame
        std::vector<std::uint8_t> ir(std::begin(motion::remotehid_header), std::end(motion::remotehid_header));
        const std::size_t ir_sub_len = 13 + 58;
        const std::size_t ir_body_len = 4 + ir_sub_len;
        ir.push_back(static_cast<std::uint8_t>(ir_body_len & 0xff));
        ir.push_back(static_cast<std::uint8_t>((ir_body_len >> 8) & 0xff));
        ir.insert(ir.end(), {0x00, 0x05, 0x00, 0x02});
        const std::uint32_t ir_h = 7u | (static_cast<std::uint32_t>(ir_sub_len) << 7) | (2u << 17) | (1u << 20);
        ir.push_back(static_cast<std::uint8_t>(ir_h & 0xff));
        ir.push_back(static_cast<std::uint8_t>((ir_h >> 8) & 0xff));
        ir.push_back(static_cast<std::uint8_t>((ir_h >> 16) & 0xff));
        ir.push_back(static_cast<std::uint8_t>((ir_h >> 24) & 0xff));
        ir.push_back(0x00);  // Input Report type
        for (int i = 0; i < 8; ++i) ir.push_back(static_cast<std::uint8_t>(i));  // u64 timestamp
        std::array<std::uint8_t, 58> blk{};
        blk[0] = 1;
        blk[9] = 2;  // verify RemoteHID does not require H2 byte[9]==3
        blk[20] = 0x00; blk[21] = 0x20;  // x_q15 = +8192 (+0.25)
        blk[48] = static_cast<std::uint8_t>(static_cast<std::uint16_t>(-1000) & 0xff);
        blk[49] = static_cast<std::uint8_t>((static_cast<std::uint16_t>(-1000) >> 8) & 0xff);  // gz = -1g
        ir.insert(ir.end(), blk.begin(), blk.end());
        const auto rh_frames = motion::decode_imu_frames(ir);
        check(rh_frames.size() == 1 && rh_frames[0].rotation.service == motion::remotehid_service_marker &&
              rh_frames[0].hid == motion::RemoteHidTarget{7, 2} &&
              std::abs(rh_frames[0].rotation.x - 0.25) < 1e-4 && rh_frames[0].gravity[2] == -1000,
              "decode_imu_frames decodes RemoteHID devmotion6 InputReport with timestamp");

        motion::ServiceProbe rh_probe(16);
        check(rh_probe.accept_frame(motion::remotehid_service_marker) && rh_probe.locked() &&
              rh_probe.current() == motion::remotehid_service_marker,
              "ServiceProbe locks cleanly onto RemoteHID frames");
    }

    std::cout << "PodMotion SensorDataWX, UDP JSON telemetry, privacy redaction, and pose checks passed.\n";
}
