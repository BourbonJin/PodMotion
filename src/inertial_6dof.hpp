// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

#include "head_pose.hpp"
#include "motion.hpp"
#include "sample_rate.hpp"

namespace inertial_6dof {

enum class Mode : std::uint8_t {
    off = 0,
    pitch_link = 1,  // Unilateral look-down pitch -> smooth forward Z
    lean_latch = 2,  // Bi-stable lean-forward / lean-back pulse state machine
    hybrid = 3,      // Look-down pitch base + lean-forward latch boost
};

// Pure-earbud Z-axis (forward/backward) 6-DOF estimator for seated cockpit sims.
// X (left/right) and Y (up/down) remain strictly 0.0 cm to avoid lateral/vertical
// drift and conflict with OpenTrack's optional Neck Model.
//
// Design:
// - Unified Z-axis front-end: quaternion cockpit-axis projection + 3-frame (60 ms)
//   GLRT zero-velocity bias tracking + axis-selective yaw/roll gyro turn gating
//   (no fragile explicit lever-arm differentiation that requires L/R bud ID).
// - Pitch Link: unilateral C1 smoothstep on look-down pitch (-12..-40 deg -> 0..-14 cm);
//   looking up (pitch > 0) stays strictly 0 cm for air-to-air dogfighting.
// - Lean Latch: bi-stable pulse state machine (0 cm <-> -16 cm) triggered by a crisp
//   forward/backward velocity pulse with 450 ms post-transition braking-lobe cooldown,
//   eliminating cumulative return-to-zero drift and hold drift completely.
// - Hybrid: look-down pitch base (up to -10 cm) + lean-latch boost (-10 cm).
class Estimator {
public:
    static constexpr double accel_scale_ms2 = 9.80665 / 1024.0;      // Q10 g -> m/s^2
    static constexpr double gyro_scale_deg_s = 180.0 / (512.0 * 3.14159265358979323846);  // Q9 rad/s -> deg/s
    static constexpr double ts1_ticks_per_sec = motion::ts1_ticks_per_sec;
    static constexpr std::size_t glrt_window = 3;                    // ~60 ms at 50 Hz

    struct Config {
        double glrt_accel_sigma_ms2 = 0.16;
        double glrt_gyro_sigma_deg_s = 12.0;
        double glrt_threshold = 1.5;
        double gate_yaw_deg_s = 25.0;        // tight gate on horizontal head turns
        double gate_roll_deg_s = 35.0;       // gate on fast head roll
        double gate_pitch_deg_s = 60.0;      // permissive on pitch so leaning into MFDs works
        double gate_cooldown_s = 0.14;

        // Pulse state machine parameters (for lean_latch and hybrid boost)
        double pulse_vel_tau_s = 0.55;       // short-memory velocity integrator for pulse detection
        double latch_in_vel_ms = 0.18;       // forward pulse threshold (-v >= 0.18 m/s)
        double latch_out_vel_ms = 0.16;      // lean-back unlock threshold (+v >= 0.16 m/s)
        double latch_cooldown_s = 0.45;      // ignores immediate braking lobe after state flip

        // Output geometry (OpenTrack -Z = forward)
        double pitch_deadzone_deg = 12.0;    // look-down deadzone (0..-12 deg stays 0 cm)
        double pitch_full_deg = 40.0;        // full look-down reach (-40 deg)
        double pitch_only_max_cm = 14.0;     // max forward Z in pitch_link mode
        double latch_only_cm = 16.0;         // latched forward Z in lean_latch mode
        double hybrid_pitch_max_cm = 10.0;   // pitch base max Z in hybrid mode
        double hybrid_latch_cm = 10.0;       // extra latched Z in hybrid mode
        double smooth_tau_s = 0.11;          // critically smooth glide toward target Z
    };

    Estimator() = default;
    explicit Estimator(Config cfg) noexcept : cfg_(cfg) {}

    void reset() noexcept {
        pulse_vel_ms_ = 0.0;
        bias_z_ms2_ = 0.0;
        bias_initialized_ = false;
        latched_ = false;
        latch_cooldown_s_ = 0.0;
        turn_cooldown_s_ = 0.0;
        z_out_cm_ = 0.0;
        window_pos_ = 0;
        window_count_ = 0;
        glrt_energy_.fill(0.0);
        last_ts1_.reset();
    }

    bool latched() const noexcept { return latched_; }

    // Call when switching between active modes (pitch_link / lean_latch / hybrid) so
    // pulse state resets cleanly while z_out_cm_ glides smoothly instead of snapping.
    void on_mode_change(Mode next) noexcept {
        if (next == Mode::off) {
            reset();
            return;
        }
        pulse_vel_ms_ = 0.0;
        latched_ = false;
        latch_cooldown_s_ = 0.0;
    }

