#include "../src/app_metadata.hpp"
#include "../src/backend_status.hpp"
#include "../src/battery.hpp"
#include "../src/bluetooth_address.hpp"
#include "../src/client_config.hpp"
#include "../src/client_i18n.hpp"
#include "../src/head_pose.hpp"
#include "../src/pitch_calibration.hpp"
#include "../src/sensor_service.hpp"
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
              continuity.accept(neutral, time + 40ms), "a single outlier is discarded");
        for (auto step = 60ms; step <= 160ms; step += 20ms)
            check(!continuity.accept(positive[0], time + step), "a short burst of large jumps is discarded");
        check(continuity.accept(neutral, time + 180ms), "return from a burst keeps the last good pose");
        check(!continuity.accept(positive[0], time + 1s) &&
              !continuity.accept(positive[0], time + 1080ms) &&
              continuity.accept(positive[0], time + 1160ms),
              "a sustained new pose resumes after confirming continuity");
        check(continuity.accept(positive[0], time + 3s), "an unchanged pose resumes on the first frame after a gap");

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
        auto t = pitch_calibration::QuickTracker::Clock::now();
        qt.start(t);
        pitch_calibration::QuickTracker::StepResult res{};
        // Step 0: neutral hold (~0.9 s at 50 Hz)
        for (int i = 0; i < 46; ++i) {
            res = qt.update(neutral, t);
            t += 20ms;
            if (res.step == 1) break;
        }
        check(res.step == 1 && res.status == pitch_calibration::QuickTracker::Status::waiting,
              "quick calibration auto-advances from neutral hold to pitch-up");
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
          probe.current() == 14, "fallback from service 16 to 14 after 4 seconds");
    check(probe.poll_fallback(t0 + std::chrono::seconds(8)) == motion::ServiceProbe::FallbackAction::switch_service &&
          probe.current() == 6, "fallback from service 14 to 6 after 8 seconds");
    check(probe.poll_fallback(t0 + std::chrono::seconds(12)) == motion::ServiceProbe::FallbackAction::exhausted,
          "report exhaustion after all three candidate services time out");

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
    }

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
        diag_in.fps = 50.1;
        diag_in.longest_gap_ms = 29;
        const auto diag_text = app_meta::build_redacted_diagnostics(diag_in);
        check(diag_text.find(L"AABBCC") == std::wstring::npos &&
              diag_text.find(L"112233") == std::wstring::npos &&
              diag_text.find(L"JinSecretAirPods") == std::wstring::npos &&
              diag_text.find(L"MAC=XX:XX:XX:XX:XX:XX") != std::wstring::npos &&
              diag_text.find(L"phase=rolled_back, stage=oem-restored, rollback=latched") != std::wstring::npos &&
              diag_text.find(L"PodMotion v0.3.0") != std::wstring::npos,
              "diagnostic summary strips PII while exposing backend rollback phase and stage");

        // Backend runtime status contract (PM-002, PM-005, PM-007)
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

    std::cout << "PodMotion SensorDataWX, UDP JSON telemetry, privacy redaction, and pose checks passed.\n";
}
