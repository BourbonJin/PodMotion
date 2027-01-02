// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <windows.h>
#include <sddl.h>

#include <array>
#include <chrono>
#include <system_error>
#include <thread>

#include "aap_requests.hpp"
#include "radio_link.hpp"
#include "radio_pipe.hpp"

namespace radio {
inline DWORD open_error(Link::OpenResult result) {
    using Result = Link::OpenResult;
    switch (result) {
        case Result::retry: return ERROR_RETRY;
        case Result::busy: return ERROR_BUSY;
        case Result::unsupported: return ERROR_NOT_SUPPORTED;
        case Result::disconnected: return ERROR_DEVICE_NOT_CONNECTED;
        case Result::io_error: return ERROR_IO_DEVICE;
        case Result::timeout: return ERROR_SEM_TIMEOUT;
        case Result::ready: return ERROR_SUCCESS;
        case Result::refused: return ERROR_CONNECTION_REFUSED;
    }
    return ERROR_IO_DEVICE;
}

class Event {
public:
    explicit Event(bool manual_reset = true) : handle_(CreateEventW(nullptr, manual_reset ? TRUE : FALSE, FALSE, nullptr)) {
        if (!handle_) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Create relay event");
    }
    ~Event() { CloseHandle(handle_); }
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
    HANDLE get() const { return handle_; }
private:
    HANDLE handle_;
};

// Message framing shared with the desktop tracker. Only local, logged-in users
// can connect, and only allowlisted AAP sensor commands may be transmitted.
class AapPipe {
public:
    explicit AapPipe(Link& link) : link_(link), data_ready_(false), pipe_(make_pipe()) {
        try {
            link_.set_listener([this] { SetEvent(data_ready_.get()); });
            thread_ = std::jthread([this](std::stop_token stop) { serve(stop); });
        } catch (...) {
            link_.set_listener({});
            CloseHandle(pipe_);
            throw;
        }
    }

    ~AapPipe() {
        link_.set_listener({});
        thread_.request_stop();
        if (thread_.joinable()) thread_.join();
        CloseHandle(pipe_);
    }

    AapPipe(const AapPipe&) = delete;
    AapPipe& operator=(const AapPipe&) = delete;

private:
    class AsyncPipeRead {
    public:
        AsyncPipeRead(HANDLE pipe, HANDLE event) : pipe_(pipe), event_(event) {}
        ~AsyncPipeRead() { cancel(); }
        AsyncPipeRead(const AsyncPipeRead&) = delete;
        AsyncPipeRead& operator=(const AsyncPipeRead&) = delete;

        bool start(std::span<std::uint8_t> buffer) {
            immediate_bytes_ = 0;
            has_immediate_ = false;
            ResetEvent(event_);
            overlapped_ = {};
            overlapped_.hEvent = event_;
            if (ReadFile(pipe_, buffer.data(), static_cast<DWORD>(buffer.size()), &immediate_bytes_, &overlapped_)) {
                has_immediate_ = true;
                return true;
            }
            const auto error = GetLastError();
            if (error == ERROR_IO_PENDING) {
                pending_ = true;
                return true;
            }
            return false;
        }

        bool has_immediate() const { return has_immediate_; }

        bool finish(DWORD& bytes) {
            if (has_immediate_) {
                bytes = immediate_bytes_;
                has_immediate_ = false;
                return true;
            }
            if (!pending_) return false;
            const BOOL ok = GetOverlappedResult(pipe_, &overlapped_, &bytes, FALSE);
            if (!ok && GetLastError() == ERROR_IO_INCOMPLETE) {
                cancel();
                SetLastError(ERROR_IO_INCOMPLETE);
                return false;
            }
            pending_ = false;
            return ok != FALSE;
        }

        void cancel() noexcept {
            if (!pending_) return;
            CancelIoEx(pipe_, &overlapped_);
            DWORD ignored = 0;
            GetOverlappedResult(pipe_, &overlapped_, &ignored, TRUE);
            pending_ = false;
        }

    private:
        HANDLE pipe_;
        HANDLE event_;
        OVERLAPPED overlapped_{};
        DWORD immediate_bytes_ = 0;
        bool pending_ = false;
        bool has_immediate_ = false;
    };

