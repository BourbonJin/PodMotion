// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace update_check {

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;

    constexpr bool operator==(const SemVer&) const = default;
    constexpr bool operator<(const SemVer& other) const noexcept {
        if (major != other.major) return major < other.major;
        if (minor != other.minor) return minor < other.minor;
        return patch < other.patch;
    }
    constexpr bool operator>(const SemVer& other) const noexcept { return other < *this; }
};

enum class Status : std::uint8_t {
    idle = 0,
    checking,
    up_to_date,
    update_available,
    failed,
};

struct Result {
    Status status = Status::failed;
    std::string latest_tag;
    std::wstring release_url;
};

constexpr std::optional<SemVer> parse_semver(std::string_view text) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n')) {
        text.remove_suffix(1);
    }
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) text.remove_prefix(1);
    if (text.empty()) return std::nullopt;

    int parts[3]{0, 0, 0};
    int part = 0;
    bool has_digit = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];
        if (ch >= '0' && ch <= '9') {
            if (parts[part] > 99999) return std::nullopt;
            parts[part] = parts[part] * 10 + (ch - '0');
            has_digit = true;
        } else if (ch == '.') {
            if (!has_digit || part >= 2) return std::nullopt;
            ++part;
            has_digit = false;
        } else if (ch == '-' || ch == '+') {
            // Optional semver pre-release or build metadata suffix (e.g. "0.3.5-rc1").
            if (!has_digit) return std::nullopt;
            break;
        } else {
            return std::nullopt;
        }
    }
    if (!has_digit || part < 1) return std::nullopt;
    return SemVer{parts[0], parts[1], parts[2]};
}

constexpr bool is_newer_version(std::string_view current, std::string_view latest) noexcept {
    const auto cur = parse_semver(current);
    const auto lat = parse_semver(latest);
    if (!cur || !lat) return false;
    return *lat > *cur;
}

inline std::optional<std::string> extract_release_tag(std::string_view json) {
    // Parse top-level JSON string value for key "tag_name" without allocating a full DOM.
    // Ignores keys inside nested objects/arrays and caps scan length for safety.
    if (json.size() > 65536) json = json.substr(0, 65536);

    int depth = 0;
    bool in_string = false;
    bool escaped = false;
    for (std::size_t i = 0; i < json.size(); ++i) {
        const char c = json[i];
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_string = false;
            }
            continue;
        }
        if (c == '{' || c == '[') {
            ++depth;
            continue;
        }
        if (c == '}' || c == ']') {
            --depth;
            continue;
        }
        if (c != '"') continue;

        if (depth == 1) {
            // Read quoted key at top-level object.
            const std::size_t key_start = i + 1;
            std::size_t j = key_start;
            while (j < json.size()) {
                if (json[j] == '\\' && j + 1 < json.size()) {
                    j += 2;
                    continue;
                }
                if (json[j] == '"') break;
                ++j;
            }
            if (j >= json.size()) return std::nullopt;
            const std::string_view key = json.substr(key_start, j - key_start);
            i = j;
            if (key != "tag_name") continue;

            std::size_t k = j + 1;
            while (k < json.size() && (json[k] == ' ' || json[k] == '\t' || json[k] == '\r' || json[k] == '\n')) ++k;
            if (k >= json.size() || json[k] != ':') continue;
            ++k;
            while (k < json.size() && (json[k] == ' ' || json[k] == '\t' || json[k] == '\r' || json[k] == '\n')) ++k;
            if (k >= json.size() || json[k] != '"') return std::nullopt;

            std::string tag;
            tag.reserve(16);
            ++k;
            while (k < json.size() && json[k] != '"') {
                if (json[k] == '\\' || tag.size() >= 32) return std::nullopt;
                tag.push_back(json[k]);
                ++k;
            }
            if (k >= json.size() || tag.empty()) return std::nullopt;
            return tag;
        } else {
            in_string = true;
        }
    }
    return std::nullopt;
}

inline std::wstring canonical_release_url(std::string_view tag) {
    constexpr std::wstring_view fallback = L"https://github.com/BourbonJin/PodMotion/releases/latest";
    if (!parse_semver(tag)) return std::wstring(fallback);
    for (const char ch : tag) {
        const bool ok = (ch >= '0' && ch <= '9') || ch == '.' || ch == 'v' || ch == 'V';
        if (!ok) return std::wstring(fallback);
    }
    std::wstring url = L"https://github.com/BourbonJin/PodMotion/releases/tag/";
    for (const char ch : tag) url.push_back(static_cast<wchar_t>(ch));
    return url;
}

inline std::wstring widen_ascii_tag(std::string_view tag) {
    std::wstring out;
    out.reserve(tag.size());
    for (const char ch : tag) {
        if (ch >= 0x20 && ch <= 0x7e) out.push_back(static_cast<wchar_t>(ch));
    }
    return out;
}

class CancelToken {
public:
    void cancel() noexcept;
    bool cancelled() const noexcept { return cancelled_.load(std::memory_order_acquire); }
    void attach_session(void* handle) noexcept;
    void detach_session(void* handle) noexcept;

private:
    std::atomic_bool cancelled_{false};
    std::mutex mutex_;
    void* active_session_{nullptr};
};

// Performs a single on-demand HTTPS GET to GitHub Releases API (respecting system proxy).
// Never downloads or executes binaries; only compares semantic versions and returns a pinned release URL.
Result query_latest_release(std::string_view current_version, CancelToken& cancel);

}  // namespace update_check
