// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <chrono>
#include <variant>

#include "head_pose.hpp"

namespace pitch_calibration {
using namespace std::chrono_literals;

struct Phase {
    std::chrono::milliseconds end, sample_from, sample_until;
};

// Take samples at the end of each hold, after the user has moved into position.
inline constexpr std::array<Phase, 9> phases{{
    {4s, 2s, 3800ms},
    {8s, 6200ms, 7800ms},
    {11s, 9600ms, 10800ms},
    {15s, 13200ms, 14800ms},
    {19s, 17200ms, 18800ms},
    {23s, 21200ms, 22800ms},
    {27s, 25200ms, 26800ms},
    {31s, 29200ms, 30800ms},
    {34s, {}, {}},
}};

inline constexpr std::array<std::size_t, 2> validation_phases{5, 7};
using Samples = std::array<std::vector<motion::Rotation>, phases.size() - 1>;
using ValidationMotions = std::array<std::vector<motion::Rotation>, validation_phases.size()>;

enum class Failure { unstable, inconsistent, verification, moving_yaw, excessive_nod };

struct Fit {
    head_pose::Vector turn_right, look_up;
    head_pose::PitchYaw pitch_yaw{};
    double peak_yaw = 0;
    double held_roll = 0;
};

inline std::optional<motion::Rotation> steady_mean(const std::vector<motion::Rotation>& samples,
                                                   std::size_t min_samples = 35) {
    if (samples.size() < min_samples) return std::nullopt;
    const auto& first = samples.front();
    motion::Rotation mean{first.service, 0, 0, 0, 0};
    for (const auto& q : samples) {
        const bool same_sign = first.x*q.x + first.y*q.y + first.z*q.z + first.w*q.w >= 0;
        const double sign = same_sign ? 1 : -1;
        mean.x += sign*q.x;
        mean.y += sign*q.y;
        mean.z += sign*q.z;
        mean.w += sign*q.w;
    }
    const double length = std::sqrt(mean.x*mean.x + mean.y*mean.y + mean.z*mean.z + mean.w*mean.w);
    if (length == 0) return std::nullopt;
    mean = {mean.service, mean.x/length, mean.y/length, mean.z/length, mean.w/length};
    double squared_error = 0;
    for (const auto& q : samples) {
        const auto angle = motion::separation_deg(mean, q);
        squared_error += angle*angle;
    }
    if (squared_error > samples.size() * 6.0 * 6.0) return std::nullopt;
    return mean;
}

inline head_pose::Vector horizontal(const head_pose::Vector& axis, const head_pose::Vector& up) {
    const double vertical = head_pose::dot(axis, up);
    return {axis[0] - vertical*up[0], axis[1] - vertical*up[1], axis[2] - vertical*up[2]};
}

inline std::optional<head_pose::Vector> nod_axis(const motion::Rotation& neutral, const motion::Rotation& held,
                                                 bool upward, Failure* error = nullptr) {
    const auto change = head_pose::relative_rotation(neutral, held);
    const auto plane = horizontal({change.x, change.y, change.z}, head_pose::world_up(neutral));
    const auto length = std::sqrt(head_pose::dot(plane, plane));
    constexpr double degrees = 180.0 / std::numbers::pi;
    const auto angle = 2 * std::atan2(length, std::abs(change.w)) * degrees;
    if (angle > 40 && error) *error = Failure::excessive_nod;
    if (angle < 8 || angle > 40) return std::nullopt;
    const double sign = upward == (change.w >= 0) ? 1 : -1;
    return head_pose::Vector{sign*plane[0]/length, sign*plane[1]/length, sign*plane[2]/length};
}

struct HeadingError {
    double peak = 0;
    double squared = 0;
};

inline HeadingError heading_error(const head_pose::Reference& reference,
                                  const std::vector<motion::Rotation>& frames) {
    HeadingError result;
    for (const auto& frame : frames) {
        const auto yaw = head_pose::opentrack(reference, frame)[3];
        result.peak = std::max(result.peak, std::abs(yaw));
        result.squared += yaw * yaw;
    }
    return result;
}

inline std::variant<Fit, Failure> fit(const Samples& samples, const ValidationMotions& validation_motions) {
    std::array<motion::Rotation, phases.size() - 1> means{};
    for (std::size_t i = 0; i < means.size(); ++i) {
        const auto mean = steady_mean(samples[i]);
        if (!mean) return Failure::unstable;
        means[i] = *mean;
    }
    const auto up_nod = nod_axis(means[0], means[1], true);
    const auto down_nod = nod_axis(means[2], means[3], false);
    if (!up_nod || !down_nod || head_pose::dot(*up_nod, *down_nod) < std::cos(18 * std::numbers::pi / 180))
        return Failure::inconsistent;

    const auto& a = *up_nod;
    const auto& b = *down_nod;
    const auto up = head_pose::world_up(means[0]);
    const head_pose::Vector turn_right{-up[0], -up[1], -up[2]};
    const auto look_up = head_pose::unit(horizontal({a[0] + b[0], a[1] + b[1], a[2] + b[2]}, up));
    const auto axes = head_pose::calibrate(turn_right, look_up);
    Fit result{turn_right, look_up};
    for (std::size_t i = 0; i < validation_phases.size(); ++i) {
        const auto step = validation_phases[i];
        const auto& motion = validation_motions[i];
        if (motion.size() < 35) return Failure::unstable;
        const auto reference = head_pose::recenter(axes, means[step - 1]);
        const auto check = head_pose::opentrack(reference, means[step]);
        const bool upward = i == 0;
        const double amplitude = upward ? check[4] : -check[4];
        if (amplitude < 5 || amplitude > 28 || std::abs(check[5]) > 3)
            return Failure::verification;

        const auto training_step = 2*i + 1;
        const auto trained = head_pose::opentrack(head_pose::recenter(axes, means[training_step - 1]),
                                                 means[training_step]);
        const auto raw = heading_error(reference, motion);
        double peak = raw.peak;
        const double training_amplitude = upward ? trained[4] : -trained[4];
        const double gain = training_amplitude >= 8 && training_amplitude <= 40 && std::abs(trained[3]) <= 5
            ? trained[3] / trained[4] : 0;
        if (gain != 0 && std::abs(gain) <= head_pose::PitchYaw::maximum_gain) {
            auto corrected = reference;
            auto& correction = upward ? corrected.axes.pitch_yaw.up : corrected.axes.pitch_yaw.down;
            correction = gain;
            const double held_yaw = head_pose::opentrack(corrected, means[step])[3];
            const auto residual = heading_error(corrected, motion);
            // Only keep a correction that also helps on a separate movement.
            if (std::abs(held_yaw) + 0.25 <= std::abs(check[3]) &&
                residual.peak <= raw.peak && residual.squared < raw.squared) {
                (upward ? result.pitch_yaw.up : result.pitch_yaw.down) = gain;
                peak = residual.peak;
            }
        }
        if (peak > 5) return Failure::moving_yaw;
        result.peak_yaw = std::max(result.peak_yaw, peak);
        result.held_roll = std::max(result.held_roll, std::abs(check[5]));
    }
    return result;
}

inline std::variant<Fit, Failure> fit_quick(const std::vector<motion::Rotation>& neutral_samples,
                                            const std::vector<motion::Rotation>& up_samples,
                                            const std::vector<motion::Rotation>& down_samples) {
    const auto neutral_mean = steady_mean(neutral_samples, 25);
    const auto up_mean = steady_mean(up_samples, 25);
    const auto down_mean = steady_mean(down_samples, 25);
    if (!neutral_mean || !up_mean || !down_mean) return Failure::unstable;

    auto error = Failure::inconsistent;
    const auto up_nod = nod_axis(*neutral_mean, *up_mean, true, &error);
    const auto down_nod = nod_axis(*neutral_mean, *down_mean, false, &error);
    if (!up_nod || !down_nod || head_pose::dot(*up_nod, *down_nod) < std::cos(18 * std::numbers::pi / 180))
        return error;

    const auto& a = *up_nod;
    const auto& b = *down_nod;
    const auto up = head_pose::world_up(*neutral_mean);
    const head_pose::Vector turn_right{-up[0], -up[1], -up[2]};
    const auto look_up = head_pose::unit(horizontal({a[0] + b[0], a[1] + b[1], a[2] + b[2]}, up));
    const auto axes = head_pose::calibrate(turn_right, look_up);
    const auto reference = head_pose::recenter(axes, *neutral_mean);

    const auto up_pose = head_pose::opentrack(reference, *up_mean);
    const auto down_pose = head_pose::opentrack(reference, *down_mean);
    const double held_roll = std::max(std::abs(up_pose[5]), std::abs(down_pose[5]));
    const double peak_yaw = std::max(std::abs(up_pose[3]), std::abs(down_pose[3]));
    if (up_pose[4] < 8.0 || up_pose[4] > 42.0 || -down_pose[4] < 8.0 || -down_pose[4] > 42.0 || held_roll > 3.5)
        return Failure::verification;
    if (peak_yaw > 6.0) return Failure::moving_yaw;

    Fit result{turn_right, look_up};
    result.peak_yaw = peak_yaw;
    result.held_roll = held_roll;
    return result;
}

// Adaptive 4-step stability-triggered calibration (~6-10 s total):
// 0: Level (0.8 s) -> 1: Pitch up ~20° (0.7 s) -> 2: Pitch down ~20° (0.7 s) -> 3: Return level (0.5 s).
class QuickTracker {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr std::size_t total_steps = 4;
    static constexpr auto neutral_hold = 800ms;
    static constexpr auto nod_hold = 700ms;
    static constexpr auto center_hold = 500ms;
    static constexpr auto step_timeout = 12s;
    static constexpr double max_hold_jitter_deg = 2.5;
    static constexpr double min_nod_deg = 10.0;
    static constexpr double max_center_tilt_deg = 8.0;

