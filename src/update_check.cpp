// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>

#include "update_check.hpp"

#include <string>

namespace update_check {
namespace {

class WinHttpHandle {
public:
    explicit WinHttpHandle(HINTERNET handle = nullptr) noexcept : handle_(handle) {}
    ~WinHttpHandle() { reset(); }
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;

    HINTERNET get() const noexcept { return handle_; }
    explicit operator bool() const noexcept { return handle_ != nullptr; }

    void reset(HINTERNET next = nullptr) noexcept {
        if (handle_) WinHttpCloseHandle(handle_);
        handle_ = next;
    }

    HINTERNET release() noexcept {
        HINTERNET old = handle_;
        handle_ = nullptr;
        return old;
    }

private:
    HINTERNET handle_{nullptr};
};

}  // namespace

void CancelToken::cancel() noexcept {
    cancelled_.store(true, std::memory_order_release);
    HINTERNET handle = nullptr;
    {
        const std::lock_guard lock(mutex_);
        handle = static_cast<HINTERNET>(active_session_);
        active_session_ = nullptr;
    }
    if (handle) WinHttpCloseHandle(handle);
}

void CancelToken::attach_session(void* handle) noexcept {
    bool close_now = false;
    {
        const std::lock_guard lock(mutex_);
        if (cancelled_.load(std::memory_order_acquire)) {
            close_now = true;
        } else {
            active_session_ = handle;
        }
    }
    if (close_now && handle) WinHttpCloseHandle(static_cast<HINTERNET>(handle));
}

void CancelToken::detach_session(void* handle) noexcept {
    bool own_close = false;
    {
        const std::lock_guard lock(mutex_);
        if (active_session_ == handle) {
            active_session_ = nullptr;
            own_close = true;
        }
    }
    if (own_close && handle) WinHttpCloseHandle(static_cast<HINTERNET>(handle));
}

Result query_latest_release(std::string_view current_version, CancelToken& cancel) {
    Result out{};
    if (cancel.cancelled()) return out;

    std::wstring user_agent = L"PodMotion/";
    user_agent += widen_ascii_tag(current_version);

    HINTERNET raw_session = WinHttpOpen(user_agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!raw_session) {
        raw_session = WinHttpOpen(user_agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    if (!raw_session) return out;

    cancel.attach_session(raw_session);
    struct SessionGuard {
        CancelToken& token;
        HINTERNET handle;
        ~SessionGuard() { token.detach_session(handle); }
    } session_guard{cancel, raw_session};

    if (cancel.cancelled()) return out;

    WinHttpSetTimeouts(raw_session, 3500, 3500, 3500, 4000);
    DWORD secure_protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(raw_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &secure_protocols, sizeof(secure_protocols))) {
        secure_protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(raw_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &secure_protocols, sizeof(secure_protocols));
    }

    WinHttpHandle connect(WinHttpConnect(raw_session, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect || cancel.cancelled()) return out;

    WinHttpHandle request(WinHttpOpenRequest(connect.get(), L"GET",
                                             L"/repos/BourbonJin/PodMotion/releases/latest",
                                             nullptr, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request || cancel.cancelled()) return out;

    constexpr wchar_t headers[] = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
    if (!WinHttpSendRequest(request.get(), headers, static_cast<DWORD>(-1),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        return out;
    }
    if (!WinHttpReceiveResponse(request.get(), nullptr) || cancel.cancelled()) return out;

    DWORD status_code = 0;
    DWORD status_size = sizeof(status_code);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &status_size, WINHTTP_NO_HEADER_INDEX) ||
        status_code != 200) {
        return out;
    }

    constexpr std::size_t max_body_bytes = 65536;
    std::string body;
    body.reserve(4096);
    while (!cancel.cancelled() && body.size() < max_body_bytes) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &available)) return out;
        if (available == 0) break;
        const std::size_t remaining = max_body_bytes - body.size();
        const DWORD to_read = static_cast<DWORD>(available > remaining ? remaining : available);
        const std::size_t old_size = body.size();
        body.resize(old_size + to_read);
        DWORD read = 0;
        if (!WinHttpReadData(request.get(), body.data() + old_size, to_read, &read)) return out;
        body.resize(old_size + read);
        if (read == 0) break;
    }
    if (cancel.cancelled()) return out;

    const auto tag = extract_release_tag(body);
    if (!tag || !parse_semver(*tag)) return out;

    out.latest_tag = *tag;
    out.release_url = canonical_release_url(*tag);
    out.status = is_newer_version(current_version, *tag) ? Status::update_available : Status::up_to_date;
    return out;
}

}  // namespace update_check
