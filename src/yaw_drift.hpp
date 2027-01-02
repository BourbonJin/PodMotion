// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>

#include "motion.hpp"

namespace head_pose {
// Estimates MEMS gyroscope yaw bias (deg/s) during verified stationary windows inside
// the relaxed forward posture (using hardware ts1 crystal deltas when available and
// full-breathing-cycle ordinary least-squares regression), and subtracts integrated
// drift from Yaw. Independently tracks bounded-box stillness inside the narrow HUD
// sightline cone so natural human breathing micro-sway (+-0.3 deg) never interrupts
// post-turn 6-axis residual self-healing, while deliberate slow aiming sweeps out of
// the anchor box without ever fighting the user's crosshair.
class YawDriftCompensator {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr double ts1_ticks_per_sec = 3'913'250.0;   // AirPods SensorDataWX hardware clock
    static constexpr double max_frame_jump_deg = 0.35;
    static constexpr double max_frame_speed_deg_s = 14.0;
    static constexpr double max_gyro_stationary_deg_s = 12.0;  // allows static raw MEMS ZRO, rejects active turns
    static constexpr double stride_seconds = 0.40;
    static constexpr double max_stride_speed_deg_s = 1.05;     // accommodates +-0.3 deg breathing, rejects active pans
    static constexpr double max_stationary_tilt_span_deg = 0.65;
    static constexpr double max_yaw_corridor_margin_deg = 0.65;
    static constexpr double max_fit_rms_residual_deg = 0.28;
    static constexpr double max_window_rate_deg_s = 0.30;      // symmetric pre-EMA gate above 0.25 deg/s ceiling
    static constexpr double max_bias_rate_deg_s = 0.25;        // 15 deg/min physical MEMS gyro ceiling
    static constexpr double min_bias_deadband_deg_s = 0.015;   // below ~67 s/deg sits inside human noise floor
    static constexpr double max_hann_rect_diff_deg_s = 0.025;  // rejects center-only slouches overweighted by Hann
    static constexpr double max_half_rate_diff_deg_s = 0.068;  // rejects one-half posture shifts across 12s window
    static constexpr double min_half_confirm_deg_s = 0.005;    // both 6s halves must share sign for non-zero lock
    static constexpr double steady_outlier_gap_deg_s = 0.05;   // require 2 windows before large shifts once locked

    static constexpr double post_motion_settle_seconds = 0.60;
    static constexpr double learn_max_yaw_deg = 10.0;
    static constexpr double learn_max_pitch_deg = 12.0;
    static constexpr double learn_max_roll_deg = 10.0;
    // A 12.0 s Hann window places the entire 0.20-0.40 Hz (12-24 breaths/min) resting human
    // breathing band outside the main lobe (<= 0.005 deg/s leakage vs +-0.274 deg/s at 4.0 s).
    static constexpr double initial_window_seconds = 12.0;
    static constexpr double steady_window_seconds = 12.0;
    static constexpr double initial_alpha = 0.90;
    static constexpr double steady_alpha = 0.35;

    static constexpr double hud_bleed_delay_seconds = 3.0;
    static constexpr double hud_bleed_max_yaw_deg = 3.0;
    static constexpr double hud_bleed_max_pitch_deg = 2.5;
    static constexpr double hud_bleed_max_roll_deg = 3.5;
    static constexpr double hud_bleed_box_deg = 1.20;          // 3D angular radius absorbing human breathing sway
    static constexpr double hud_bleed_rate_deg_s = 0.15;

    void on_recenter() noexcept {
        bias_offset_ = 0.0;
        bleed_offset_ = 0.0;
        has_prev_ = false;
        window_active_ = false;
        pending_rate_.reset();
        learn_settle_seconds_ = 0.0;
        reset_bleed();
        prev_ts1_.reset();
    }

    void reset_all() noexcept {
        on_recenter();
        bias_rate_deg_s_ = 0.0;
        has_estimate_ = false;
    }

    double bias_rate_deg_s() const noexcept { return bias_rate_deg_s_; }
    bool has_estimate() const noexcept { return has_estimate_; }