    enum class Status { waiting, holding, finished };

    struct StepResult {
        Status status = Status::waiting;
        std::size_t step = 0;
        float progress = 0.0f;
        std::optional<std::variant<Fit, Failure>> outcome;
        Clock::time_point deadline{};
    };

    std::optional<motion::Rotation> neutral_mean() const { return neutral_mean_; }

    void start(Clock::time_point now) {
        step_ = 0;
        step_started_ = now;
        reset_hold();
        neutral_samples_.clear();
        up_samples_.clear();
        down_samples_.clear();
        center_samples_.clear();
        neutral_mean_.reset();
        up_dir_.reset();
    }

    StepResult update(const motion::Rotation& q, Clock::time_point now) {
        const auto deadline = step_started_ + step_timeout;
        if (now > deadline) {
            return {Status::finished, step_, 1.0f, Failure::unstable, deadline};
        }

        if (step_ == 0) {
            return collect_hold(q, now, neutral_hold, 25, neutral_samples_, [&]() -> std::optional<Failure> {
                neutral_mean_ = steady_mean(neutral_samples_, 25);
                if (!neutral_mean_) return Failure::unstable;
                step_ = 1;
                step_started_ = now;
                reset_hold();
                return std::nullopt;
            });
        }

        const auto change = head_pose::relative_rotation(*neutral_mean_, q);
        const auto plane = horizontal({change.x, change.y, change.z}, head_pose::world_up(*neutral_mean_));
        const double plane_len = std::sqrt(head_pose::dot(plane, plane));
        constexpr double degrees = 180.0 / std::numbers::pi;
        const double tilt_deg = 2.0 * std::atan2(plane_len, std::abs(change.w)) * degrees;
        // Judge excessive tilt on a steady hold, not on a transient overshoot.
        const bool tilted = tilt_deg >= min_nod_deg;

        if (step_ == 1) {
            if (!tilted) {
                reset_hold();
                up_samples_.clear();
                return {Status::waiting, step_, base_progress(), std::nullopt, step_started_ + step_timeout};
            }
            return collect_hold(q, now, nod_hold, 25, up_samples_, [&]() -> std::optional<Failure> {
                const auto up_mean = steady_mean(up_samples_, 25);
                if (!up_mean) return Failure::unstable;
                auto error = Failure::inconsistent;
                up_dir_ = nod_axis(*neutral_mean_, *up_mean, true, &error);
                if (!up_dir_) return error;
                step_ = 2;
                step_started_ = now;
                reset_hold();
                return std::nullopt;
            });
        }

        if (step_ == 2) {
            // Require pitch in the opposite direction of step 1 so we don't re-trigger while still looking up.
            const double sign = change.w >= 0 ? -1.0 : 1.0;
            const bool opposite_side = tilted && plane_len > 1e-6 &&
                head_pose::dot({sign * plane[0] / plane_len, sign * plane[1] / plane_len, sign * plane[2] / plane_len},
                               *up_dir_) > std::cos(45.0 * std::numbers::pi / 180.0);
            if (!opposite_side) {
                reset_hold();
                down_samples_.clear();
                return {Status::waiting, step_, base_progress(), std::nullopt, step_started_ + step_timeout};
            }
            return collect_hold(q, now, nod_hold, 25, down_samples_, [&]() -> std::optional<Failure> {
                step_ = 3;
                step_started_ = now;
                reset_hold();
                return std::nullopt;
            });
        }

        // Step 3: return near level gaze and hold briefly so calibration ends facing forward.
        if (tilt_deg > max_center_tilt_deg) {
            reset_hold();
            center_samples_.clear();
            return {Status::waiting, step_, base_progress(), std::nullopt, step_started_ + step_timeout};
        }
        return collect_hold(q, now, center_hold, 18, center_samples_, [&]() -> std::optional<Failure> {
            return std::nullopt;
        }, true);
    }

private:
    float base_progress() const {
        return static_cast<float>(step_) / static_cast<float>(total_steps);
    }

