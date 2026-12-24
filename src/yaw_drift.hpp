#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <optional>

#include "motion.hpp"

namespace head_pose {
// Estimates MEMS gyroscope yaw bias (deg/s) ONLY during verified stationary windows
// inside the relaxed forward posture (after post-turn mechanical/filter settling),
// using hardware gyro gating + online least-squares linear regression (immune to 50 Hz
// micro-jitter and non-linear head wiggles), and subtracts integrated drift from Yaw.
// Also applies an ultra-gentle residual bleed ONLY inside the narrow straight-ahead
// HUD sightline cone after sustained stillness, never pulling UFC/MFD or side glances.
class YawDriftCompensator {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr double max_frame_jump_deg = 0.35;
    static constexpr double max_frame_speed_deg_s = 14.0;
    static constexpr double max_gyro_stationary_deg_s = 12.0;  // allows static raw MEMS ZRO, rejects active turns
    static constexpr double stride_seconds = 0.40;
    static constexpr double max_stride_speed_deg_s = 1.0;
    static constexpr double max_stationary_tilt_span_deg = 0.65;
    static constexpr double max_yaw_corridor_margin_deg = 0.50;
    static constexpr double max_fit_rms_residual_deg = 0.28;
    static constexpr double max_bias_rate_deg_s = 0.25;        // 15 deg/min physical MEMS gyro ceiling

    static constexpr double post_motion_settle_seconds = 0.60;
    static constexpr double learn_max_yaw_deg = 10.0;
    static constexpr double learn_max_pitch_deg = 12.0;
    static constexpr double learn_max_roll_deg = 10.0;
    static constexpr double initial_window_seconds = 2.2;
    static constexpr double steady_window_seconds = 2.5;
    static constexpr double initial_alpha = 0.55;
    static constexpr double steady_alpha = 0.25;

    static constexpr double hud_bleed_delay_seconds = 3.0;
    static constexpr double hud_bleed_max_yaw_deg = 3.0;
    static constexpr double hud_bleed_max_pitch_deg = 2.5;
    static constexpr double hud_bleed_max_roll_deg = 3.5;
    static constexpr double hud_bleed_rate_deg_s = 0.14;

    void on_recenter() noexcept {
        accumulated_offset_ = 0.0;
        has_prev_ = false;
        window_active_ = false;
        steady_seconds_ = 0.0;
    }

    void reset_all() noexcept {
        on_recenter();
        bias_rate_deg_s_ = 0.0;
        has_estimate_ = false;
    }

    double bias_rate_deg_s() const noexcept { return bias_rate_deg_s_; }
    bool has_estimate() const noexcept { return has_estimate_; }

    double apply(const motion::Rotation& q, double raw_yaw_deg, double pitch_deg, double roll_deg,
                 Clock::time_point now, std::optional<double> gyro_mag_deg_s = std::nullopt) noexcept {
        if (!has_prev_) {
            has_prev_ = true;
            prev_q_ = q;
            prev_raw_yaw_ = raw_yaw_deg;
            unwrapped_yaw_ = raw_yaw_deg;
            prev_at_ = now;
            steady_seconds_ = 0.0;
            window_active_ = false;
            return raw_yaw_deg;
        }

        const double dt = std::chrono::duration<double>(now - prev_at_).count();
        const double delta_yaw = std::remainder(raw_yaw_deg - prev_raw_yaw_, 360.0);
        unwrapped_yaw_ += delta_yaw;

        if (dt > 0.0 && dt <= 0.25) {
            accumulated_offset_ += bias_rate_deg_s_ * dt;

            const double frame_step = motion::separation_deg(prev_q_, q);
            const double jump_limit = std::max(max_frame_jump_deg, max_frame_speed_deg_s * dt);
            const bool gyro_turning = gyro_mag_deg_s.has_value() &&
                                      (!std::isfinite(*gyro_mag_deg_s) || *gyro_mag_deg_s > max_gyro_stationary_deg_s);

            if (gyro_turning || frame_step > jump_limit) {
                reset_stationary();
            } else {
                steady_seconds_ += dt;
                const double candidate_corrected = std::remainder(raw_yaw_deg - accumulated_offset_, 360.0);
                const bool in_learn_posture = std::abs(candidate_corrected) <= learn_max_yaw_deg &&
                                              std::abs(pitch_deg) <= learn_max_pitch_deg &&
                                              std::abs(roll_deg) <= learn_max_roll_deg;

                if (!in_learn_posture) {
                    // Require fresh stillness inside the forward zone upon returning from off-center
                    // so slow pans from check-six never skip post-turn settle or trigger HUD bleed early.
                    reset_stationary();
                } else if (steady_seconds_ >= post_motion_settle_seconds) {
                    if (!window_active_) {
                        start_window(now, q, pitch_deg, roll_deg);
                    } else {
                        update_learning_window(now, q, pitch_deg, roll_deg);
                    }
                }
            }
        } else {
            reset_stationary();
        }

        double corrected = std::remainder(raw_yaw_deg - accumulated_offset_, 360.0);
        if (dt > 0.0 && dt <= 0.25 &&
            steady_seconds_ >= hud_bleed_delay_seconds &&
            std::abs(corrected) <= hud_bleed_max_yaw_deg &&
            std::abs(pitch_deg) <= hud_bleed_max_pitch_deg &&
            std::abs(roll_deg) <= hud_bleed_max_roll_deg) {
            const double step = std::min(std::abs(corrected), hud_bleed_rate_deg_s * dt);
            accumulated_offset_ += (corrected >= 0.0 ? step : -step);
            corrected = std::remainder(raw_yaw_deg - accumulated_offset_, 360.0);
        }

        prev_q_ = q;
        prev_raw_yaw_ = raw_yaw_deg;
        prev_at_ = now;
        return corrected;
    }

private:
    void reset_stationary() noexcept {
        steady_seconds_ = 0.0;
        window_active_ = false;
    }