    double apply(const motion::Rotation& q, double raw_yaw_deg, double pitch_deg, double roll_deg,
                 Clock::time_point now, std::optional<double> gyro_mag_deg_s = std::nullopt,
                 std::optional<std::uint32_t> hw_ts1 = std::nullopt) noexcept {
        if (!has_prev_) {
            has_prev_ = true;
            prev_q_ = q;
            prev_raw_yaw_ = raw_yaw_deg;
            unwrapped_yaw_ = raw_yaw_deg;
            prev_at_ = now;
            if (hw_ts1 && *hw_ts1 != 0) prev_ts1_ = *hw_ts1;
            else prev_ts1_.reset();
            learn_settle_seconds_ = 0.0;
            window_active_ = false;
            reset_bleed();
            return raw_yaw_deg;
        }

        const double wall_dt = std::chrono::duration<double>(now - prev_at_).count();
        double dt = wall_dt;
        if (hw_ts1 && *hw_ts1 != 0) {
            if (prev_ts1_) {
                const std::uint32_t delta_ticks = *hw_ts1 - *prev_ts1_;
                if (delta_ticks == 0u) {
                    prev_at_ = now;
                    return std::remainder(raw_yaw_deg - total_offset(), 360.0);
                }
                if (delta_ticks <= 1'000'000u && wall_dt >= 0.0 && wall_dt <= 0.50) {
                    dt = static_cast<double>(delta_ticks) / ts1_ticks_per_sec;
                }
            }
            prev_ts1_ = *hw_ts1;
        } else {
            prev_ts1_.reset();
        }

        const double delta_yaw = std::remainder(raw_yaw_deg - prev_raw_yaw_, 360.0);
        unwrapped_yaw_ += delta_yaw;

        if (dt > 0.0) {
            // Keep subtracting learned constant MEMS bias even across brief (<1s) Bluetooth stalls.
            bias_offset_ += bias_rate_deg_s_ * std::min(dt, 1.0);
        }

        if (dt > 0.0 && dt <= 0.25) {
            const double frame_step = motion::separation_deg(prev_q_, q);
            const double jump_limit = std::max(max_frame_jump_deg, max_frame_speed_deg_s * dt);
            const bool gyro_turning = gyro_mag_deg_s.has_value() &&
                                      (!std::isfinite(*gyro_mag_deg_s) || *gyro_mag_deg_s > max_gyro_stationary_deg_s);

            if (gyro_turning || frame_step > jump_limit) {
                reset_learning();
                reset_bleed();
            } else {
                const double candidate_corrected = std::remainder(raw_yaw_deg - total_offset(), 360.0);
                const bool in_learn_posture = std::abs(candidate_corrected) <= learn_max_yaw_deg &&
                                              std::abs(pitch_deg) <= learn_max_pitch_deg &&
                                              std::abs(roll_deg) <= learn_max_roll_deg;
                if (!in_learn_posture) {
                    reset_learning();
                } else {
                    learn_settle_seconds_ += dt;
                    if (learn_settle_seconds_ >= post_motion_settle_seconds) {
                        if (!window_active_) {
                            start_window(q, pitch_deg, roll_deg);
                        } else {
                            update_learning_window(q, pitch_deg, roll_deg, dt);
                        }
                    }
                }

                update_hud_bleed(candidate_corrected, pitch_deg, roll_deg, dt);
            }
        } else {
            reset_learning();
            reset_bleed();
        }

        const double corrected = std::remainder(raw_yaw_deg - total_offset(), 360.0);
        prev_q_ = q;
        prev_raw_yaw_ = raw_yaw_deg;
        prev_at_ = now;
        return corrected;
    }

private:
    double total_offset() const noexcept {
        return bias_offset_ + bleed_offset_;
    }

    void reset_learning() noexcept {
        learn_settle_seconds_ = 0.0;
        window_active_ = false;
        pending_rate_.reset();
    }

    void reset_bleed() noexcept {
        bleed_seconds_ = 0.0;
        bleed_anchor_active_ = false;
    }

