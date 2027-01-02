// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <optional>
#include <string>

#include "client_i18n.hpp"
#include "pitch_calibration.hpp"

namespace calibration {
using Clock = std::chrono::steady_clock;

enum class Command { none, start, cancel };

struct Notice {
    std::wstring title;
    std::wstring detail;
    Clock::time_point started_at{};
    Clock::time_point until{};
    std::size_t step_index = 0;
    std::size_t total_steps = 0;
    float progress = 0.0f;
    bool holding = false;
    bool running = false;
};

inline bool save_fit(const std::filesystem::path& data_dir, const pitch_calibration::Fit& fit, HANDLE stop) {
    std::error_code ec;
    std::filesystem::create_directories(data_dir, ec);
    const auto target = data_dir / L"sensor-axes.txt";
    auto temp = target;
    temp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream file(temp, std::ios::trunc);
    file << std::fixed << std::setprecision(9);
    for (const auto& axis : {fit.turn_right, fit.look_up})
        file << axis[0] << ' ' << axis[1] << ' ' << axis[2] << '\n';
    if (fit.pitch_yaw.up != 0 || fit.pitch_yaw.down != 0)
        file << fit.pitch_yaw.up << ' ' << fit.pitch_yaw.down << '\n';
    file.close();
    if (file && WaitForSingleObject(stop, 0) == WAIT_TIMEOUT &&
        MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}

class Session {
public:
    using Publisher = std::function<void(Notice)>;

    Session(std::filesystem::path data_dir, HANDLE stop_event, std::atomic<Command>& command,
            const std::atomic<bool>& english, Publisher publish)
        : data_dir_(std::move(data_dir)),
          stop_event_(stop_event),
          command_(command),
          english_(english),
          publish_(std::move(publish)) {}

    std::optional<motion::Rotation> locked_neutral() const {
        return started_ ? tracker_.neutral_mean() : std::nullopt;
    }

    void interrupt() {
        using namespace std::chrono_literals;
        const bool en = english_.load(std::memory_order_relaxed);
        const auto pending = command_.exchange(Command::none);
        if (started_ || pending == Command::start) {
            publish_({en ? L"Calibration Interrupted" : L"校准中断",
                      en ? L"Sensor stream disconnected. Resume sampling and calibrate again."
                         : L"姿态流已断开，请恢复采样后重新校准。",
                      {}, Clock::now() + 12s, 0, 0, 0.0f, false, false});
        }
        started_.reset();
    }

    bool on_sample(const motion::Rotation& q, Clock::time_point now, head_pose::Axes& axes) {
        using namespace std::chrono_literals;
        const bool en = english_.load(std::memory_order_relaxed);
        const auto cmd = command_.exchange(Command::none);
        if (cmd == Command::cancel) {
            started_.reset();
            publish_({en ? L"Calibration Cancelled" : L"校准已取消",
                      en ? L"Look straight ahead; live pose output will resume automatically."
                         : L"请平视前方，姿态输出将自动恢复。",
                      {}, now + 4s, 0, 0, 0.0f, false, false});
            return false;
        }
        if (cmd == Command::start) {
            started_ = now;
            tracker_.start(now);
            phase_ = pitch_calibration::QuickTracker::total_steps;
            last_holding_ = false;
            last_en_ = en;
            last_publish_ = {};
        }
        if (!started_) return false;

        const auto step_res = tracker_.update(q, now);
        if (step_res.status == pitch_calibration::QuickTracker::Status::finished) {
            started_.reset();
            finish(*step_res.outcome, axes, now, en);
            return false;
        }

        const bool holding = step_res.status == pitch_calibration::QuickTracker::Status::holding;
        if (step_res.step != phase_ || en != last_en_ || holding != last_holding_ ||
            now - last_publish_ >= 100ms) {
            constexpr const wchar_t* prompts_zh[] = {
                L"坐正平视前方，保持不动约 1 秒。",
                L"缓慢抬头约 20°，停稳片刻。",
                L"缓慢低头约 20°，停稳片刻。",
                L"回到平视位置，停稳完成校准。",
            };
            constexpr const wchar_t* prompts_en[] = {
                L"Sit upright, look straight ahead, and hold ~1s.",
                L"Pitch up ~20° and hold briefly.",
                L"Pitch down ~20° and hold briefly.",
                L"Return to level gaze and hold to finish.",
            };
            static_assert(std::size(prompts_zh) == pitch_calibration::QuickTracker::total_steps);
            static_assert(std::size(prompts_en) == pitch_calibration::QuickTracker::total_steps);
            phase_ = step_res.step;
            last_holding_ = holding;
            last_en_ = en;
            last_publish_ = now;
            const std::wstring prefix = en ? L"Quick Calibration · " : L"俯仰校准 · ";
            publish_({prefix + std::to_wstring(phase_ + 1) + L"/" +
                          std::to_wstring(pitch_calibration::QuickTracker::total_steps),
                      en ? prompts_en[phase_] : prompts_zh[phase_],
                      *started_, step_res.deadline, phase_,
                      pitch_calibration::QuickTracker::total_steps, step_res.progress, holding, true});
        }
        return true;
    }

private:
    void finish(const std::variant<pitch_calibration::Fit, pitch_calibration::Failure>& result,
                head_pose::Axes& axes, Clock::time_point now, bool en) {
        using namespace std::chrono_literals;
        const auto until = now + 12s;
        if (const auto* error = std::get_if<pitch_calibration::Failure>(&result)) {
            const wchar_t* detail = nullptr;
            if (*error == pitch_calibration::Failure::excessive_nod) {
                detail = client_i18n::excessive_nod(en);
            } else if (en) {
                detail = *error == pitch_calibration::Failure::unstable
                    ? L"Could not detect a steady hold in time. Hold still briefly at each step and retry."
                    : *error == pitch_calibration::Failure::inconsistent
                    ? L"Upward and downward pitch axes did not align. Face forward and nod straight up and down."
                    : *error == pitch_calibration::Failure::moving_yaw
                    ? L"Yaw shifted beyond 6° during nods. Ensure AirPods fit snugly and nod straight ahead."
                    : L"Nod angle or roll exceeded tolerance. Face forward, nod ~20° up/down, and retry.";
            } else {
                detail = *error == pitch_calibration::Failure::unstable
                    ? L"未在超时前检测到停稳姿态。请在每步停稳片刻后再试。"
                    : *error == pitch_calibration::Failure::inconsistent
                    ? L"抬头和低头的动作方向不一致。请正对前方，沿同一平面抬头和低头。"
                    : *error == pitch_calibration::Failure::moving_yaw
                    ? L"动作过程中偏航超过 6°。请确认耳机戴稳，正对前方再试。"
                    : L"点头幅度或侧倾超出容差。请正对前方抬头/低头约 20° 再试。";
            }
            publish_({en ? L"Calibration Incomplete" : L"校准未通过", detail, {}, until, 0, 0, 0.0f, false, false});
            return;
        }
        const auto& fit = std::get<pitch_calibration::Fit>(result);
        if (!save_fit(data_dir_, fit, stop_event_)) {
            publish_({en ? L"Could Not Save Calibration" : L"校准保存失败",
                      en ? L"Check write permissions on your user config folder and retry."
                         : L"请检查用户配置目录是否可写，再试一次。",
                      {}, until, 0, 0, 0.0f, false, false});
            return;
        }
        axes = head_pose::calibrate(fit.turn_right, fit.look_up);
        axes.pitch_yaw = fit.pitch_yaw;
        wchar_t detail[160]{};
        if (en) {
            std::swprintf(detail, std::size(detail),
                          L"Peak yaw %.1f°, held roll %.1f°. Sensor axis calibration saved.",
                          fit.peak_yaw, fit.held_roll);
        } else {
            std::swprintf(detail, std::size(detail),
                          L"偏航峰值 %.1f°，停稳侧倾 %.1f°。传感器轴校准已保存。",
                          fit.peak_yaw, fit.held_roll);
        }
        publish_({en ? L"Calibration Complete" : L"俯仰轴校准完成", detail, {}, until,
                  pitch_calibration::QuickTracker::total_steps,
                  pitch_calibration::QuickTracker::total_steps, 1.0f, false, false});
    }

    std::filesystem::path data_dir_;
    HANDLE stop_event_;
    std::atomic<Command>& command_;
    const std::atomic<bool>& english_;
    Publisher publish_;
    std::optional<Clock::time_point> started_;
    pitch_calibration::QuickTracker tracker_;
    std::size_t phase_ = 0;
    bool last_holding_ = false;
    bool last_en_ = false;
    Clock::time_point last_publish_{};
};
}  // namespace calibration