    void start_window(Clock::time_point now, const motion::Rotation& q, double pitch_deg, double roll_deg) noexcept {
        window_active_ = true;
        window_start_ = now;
        window_start_yaw_ = unwrapped_yaw_;
        stride_q_ = q;
        stride_at_ = now;
        min_pitch_ = max_pitch_ = pitch_deg;
        min_roll_ = max_roll_ = roll_deg;
        min_rel_yaw_ = max_rel_yaw_ = 0.0;
        sample_count_ = 1;
        sum_t_ = 0.0;
        sum_y_ = 0.0;
        sum_tt_ = 0.0;
        sum_ty_ = 0.0;
        sum_yy_ = 0.0;
    }

    void update_learning_window(Clock::time_point now, const motion::Rotation& q,
                                double pitch_deg, double roll_deg) noexcept {
        const double window_s = std::chrono::duration<double>(now - window_start_).count();
        const double rel_yaw = unwrapped_yaw_ - window_start_yaw_;

        min_pitch_ = std::min(min_pitch_, pitch_deg);
        max_pitch_ = std::max(max_pitch_, pitch_deg);
        min_roll_ = std::min(min_roll_, roll_deg);
        max_roll_ = std::max(max_roll_, roll_deg);
        min_rel_yaw_ = std::min(min_rel_yaw_, rel_yaw);
        max_rel_yaw_ = std::max(max_rel_yaw_, rel_yaw);

        const double max_allowed_yaw_span = max_bias_rate_deg_s * std::max(0.5, window_s) + max_yaw_corridor_margin_deg;
        bool moved = (max_pitch_ - min_pitch_ > max_stationary_tilt_span_deg) ||
                     (max_roll_ - min_roll_ > max_stationary_tilt_span_deg) ||
                     (max_rel_yaw_ - min_rel_yaw_ > max_allowed_yaw_span);

        const double stride_dt = std::chrono::duration<double>(now - stride_at_).count();
        if (!moved && stride_dt >= stride_seconds) {
            const double stride_speed = motion::separation_deg(stride_q_, q) / stride_dt;
            if (stride_speed > max_stride_speed_deg_s) {
                moved = true;
            } else {
                stride_q_ = q;
                stride_at_ = now;
            }
        }

        if (moved) {
            reset_stationary();
            return;
        }

        ++sample_count_;
        sum_t_ += window_s;
        sum_y_ += rel_yaw;
        sum_tt_ += window_s * window_s;
        sum_ty_ += window_s * rel_yaw;
        sum_yy_ += rel_yaw * rel_yaw;

        if (window_s < 0.8 || sample_count_ < 10) return;

        const double n = static_cast<double>(sample_count_);
        const double mean_t = sum_t_ / n;
        const double mean_y = sum_y_ / n;
        const double s_tt = sum_tt_ - n * mean_t * mean_t;
        if (s_tt <= 1e-6) return;

        const double s_ty = sum_ty_ - n * mean_t * mean_y;
        const double s_yy = sum_yy_ - n * mean_y * mean_y;
        const double rate = s_ty / s_tt;
        const double rss = std::max(0.0, s_yy - rate * s_ty);
        const double rms_residual = std::sqrt(rss / n);

        if (std::abs(rate) > max_bias_rate_deg_s || rms_residual > max_fit_rms_residual_deg) {
            // Exceeds physical MEMS stationary drift rate or exhibits non-linear human motion:
            // reset stillness timer too so deliberate slow HUD aiming is never fought by hud_bleed.
            reset_stationary();
            return;
        }

        const double target_window = has_estimate_ ? steady_window_seconds : initial_window_seconds;
        if (window_s >= target_window) {
            const double alpha = has_estimate_ ? steady_alpha : initial_alpha;
            bias_rate_deg_s_ += alpha * (rate - bias_rate_deg_s_);
            bias_rate_deg_s_ = std::clamp(bias_rate_deg_s_, -max_bias_rate_deg_s, max_bias_rate_deg_s);
            has_estimate_ = true;
            start_window(now, q, pitch_deg, roll_deg);
        }
    }

    bool has_prev_ = false;
    bool window_active_ = false;
    bool has_estimate_ = false;
    motion::Rotation prev_q_{};
    motion::Rotation stride_q_{};
    double prev_raw_yaw_ = 0.0;
    double unwrapped_yaw_ = 0.0;
    Clock::time_point prev_at_{};
    Clock::time_point window_start_{};
    Clock::time_point stride_at_{};
    double window_start_yaw_ = 0.0;
    double min_pitch_ = 0.0, max_pitch_ = 0.0;
    double min_roll_ = 0.0, max_roll_ = 0.0;
    double min_rel_yaw_ = 0.0, max_rel_yaw_ = 0.0;
    std::size_t sample_count_ = 0;
    double sum_t_ = 0.0, sum_y_ = 0.0;
    double sum_tt_ = 0.0, sum_ty_ = 0.0, sum_yy_ = 0.0;
    double steady_seconds_ = 0.0;
    double bias_rate_deg_s_ = 0.0;
    double accumulated_offset_ = 0.0;
};
}  // namespace head_pose