    void update_hud_bleed(double corrected_yaw, double pitch_deg, double roll_deg, double dt) noexcept {
        const bool in_hud_cone = std::abs(corrected_yaw) <= hud_bleed_max_yaw_deg &&
                                 std::abs(pitch_deg) <= hud_bleed_max_pitch_deg &&
                                 std::abs(roll_deg) <= hud_bleed_max_roll_deg;
        if (!in_hud_cone) {
            reset_bleed();
            return;
        }

        // Unwrapped yaw with learned gyro bias removed (unaffected by bleed_offset_ adjustments).
        const double bias_corrected_unwrapped = unwrapped_yaw_ - bias_offset_;
        if (!bleed_anchor_active_) {
            bleed_anchor_active_ = true;
            bleed_anchor_yaw_ = bias_corrected_unwrapped;
            bleed_anchor_pitch_ = pitch_deg;
            bleed_anchor_roll_ = roll_deg;
            bleed_seconds_ = 0.0;
            return;
        }

        const double dy = bias_corrected_unwrapped - bleed_anchor_yaw_;
        const double dp = pitch_deg - bleed_anchor_pitch_;
        const double dr = roll_deg - bleed_anchor_roll_;
        const double excursion_deg = std::sqrt(dy * dy + dp * dp + dr * dr);
        if (excursion_deg > hud_bleed_box_deg) {
            // Deliberate slow aim or head shift exceeded the breathing envelope: re-anchor cleanly.
            bleed_anchor_yaw_ = bias_corrected_unwrapped;
            bleed_anchor_pitch_ = pitch_deg;
            bleed_anchor_roll_ = roll_deg;
            bleed_seconds_ = 0.0;
            return;
        }

        bleed_seconds_ += dt;
        if (bleed_seconds_ >= hud_bleed_delay_seconds) {
            // Softly follow any residual unlearned <0.20 deg/s drift while actively bleeding so long
            // level holds bleed smoothly to 0.0 without drifting out of the 1.20 deg breathing box.
            const double max_slew = 0.20 * dt;
            bleed_anchor_yaw_ += std::clamp(dy, -max_slew, max_slew);

            const double step = std::min(std::abs(corrected_yaw), hud_bleed_rate_deg_s * dt);
            bleed_offset_ += (corrected_yaw >= 0.0 ? step : -step);
        }
    }

    void start_window(const motion::Rotation& q, double pitch_deg, double roll_deg) noexcept {
        window_active_ = true;
        window_elapsed_s_ = 0.0;
        window_start_yaw_ = unwrapped_yaw_;
        stride_q_ = q;
        stride_elapsed_s_ = 0.0;
        min_pitch_ = max_pitch_ = pitch_deg;
        min_roll_ = max_roll_ = roll_deg;
        min_rel_yaw_ = max_rel_yaw_ = 0.0;
        sample_count_ = 0;
        sum_w_ = 0.0;
        sum_t_ = 0.0;
        sum_y_ = 0.0;
        sum_tt_ = 0.0;
        sum_ty_ = 0.0;
        sum_yy_ = 0.0;
        rect_n_ = 0.0;
        rect_t_ = rect_y_ = rect_tt_ = rect_ty_ = 0.0;
        half1_n_ = half2_n_ = 0.0;
        half1_t_ = half1_y_ = half1_tt_ = half1_ty_ = 0.0;
        half2_t_ = half2_y_ = half2_tt_ = half2_ty_ = 0.0;
    }

