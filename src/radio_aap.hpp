// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
#include <deque>
#include <unordered_map>
#include <unordered_set>

#include "usbip.hpp"

namespace radio {
using usbip::Buffer;
using usbip::Bytes;
using usbip::little16;

inline constexpr std::uint16_t signaling_cid = 1, aap_psm = 0x1001, preferred_mtu = 2582;

inline void add_le16(Buffer& data, std::uint16_t value) {
    data.push_back(static_cast<std::uint8_t>(value));
    data.push_back(static_cast<std::uint8_t>(value >> 8));
}

inline Buffer l2cap(std::uint16_t cid, Bytes body) {
    if (body.size() > 65535) throw std::length_error("L2CAP payload exceeds one PDU");
    Buffer pdu;
    add_le16(pdu, static_cast<std::uint16_t>(body.size()));
    add_le16(pdu, cid);
    pdu.insert(pdu.end(), body.begin(), body.end());
    return pdu;
}

inline Buffer signal(std::uint8_t code, std::uint8_t id, Bytes parameters) {
    if (!id || parameters.size() > 65531) throw std::invalid_argument("Invalid L2CAP signaling command");
    Buffer data{code, id};
    add_le16(data, static_cast<std::uint16_t>(parameters.size()));
    data.insert(data.end(), parameters.begin(), parameters.end());
    return l2cap(signaling_cid, data);
}

struct AclPacket {
    std::uint16_t handle;
    bool first;
    Bytes body;
};

inline std::optional<AclPacket> parse_acl(Bytes data) {
    if (data.size() < 4 || little16(data, 2) != data.size() - 4) return std::nullopt;
    const auto flags = little16(data, 0);
    const auto boundary = (flags >> 12) & 3;
    const auto handle = static_cast<std::uint16_t>(flags & 0x0fff);
    if (flags & 0xc000 || boundary == 3 || handle > 0x0eff) return std::nullopt;
    return AclPacket{handle, boundary != 1, data.subspan(4)};
}

inline std::vector<Buffer> fragment(std::uint16_t handle, Bytes pdu, std::uint16_t controller_mtu) {
    if (handle > 0x0eff || controller_mtu < 4 || pdu.size() < 4 || little16(pdu, 0) != pdu.size() - 4)
        throw std::invalid_argument("Invalid outbound ACL PDU");
    std::vector<Buffer> fragments;
    for (bool first = true; !pdu.empty(); first = false) {
        const auto part = pdu.first(std::min<std::size_t>(controller_mtu, pdu.size()));
        Buffer packet;
        add_le16(packet, first ? handle : static_cast<std::uint16_t>(handle | 0x1000));
        add_le16(packet, static_cast<std::uint16_t>(part.size()));
        packet.insert(packet.end(), part.begin(), part.end());
        fragments.push_back(std::move(packet));
        pdu = pdu.subspan(part.size());
    }
    return fragments;
}

class Reassembly {
public:
    std::optional<Buffer> append(const AclPacket& packet) {
        if (packet.first) {
            fragments_.erase(packet.handle);
            if (packet.body.size() < 4) return std::nullopt;
            fragments_.emplace(packet.handle,
                Assembly{std::size_t(little16(packet.body, 0)) + 4, {}});
        }
        const auto entry = fragments_.find(packet.handle);
        if (entry == fragments_.end()) return std::nullopt;
        auto& a = entry->second;
        if (packet.body.size() > a.length - a.bytes.size()) {
            fragments_.erase(entry);
            return std::nullopt;
        }
        a.bytes.insert(a.bytes.end(), packet.body.begin(), packet.body.end());
        if (a.bytes.size() != a.length) return std::nullopt;
        auto pdu = std::move(a.bytes);
        fragments_.erase(entry);
        return pdu;
    }

    void forget(std::uint16_t handle) { fragments_.erase(handle); }
private:
    struct Assembly { std::size_t length; Buffer bytes; };
    std::unordered_map<std::uint16_t, Assembly> fragments_;
};

// Each HCI completion applies to the oldest transmitted packet on its handle.
// Report only Windows' completions to its stack; AAP has its own reserved budget.
class Credits {
public:
    explicit Credits(std::size_t reserve) : reserve_(reserve) {}
    void set_reserve(std::size_t reserve) { reserve_ = reserve; }

    bool reserve_aap(std::uint16_t handle) {
        if (in_flight_ >= reserve_) return false;
        pending_[handle].push_back(true);
        ++in_flight_;
        return true;
    }

    void sent_by_windows(std::uint16_t handle) { pending_[handle].push_back(false); }

    std::uint16_t complete(std::uint16_t handle, std::uint16_t count) {
        const auto entry = pending_.find(handle);
        if (entry == pending_.end()) return count;
        auto& queue = entry->second;
        auto windows = count;
        for (std::uint16_t i = 0; i < count && !queue.empty(); ++i) {
            if (queue.front()) { --windows; --in_flight_; }
            queue.pop_front();
        }
        if (queue.empty()) pending_.erase(entry);
        return windows;
    }