    void reset_hold() {
        hold_anchor_.reset();
    }

    template <typename OnComplete>
    StepResult collect_hold(const motion::Rotation& q, Clock::time_point now,
                            std::chrono::milliseconds target, std::size_t min_samples,
                            std::vector<motion::Rotation>& bucket,
                            OnComplete on_complete, bool finalize = false) {
        if (!hold_anchor_ || now - hold_last_ > 200ms ||
            motion::separation_deg(*hold_anchor_, q) > max_hold_jitter_deg) {
            hold_anchor_ = q;
            hold_since_ = now;
            bucket.clear();
        }
        hold_last_ = now;
        bucket.push_back(q);

        const auto held = now - hold_since_;
        const float frac = static_cast<float>(std::clamp(
            std::chrono::duration<double>(held) / std::chrono::duration<double>(target), 0.0, 1.0));
        if (held >= target && bucket.size() >= min_samples) {
            if (finalize) {
                return {Status::finished, step_, 1.0f,
                        fit_quick(neutral_samples_, up_samples_, down_samples_), step_started_ + step_timeout};
            }
            if (const auto err = on_complete()) {
                return {Status::finished, step_, 1.0f, *err, step_started_ + step_timeout};
            }
            return {Status::waiting, step_, base_progress(), std::nullopt, step_started_ + step_timeout};
        }
        return {Status::holding, step_, base_progress() + frac / static_cast<float>(total_steps),
                std::nullopt, step_started_ + step_timeout};
    }

    std::size_t step_ = 0;
    Clock::time_point step_started_{};
    std::optional<motion::Rotation> hold_anchor_;
    Clock::time_point hold_since_{};
    Clock::time_point hold_last_{};
    std::vector<motion::Rotation> neutral_samples_;
    std::vector<motion::Rotation> up_samples_;
    std::vector<motion::Rotation> down_samples_;
    std::vector<motion::Rotation> center_samples_;
    std::optional<motion::Rotation> neutral_mean_;
    std::optional<head_pose::Vector> up_dir_;
};
}  // namespace pitch_calibration