    void update_learning_window(const motion::Rotation& q, double pitch_deg, double roll_deg, double dt) noexcept {
        window_elapsed_s_ += dt;
        stride_elapsed_s_ += dt;
        const double window_s = window_elapsed_s_;
        const double rel_yaw = unwrapped_yaw_ - window_start_yaw_;

        min_pitch_ = std::min(min_pitch_, pitch_deg);
        max_pitch_ = std::max(max_pitch_, pitch_deg);
        min_roll_ = std::min(min_roll_, roll_deg);
        max_roll_ = std::max(max_roll_, roll_deg);
        min_rel_yaw_ = std::min(min_rel_yaw_, rel_yaw);
        max_rel_yaw_ = std::max(max_rel_yaw_, rel_yaw);

        const double max_allowed_yaw_span = max_bias_rate_deg_s * std::max(1.0, window_s) + max_yaw_corridor_margin_deg;
        bool moved = (max_pitch_ - min_pitch_ > max_stationary_tilt_span_deg) ||
                     (max_roll_ - min_roll_ > max_stationary_tilt_span_deg) ||
                     (max_rel_yaw_ - min_rel_yaw_ > max_allowed_yaw_span);

        if (!moved && stride_elapsed_s_ >= stride_seconds) {
            const double stride_speed = motion::separation_deg(stride_q_, q) / stride_elapsed_s_;
            if (stride_speed > max_stride_speed_deg_s) {
                moved = true;
            } else {
                stride_q_ = q;
                stride_elapsed_s_ = 0.0;
            }
        }

        if (moved) {
            reset_learning();
            return;
        }

        const double target_window = has_estimate_ ? steady_window_seconds : initial_window_seconds;
        const double phase = std::clamp(window_s / target_window, 0.0, 1.0);
        const double s = std::sin(std::numbers::pi * phase);
        const double w = s * s;  // Hann taper over 12s: <= 0.005 deg/s breathing leakage across 0.20-0.40 Hz

        ++sample_count_;
        sum_w_ += w;
        sum_t_ += w * window_s;
        sum_y_ += w * rel_yaw;
        sum_tt_ += w * window_s * window_s;
        sum_ty_ += w * window_s * rel_yaw;
        sum_yy_ += w * rel_yaw * rel_yaw;

        rect_n_ += 1.0;
        rect_t_ += window_s;
        rect_y_ += rel_yaw;
        rect_tt_ += window_s * window_s;
        rect_ty_ += window_s * rel_yaw;

        if (window_s <= target_window * 0.5) {
            half1_n_ += 1.0;
            half1_t_ += window_s;
            half1_y_ += rel_yaw;
            half1_tt_ += window_s * window_s;
            half1_ty_ += window_s * rel_yaw;
        } else {
            half2_n_ += 1.0;
            half2_t_ += window_s;
            half2_y_ += rel_yaw;
            half2_tt_ += window_s * window_s;
            half2_ty_ += window_s * rel_yaw;
        }

        if (window_s < target_window || sample_count_ < 60 || sum_w_ <= 1.0) return;

        const double mean_t = sum_t_ / sum_w_;
        const double mean_y = sum_y_ / sum_w_;
        const double s_tt = sum_tt_ - sum_w_ * mean_t * mean_t;
        const double r_tt = rect_n_ > 2.0 ? rect_tt_ - rect_t_ * rect_t_ / rect_n_ : 0.0;
        const double h1_tt = half1_n_ > 10.0 ? half1_tt_ - half1_t_ * half1_t_ / half1_n_ : 0.0;
        const double h2_tt = half2_n_ > 10.0 ? half2_tt_ - half2_t_ * half2_t_ / half2_n_ : 0.0;
        if (s_tt > 1e-6 && r_tt > 1e-6 && h1_tt > 1e-6 && h2_tt > 1e-6) {
            const double s_ty = sum_ty_ - sum_w_ * mean_t * mean_y;
            const double s_yy = sum_yy_ - sum_w_ * mean_y * mean_y;
            const double rate = s_ty / s_tt;
            const double rss = std::max(0.0, s_yy - rate * s_ty);
            const double rms_residual = std::sqrt(rss / sum_w_);

            const double rect_rate = (rect_ty_ - rect_t_ * rect_y_ / rect_n_) / r_tt;
            const double h1_rate = (half1_ty_ - half1_t_ * half1_y_ / half1_n_) / h1_tt;
            const double h2_rate = (half2_ty_ - half2_t_ * half2_y_ / half2_n_) / h2_tt;

            const bool linear_uniform =
                std::abs(rate) <= max_window_rate_deg_s &&
                rms_residual <= max_fit_rms_residual_deg &&
                std::abs(rate - rect_rate) <= max_hann_rect_diff_deg_s &&
                std::abs(h1_rate - h2_rate) <= max_half_rate_diff_deg_s;

            if (linear_uniform) {
                if (std::abs(rate) < min_bias_deadband_deg_s) {
                    // 12 continuous seconds of verified zero hardware drift: clear any stale bias cleanly.
                    pending_rate_.reset();
                    bias_rate_deg_s_ = 0.0;
                    has_estimate_ = false;
                } else {
                    const double sgn = rate >= 0.0 ? 1.0 : -1.0;
                    const double min_half = std::min(sgn * h1_rate, sgn * h2_rate);
                    const double avg_half = 0.5 * (sgn * h1_rate + sgn * h2_rate);
                    const bool both_halves_confirm =
                        min_half >= min_half_confirm_deg_s && avg_half >= 0.45 * std::abs(rate);
                    if (both_halves_confirm) {
                        if (!has_estimate_) {
                            pending_rate_.reset();
                            bias_rate_deg_s_ = std::clamp(initial_alpha * rate, -max_bias_rate_deg_s, max_bias_rate_deg_s);
                            has_estimate_ = true;
                        } else if (std::abs(rate - bias_rate_deg_s_) <= steady_outlier_gap_deg_s) {
                            pending_rate_.reset();
                            bias_rate_deg_s_ += steady_alpha * (rate - bias_rate_deg_s_);
                            bias_rate_deg_s_ = std::clamp(bias_rate_deg_s_, -max_bias_rate_deg_s, max_bias_rate_deg_s);
                        } else if (pending_rate_ && std::abs(rate - *pending_rate_) <= steady_outlier_gap_deg_s) {
                            const double avg = 0.5 * (*pending_rate_ + rate);
                            pending_rate_.reset();
                            bias_rate_deg_s_ += initial_alpha * (avg - bias_rate_deg_s_);
                            bias_rate_deg_s_ = std::clamp(bias_rate_deg_s_, -max_bias_rate_deg_s, max_bias_rate_deg_s);
                        } else {
                            pending_rate_ = rate;
                        }
                    } else {
                        pending_rate_.reset();
                    }
                }
            } else {
                pending_rate_.reset();
            }
        } else {
            pending_rate_.reset();
        }
        start_window(q, pitch_deg, roll_deg);
    }

