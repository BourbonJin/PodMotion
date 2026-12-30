// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>

#include "radio_hci.hpp"

namespace radio {
class Link {
public:
    enum class OpenResult { ready, retry, busy, unsupported, disconnected, io_error, timeout, refused };

    bool ready() const {
        const std::lock_guard lock(mutex_);
        return mux_.ready();
    }

    void set_listener(std::function<void()> listener) {
        const std::lock_guard lock(mutex_);
        listener_ = std::move(listener);
    }

    OpenResult open(std::uint64_t address, std::stop_token stop) {
        using namespace std::chrono_literals;
        std::unique_lock lock(mutex_);
        const auto status = mux_.open(address);
        if (status) {
            if (status == -11) return OpenResult::retry;
            if (status == -16) return OpenResult::busy;
            if (status == -95) return OpenResult::unsupported;
            if (status == -107) return OpenResult::disconnected;
            return OpenResult::io_error;
        }
        signal();
        if (!changed_.wait_for(lock, stop, 6s, [&] { return mux_.ready() || !mux_.active(); })) {
            mux_.close();
            signal();
            return OpenResult::timeout;
        }
        return mux_.ready() ? OpenResult::ready : OpenResult::refused;
    }

    void close() {
        const std::lock_guard lock(mutex_);
        mux_.close();
        signal();
    }

    void reset() {
        const std::lock_guard lock(mutex_);
        mux_ = HciMux{};
        signal();
    }

    bool transmit(Bytes packet) {
        const std::lock_guard lock(mutex_);
        try {
            if (!mux_.transmit(packet)) return false;
        } catch (const std::invalid_argument&) { return false; }
        signal();
        return true;
    }

    std::optional<Buffer> receive() {
        const std::lock_guard lock(mutex_);
        return mux_.receive();
    }

    void windows_command(Bytes packet) {
        const std::lock_guard lock(mutex_);
        mux_.windows_command(packet);
        signal();
    }

    void windows_acl(Bytes packet) {
        const std::lock_guard lock(mutex_);
        mux_.windows_acl(packet);
        signal();
    }

    std::optional<Buffer> controller_event(Bytes packet) {
        const std::lock_guard lock(mutex_);
        auto result = mux_.controller_event(packet);
        signal();
        return result;
    }

    std::optional<Buffer> controller_acl(Bytes packet) {
        const std::lock_guard lock(mutex_);
        auto result = mux_.controller_acl(packet);
        signal();
        return result;
    }

    std::optional<Buffer> next_to_controller() {
        const std::lock_guard lock(mutex_);
        return mux_.next_to_controller();
    }

    std::uint64_t revision() const {
        const std::lock_guard lock(mutex_);
        return revision_;
    }

    void wait_change(std::uint64_t revision, std::stop_token stop) {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, stop, [&] { return revision != revision_; });
    }

private:
    void signal() {
        ++revision_;
        changed_.notify_all();
        if (listener_) listener_();
    }

    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    std::uint64_t revision_ = 0;
    std::function<void()> listener_;
    HciMux mux_;
};
}  // namespace radio