    // Feed every decoded IMU frame in a packet (using hardware ts1 for exact dt).
    // pitch_deg follows head_pose::opentrack (+up, -down).
    // Returns OpenTrack translation in centimeters: {0, 0, z_back} (-Z = forward).
    std::array<double, 3> update(Mode mode,
                                 const head_pose::Reference& reference,
                                 const motion::ImuFrame& frame,
                                 double pitch_deg,
                                 double fallback_dt_s = 0.02) noexcept {
        if (mode == Mode::off) {
            reset();
            return {0.0, 0.0, 0.0};
        }

        const DtStep step = compute_dt(frame.ts1, fallback_dt_s);
        if (step.duplicate) {
            return position_cm();
        }

        if (mode == Mode::lean_latch || mode == Mode::hybrid) {
            update_pulse_latch(reference, frame, step.integ_dt, step.elapsed_dt);
        } else {
            latched_ = false;
            pulse_vel_ms_ = 0.0;
        }

        double target_z_cm = 0.0;
        switch (mode) {
            case Mode::pitch_link:
                target_z_cm = -pitch_forward_cm(pitch_deg, cfg_.pitch_only_max_cm);
                break;
            case Mode::lean_latch:
                target_z_cm = latched_ ? -cfg_.latch_only_cm : 0.0;
                break;
            case Mode::hybrid:
                target_z_cm = -pitch_forward_cm(pitch_deg, cfg_.hybrid_pitch_max_cm) -
                              (latched_ ? cfg_.hybrid_latch_cm : 0.0);
                break;
            case Mode::off:
                break;
        }

        const double alpha = 1.0 - std::exp(-step.elapsed_dt / std::max(0.01, cfg_.smooth_tau_s));
        z_out_cm_ += (target_z_cm - z_out_cm_) * alpha;
        if (std::abs(z_out_cm_) < 1e-4 && target_z_cm == 0.0) z_out_cm_ = 0.0;
        return position_cm();
    }

    std::array<double, 3> position_cm() const noexcept {
        return {0.0, 0.0, z_out_cm_};
    }

private:
    double pitch_forward_cm(double pitch_deg, double max_cm) const noexcept {
        // Unilateral look-down mapping: looking up (pitch_deg > 0) stays strictly 0.
        const double down_deg = -pitch_deg;
        if (down_deg <= cfg_.pitch_deadzone_deg) return 0.0;
        const double span = std::max(1.0, cfg_.pitch_full_deg - cfg_.pitch_deadzone_deg);
        const double u = std::clamp((down_deg - cfg_.pitch_deadzone_deg) / span, 0.0, 1.0);
        const double smooth = u * u * (3.0 - 2.0 * u);
        return max_cm * smooth;
    }