    void disconnect(std::uint16_t handle) {
        const auto entry = pending_.find(handle);
        if (entry == pending_.end()) return;
        in_flight_ -= static_cast<std::size_t>(std::count(entry->second.begin(), entry->second.end(), true));
        pending_.erase(entry);
    }
private:
    std::size_t reserve_, in_flight_ = 0;
    std::unordered_map<std::uint16_t, std::deque<bool>> pending_;
};

struct SignalResult {
    bool claimed = false;
    Buffer response;
};

class AapChannel {
public:
    Buffer open(std::uint16_t available_cid, std::uint8_t connect_id, std::uint8_t config_id) {
        if (local_ || available_cid < 0x0040 || !connect_id || !config_id || connect_id == config_id)
            throw std::invalid_argument("Invalid AAP channel allocation");
        local_ = available_cid;
        connect_id_ = connect_id;
        config_id_ = config_id;
        Buffer parameters;
        add_le16(parameters, aap_psm);
        add_le16(parameters, local_);
        return signal(0x02, connect_id_, parameters);
    }

    bool ready() const { return local_ && remote_ && !closing() && inbound_ready_ && outbound_ready_; }
    bool active() const { return local_ != 0; }
    bool closing() const { return close_id_ != 0; }
    bool owns_cid(std::uint16_t cid) const { return local_ && local_ == cid; }

    Buffer close(std::uint8_t id) {
        if (!remote_) { clear(); return {}; }
        if (close_id_) return {};
        close_id_ = id;
        inbound_ready_ = outbound_ready_ = false;
        Buffer parameters;
        add_le16(parameters, remote_);
        add_le16(parameters, local_);
        return signal(0x06, id, parameters);
    }

    Buffer transmit(Bytes packet) const {
        if (!ready() || packet.size() > remote_mtu_) throw std::invalid_argument("AAP SDU exceeds the configured channel");
        return l2cap(remote_, packet);
    }

    SignalResult receive_signal(Bytes command) {
        if (!local_ || command.size() < 4 || !command[1] || little16(command, 2) != command.size() - 4) return {};
        const auto id = command[1];
        const auto body = command.subspan(4);
        switch (command[0]) {
            case 0x03:
                if (remote_ || id != connect_id_ || body.size() != 8 || little16(body, 2) != local_) return {};
                return opened(body);
            case 0x04:
                if (!remote_ || body.size() < 4 || little16(body, 0) != local_) return {};
                return configure_peer(id, body);
            case 0x05:
                if (!remote_ || id != config_id_ || body.size() < 6 || little16(body, 0) != local_) return {};
                if (!little16(body, 2) && !little16(body, 4)) inbound_ready_ = true;
                return {true, {}};
            case 0x06:
                if (!remote_ || body.size() != 4 || little16(body, 0) != local_ || little16(body, 2) != remote_) return {};
                clear();
                return {true, signal(0x07, id, body)};
            case 0x07:
                if (!remote_ || id != close_id_ || body.size() != 4 || little16(body, 0) != remote_ || little16(body, 2) != local_) return {};
                clear();
                return {true, {}};
            default:
                return {};
        }
    }

    void clear() {
        local_ = remote_ = 0;
        remote_mtu_ = 672;
        close_id_ = 0;
        inbound_ready_ = outbound_ready_ = false;
    }
private:
    SignalResult opened(Bytes body) {
        const auto result = little16(body, 4);
        if (result == 1) return {true, {}};  // Pending authorization is followed by a final response.
        if (result || little16(body, 0) < 0x0040) {
            clear();
            return {true, {}};
        }
        remote_ = little16(body, 0);
        Buffer parameters;
        add_le16(parameters, remote_);
        add_le16(parameters, 0);
        parameters.insert(parameters.end(), {1, 2});
        add_le16(parameters, preferred_mtu);
        return {true, signal(0x04, config_id_, parameters)};
    }

    SignalResult configure_peer(std::uint8_t id, Bytes body) {
        std::uint16_t result = little16(body, 2) ? 2 : 0;
        std::uint16_t mtu = 672;
        Buffer rejected;
        for (auto options = body.subspan(4); !result && !options.empty();) {
            if (options.size() < 2 || options[1] > options.size() - 2) { result = 2; break; }
            const auto option = options.first(2 + options[1]);
            if ((option[0] & 0x7f) == 1 && option.size() == 4) {
                mtu = little16(option, 2);
                if (mtu < 48) result = 1;
            } else if ((option[0] & 0x7f) == 2 && option.size() == 4) {
                // The peer controls its own flush timeout for incoming traffic.
            } else if (!(option[0] & 0x80)) {
                result = 3;
                rejected.assign(option.begin(), option.end());
            }
            options = options.subspan(option.size());
        }
        Buffer response;
        add_le16(response, remote_);
        add_le16(response, 0);
        add_le16(response, result);
        response.insert(response.end(), rejected.begin(), rejected.end());
        if (!result) {
            remote_mtu_ = std::min(mtu, preferred_mtu);
            outbound_ready_ = true;
            response.insert(response.end(), {1, 2});
            add_le16(response, remote_mtu_);
        }
        return {true, signal(0x05, id, response)};
    }

    std::uint16_t local_ = 0, remote_ = 0, remote_mtu_ = 672;
    std::uint8_t connect_id_ = 0, config_id_ = 0, close_id_ = 0;
    bool inbound_ready_ = false, outbound_ready_ = false;
};
}  // namespace radio