    static HANDLE make_pipe() {
        const auto pipe_name = active_radio_pipe();
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)",
                                                                   SDDL_REVISION_1, &descriptor, nullptr))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                                    "Create local relay security descriptor");
        SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
        const auto pipe = CreateNamedPipeW(pipe_name.c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1, 8192, 8192, 0, &security);
        const auto error = GetLastError();
        LocalFree(descriptor);
        if (pipe == INVALID_HANDLE_VALUE)
            throw std::system_error(static_cast<int>(error), std::system_category(), "Create local AAP relay pipe");
        return pipe;
    }

    enum class Io { connect, read, write };

    bool pipe_io(Io op, HANDLE io_event, HANDLE cancelled, void* buffer, DWORD size, DWORD timeout, DWORD& actual) {
        ResetEvent(io_event);
        OVERLAPPED overlapped{};
        overlapped.hEvent = io_event;
        actual = 0;
        const BOOL done = op == Io::connect ? ConnectNamedPipe(pipe_, &overlapped) :
                          op == Io::read ? ReadFile(pipe_, buffer, size, &actual, &overlapped) :
                                           WriteFile(pipe_, buffer, size, &actual, &overlapped);
        if (done) return true;
        const auto error = GetLastError();
        if (op == Io::connect && error == ERROR_PIPE_CONNECTED) return true;
        if (error != ERROR_IO_PENDING) return false;

        HANDLE events[] = {io_event, cancelled};
        if (WaitForMultipleObjects(2, events, FALSE, timeout) == WAIT_OBJECT_0)
            return GetOverlappedResult(pipe_, &overlapped, &actual, FALSE) != FALSE;

        CancelIoEx(pipe_, &overlapped);
        const BOOL completed = GetOverlappedResult(pipe_, &overlapped, &actual, TRUE);
        if (WaitForSingleObject(cancelled, 0) == WAIT_OBJECT_0) return false;
        return completed != FALSE;
    }

    bool send(HANDLE cancelled, const Buffer& message, DWORD timeout = 1000) {
        DWORD sent = 0;
        return pipe_io(Io::write, write_event_.get(), cancelled, const_cast<std::uint8_t*>(message.data()),
                       static_cast<DWORD>(message.size()), timeout, sent) && sent == message.size();
    }

    static Buffer status_message(std::uint8_t kind, DWORD code) {
        Buffer result{kind};
        for (unsigned shift = 0; shift < 32; shift += 8) result.push_back(static_cast<std::uint8_t>(code >> shift));
        return result;
    }

    void serve_client(HANDLE cancelled, std::stop_token stop) {
        using Clock = std::chrono::steady_clock;
        using namespace std::chrono_literals;

        ResetEvent(data_ready_.get());
        DWORD count = 0;
        std::array<std::uint8_t, 2582> data{};
        if (!pipe_io(Io::read, read_event_.get(), cancelled, data.data(), static_cast<DWORD>(data.size()), 2000, count) ||
            count != 10 || data[0] != 'A' || data[1] != 'P' || data[8] || data[9])
            return;

        std::uint64_t address = 0;
        for (unsigned i = 0; i < 6; ++i) address |= std::uint64_t(data[2 + i]) << (i * 8);
        const DWORD error = address ? open_error(link_.open(address, stop)) : ERROR_INVALID_PARAMETER;
        if (error != ERROR_SUCCESS) {
            (void)send(cancelled, status_message(2, error));
            return;
        }
        struct CloseChannel {
            Link& link;
            ~CloseChannel() { link.close(); }
        } close{link_};
        if (!send(cancelled, status_message(2, error))) return;

        bool stream_configured = false;
        const auto config_deadline = Clock::now() + 5s;
        const auto budget_ms = [&]() -> DWORD {
            if (stop.stop_requested()) return 0;
            if (stream_configured) return 1000;
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(config_deadline - Clock::now());
            return static_cast<DWORD>(std::clamp(left, 0ms, 1000ms).count());
        };
        AsyncPipeRead reader(pipe_, read_event_.get());
        if (!reader.start(data)) return;

        const auto handle_client_packet = [&](DWORD bytes) {
            bool starts_stream = false;
            const auto request = Bytes(data).first(bytes);
            if (!bytes || !aap::allowed_request(request, &starts_stream) || !link_.transmit(request)) return false;
            if (starts_stream) stream_configured = true;
            return true;
        };

        constexpr unsigned quota = 8;
        while (budget_ms()) {
            for (unsigned n = 0; n < quota && reader.has_immediate(); ++n) {
                if (!budget_ms()) return;
                DWORD bytes = 0;
                if (!reader.finish(bytes) || !handle_client_packet(bytes) || !reader.start(data)) return;
            }
            for (unsigned n = 0; n < quota; ++n) {
                const auto timeout = budget_ms();
                if (!timeout) return;
                const auto packet = link_.receive();
                if (!packet) break;
                Buffer framed{0};
                framed.insert(framed.end(), packet->begin(), packet->end());
                if (!send(cancelled, framed, timeout)) return;
                if (n + 1 == quota) SetEvent(data_ready_.get());
            }
            if (!link_.ready()) {
                reader.cancel();
                const auto ended = status_message(1, link_.control_fault() ? ERROR_IO_DEVICE : ERROR_DEVICE_NOT_CONNECTED);
                (void)send(cancelled, ended);
                return;
            }
            if (reader.has_immediate()) continue;

            HANDLE waits[] = {read_event_.get(), data_ready_.get(), cancelled};
            const DWORD which = WaitForMultipleObjects(3, waits, FALSE, budget_ms());
            if (which == WAIT_OBJECT_0) {
                if (!budget_ms()) return;
                DWORD bytes = 0;
                if (!reader.finish(bytes) || !handle_client_packet(bytes) || !reader.start(data)) return;
            } else if (which != WAIT_OBJECT_0 + 1 && which != WAIT_TIMEOUT) {
                return;
            }
        }
    }

    void serve(std::stop_token stop) noexcept {
        try {
            const Event cancelled;
            const std::stop_callback interrupt(stop, [&] { SetEvent(cancelled.get()); });
            while (!stop.stop_requested()) {
                DWORD bytes = 0;
                if (!pipe_io(Io::connect, read_event_.get(), cancelled.get(), nullptr, 0, INFINITE, bytes)) {
                    DisconnectNamedPipe(pipe_);
                    if (WaitForSingleObject(cancelled.get(), 50) != WAIT_TIMEOUT) break;
                    continue;
                }
                try {
                    serve_client(cancelled.get(), stop);
                    // Let a legacy peer consume the final status and close. A
                    // synchronous flush could wait forever on an unread pipe.
                    if (!stop.stop_requested()) {
                        std::uint8_t tail{};
                        (void)pipe_io(Io::read, read_event_.get(), cancelled.get(), &tail, 1, 250, bytes);
                    }
                } catch (const std::exception&) {
                    OutputDebugStringW(L"PodMotion: AAP client session failed\n");
                }
                DisconnectNamedPipe(pipe_);
            }
        } catch (const std::exception&) {
            DisconnectNamedPipe(pipe_);
        }
    }

    Link& link_;
    Event data_ready_;
    Event read_event_;
    Event write_event_;
    HANDLE pipe_;
    std::jthread thread_;
};
}  // namespace radio