    void update_pulse_latch(const head_pose::Reference& reference,
                            const motion::ImuFrame& frame,
                            double integ_dt,
                            double elapsed_dt) noexcept {
        // Empirical AirPods SensorDataWX sign: block[38..43] reports inertial reaction
        // (-a_kinematic), so leaning forward (+axes.forward) produces negative values.
        const auto rel = head_pose::relative_rotation(reference.center, frame.rotation);
        const head_pose::Vector a_bud{
            frame.user_accel[0] * accel_scale_ms2,
            frame.user_accel[1] * accel_scale_ms2,
            frame.user_accel[2] * accel_scale_ms2,
        };
        const auto a_neutral = rotate_vector(rel, a_bud);
        const double a_z_raw = head_pose::dot(a_neutral, reference.axes.forward);

        const head_pose::Vector w_bud{
            frame.f26[0] * gyro_scale_deg_s,
            frame.f26[1] * gyro_scale_deg_s,
            frame.f26[2] * gyro_scale_deg_s,
        };
        const auto w_neutral = rotate_vector(rel, w_bud);
        const double w_yaw = std::abs(head_pose::dot(w_neutral, reference.axes.up));
        const double w_pitch = std::abs(head_pose::dot(w_neutral, reference.axes.left));
        const double w_roll = std::abs(head_pose::dot(w_neutral, reference.axes.forward));
        const double w_mag = std::sqrt(w_yaw * w_yaw + w_pitch * w_pitch + w_roll * w_roll);

        if (!bias_initialized_) {
            if (w_mag < cfg_.glrt_gyro_sigma_deg_s && std::abs(a_z_raw) < 0.8) {
                bias_z_ms2_ = a_z_raw;
                bias_initialized_ = true;
            }
            return;
        }

        const double a_z = a_z_raw - bias_z_ms2_;

        // 3-frame (60 ms) GLRT normalized energy window for stationary bias tracking.
        const double na = a_z / cfg_.glrt_accel_sigma_ms2;
        const double nw = w_mag / cfg_.glrt_gyro_sigma_deg_s;
        glrt_energy_[window_pos_] = na * na + nw * nw;
        window_pos_ = (window_pos_ + 1) % glrt_window;
        if (window_count_ < glrt_window) ++window_count_;

        double mean_energy = 0.0;
        for (std::size_t i = 0; i < window_count_; ++i) mean_energy += glrt_energy_[i];
        mean_energy /= static_cast<double>(window_count_);
        const bool is_zupt = (window_count_ >= glrt_window) && (mean_energy < cfg_.glrt_threshold);

        // Axis-selective turn gating: suppress lever-arm crosstalk during head turns.
        const bool turning = (w_yaw > cfg_.gate_yaw_deg_s) ||
                             (w_roll > cfg_.gate_roll_deg_s) ||
                             (w_pitch > cfg_.gate_pitch_deg_s);
        if (turning) {
            turn_cooldown_s_ = cfg_.gate_cooldown_s;
        } else {
            turn_cooldown_s_ = std::max(0.0, turn_cooldown_s_ - elapsed_dt);
        }

        if (latch_cooldown_s_ > 0.0) {
            latch_cooldown_s_ = std::max(0.0, latch_cooldown_s_ - elapsed_dt);
        }

        if (is_zupt) {
            pulse_vel_ms_ = 0.0;
            const double alpha = std::min(integ_dt * 0.5, 0.02);
            bias_z_ms2_ += (a_z_raw - bias_z_ms2_) * alpha;
            return;
        }

        if (turn_cooldown_s_ > 0.0 || latch_cooldown_s_ > 0.0) {
            pulse_vel_ms_ = 0.0;
            return;
        }

        const double decay = std::exp(-integ_dt / std::max(0.05, cfg_.pulse_vel_tau_s));
        pulse_vel_ms_ = (pulse_vel_ms_ + a_z * integ_dt) * decay;

        if (!latched_ && pulse_vel_ms_ <= -cfg_.latch_in_vel_ms) {
            latched_ = true;
            pulse_vel_ms_ = 0.0;
            latch_cooldown_s_ = cfg_.latch_cooldown_s;
        } else if (latched_ && pulse_vel_ms_ >= cfg_.latch_out_vel_ms) {
            latched_ = false;
            pulse_vel_ms_ = 0.0;
            latch_cooldown_s_ = cfg_.latch_cooldown_s;
        }
    }

    static head_pose::Vector rotate_vector(const motion::Rotation& q, const head_pose::Vector& v) noexcept {
        const double tx = 2.0 * (q.y * v[2] - q.z * v[1]);
        const double ty = 2.0 * (q.z * v[0] - q.x * v[2]);
        const double tz = 2.0 * (q.x * v[1] - q.y * v[0]);
        return {
            v[0] + q.w * tx + (q.y * tz - q.z * ty),
            v[1] + q.w * ty + (q.z * tx - q.x * tz),
            v[2] + q.w * tz + (q.x * ty - q.y * tx),
        };
    }

    struct DtStep {
        double integ_dt = 0.02;
        double elapsed_dt = 0.02;
        bool duplicate = false;
    };

    DtStep compute_dt(std::uint32_t ts1, double fallback_dt_s) noexcept {
        const double fallback = std::clamp(fallback_dt_s, 0.002, 0.05);
        DtStep step{fallback, fallback, false};
        if (last_ts1_) {
            const std::uint32_t delta = ts1 - *last_ts1_;
            if (delta < 2'000u) {
                // Duplicate or sub-0.5 ms hardware timestamp: skip rather than double-integrating.
                return {0.0, 0.0, true};
            }
            if (delta <= 1'000'000u) {
                const double raw = static_cast<double>(delta) / ts1_ticks_per_sec;
                step.integ_dt = std::clamp(raw, 0.002, 0.05);
                step.elapsed_dt = std::clamp(raw, 0.002, 0.25);
            }
        }
        last_ts1_ = ts1;
        return step;
    }

    Config cfg_{};
    double pulse_vel_ms_ = 0.0;
    double bias_z_ms2_ = 0.0;
    bool bias_initialized_ = false;
    bool latched_ = false;
    double latch_cooldown_s_ = 0.0;
    double turn_cooldown_s_ = 0.0;
    double z_out_cm_ = 0.0;
    std::array<double, glrt_window> glrt_energy_{};
    std::size_t window_pos_ = 0;
    std::size_t window_count_ = 0;
    std::optional<std::uint32_t> last_ts1_{};
};

}  // namespace inertial_6dof