    bool has_prev_ = false;
    bool window_active_ = false;
    bool has_estimate_ = false;
    bool bleed_anchor_active_ = false;
    motion::Rotation prev_q_{};
    motion::Rotation stride_q_{};
    std::optional<std::uint32_t> prev_ts1_{};
    double prev_raw_yaw_ = 0.0;
    double unwrapped_yaw_ = 0.0;
    Clock::time_point prev_at_{};
    double window_elapsed_s_ = 0.0;
    double stride_elapsed_s_ = 0.0;
    double window_start_yaw_ = 0.0;
    double min_pitch_ = 0.0, max_pitch_ = 0.0;
    double min_roll_ = 0.0, max_roll_ = 0.0;
    double min_rel_yaw_ = 0.0, max_rel_yaw_ = 0.0;
    std::size_t sample_count_ = 0;
    double sum_w_ = 0.0;
    double sum_t_ = 0.0, sum_y_ = 0.0;
    double sum_tt_ = 0.0, sum_ty_ = 0.0, sum_yy_ = 0.0;
    double rect_n_ = 0.0;
    double rect_t_ = 0.0, rect_y_ = 0.0, rect_tt_ = 0.0, rect_ty_ = 0.0;
    double half1_n_ = 0.0, half2_n_ = 0.0;
    double half1_t_ = 0.0, half1_y_ = 0.0, half1_tt_ = 0.0, half1_ty_ = 0.0;
    double half2_t_ = 0.0, half2_y_ = 0.0, half2_tt_ = 0.0, half2_ty_ = 0.0;
    double learn_settle_seconds_ = 0.0;
    double bleed_seconds_ = 0.0;
    double bleed_anchor_yaw_ = 0.0;
    double bleed_anchor_pitch_ = 0.0;
    double bleed_anchor_roll_ = 0.0;
    double bias_rate_deg_s_ = 0.0;
    std::optional<double> pending_rate_{};
    double bias_offset_ = 0.0;
    double bleed_offset_ = 0.0;
};
}  // namespace head_pose
