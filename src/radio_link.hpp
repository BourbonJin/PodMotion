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

    bool control_fault() const {
        const std::lock_guard lock(mutex_);
        return mux_.control_fault();
    }

    bool active() const {
        const std::lock_guard lock(mutex_);
        return mux_.active();
    }

    void fail_control() {
        const std::lock_guard lock(mutex_);
        mux_.fail_control();
        signal();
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
            if (mux_.control_fault()) signal();
            if (status == -11) return OpenResult::retry;
            if (status == -16) return OpenResult::busy;
            if (status == -95) return OpenResult::unsupported;
            if (status == -107) return OpenResult::disconnected;
            return OpenResult::io_error;
        }
        signal();
        if (!changed_.wait_for(lock, stop, 6s, [&] { return mux_.control_fault() || mux_.ready() || !mux_.active(); })) {
            mux_.close();
            signal();
            return OpenResult::timeout;
        }
        if (mux_.control_fault()) return OpenResult::io_error;
        return mux_.ready() ? OpenResult::ready : OpenResult::refused;
    }

    void close(HciMux::Clock::time_point deadline = HciMux::Clock::now() + std::chrono::seconds(6)) {
        const std::lock_guard lock(mutex_);
        mux_.close(deadline);
        signal();
    }

    void reset() {
        const std::lock_guard lock(mutex_);
        ++generation_;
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
        if (is_hci_reset(packet)) ++generation_;
        mux_.windows_command(packet);
        signal();
    }

    bool windows_acl(Bytes packet) {
        const std::lock_guard lock(mutex_);
        if (!mux_.windows_acl(packet)) return false;
        signal();
        return true;
    }

    // Hold the physical writer through submission, but never while waiting
    // for AAP credits. Recheck ownership after reacquiring in writer -> Link order.
    bool acquire_windows_acl(Bytes frames, std::unique_lock<std::mutex>& writer, std::stop_token stop) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(6);
        std::unique_lock lock(mutex_);
        const auto generation = generation_;
        while (!stop.stop_requested() && generation == generation_ && !mux_.control_fault()) {
            if (observe_windows_acl_transfer(mux_, frames)) {
                signal();
                return true;
            }
            writer.unlock();
            if (!changed_.wait_until(lock, stop, deadline, [&] {
                    return generation != generation_ || mux_.control_fault() || !mux_.windows_blocked(frames);
                })) {
                if (!stop.stop_requested()) {
                    mux_.fail_control();
                    signal();
                }
                return false;
            }
            lock.unlock();
            writer.lock();
            lock.lock();
        }
        return false;
    }

    std::optional<Buffer> controller_event(Bytes packet) {
        const std::lock_guard lock(mutex_);
        if (packet.size() == 6 && packet[0] == 5 && packet[1] == 4 && !packet[2] &&
            little16(packet, 3) == mux_.private_handle()) ++generation_;
        auto result = mux_.controller_event(packet);
        signal();
        return result;
    }

    Buffer controller_bulk(Bytes data, std::size_t capacity) {
        const std::lock_guard lock(mutex_);
        auto result = mux_.controller_bulk(data, capacity);
        signal();
        return result;
    }

    std::optional<Buffer> drain_bulk(std::size_t capacity) {
        const std::lock_guard lock(mutex_);
        return mux_.drain_bulk(capacity);
    }

    std::optional<Buffer> controller_acl(Bytes packet) {
        const std::lock_guard lock(mutex_);
        auto result = mux_.controller_acl(packet);
        signal();
        return result;
    }

    std::optional<Buffer> next_to_controller() {
        const std::lock_guard lock(mutex_);
        auto packet = mux_.next_to_controller();
        if (packet) changed_.notify_all();
        return packet;
    }

    std::uint64_t revision() const {
        const std::lock_guard lock(mutex_);
        return revision_;
    }

    void wait_change(std::uint64_t revision, std::stop_token stop) {
        std::unique_lock lock(mutex_);
        const auto changed = [&] { return revision != revision_ || mux_.control_fault(); };
        if (const auto deadline = mux_.close_deadline()) {
            changed_.wait_until(lock, stop, *deadline, changed);
            if (mux_.control_fault()) {
                mux_.fail_control();
                signal();
            }
        } else {
            changed_.wait(lock, stop, changed);
        }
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
    std::uint64_t generation_ = 0;
    std::function<void()> listener_;
    HciMux mux_;
};
}  // namespace radio
