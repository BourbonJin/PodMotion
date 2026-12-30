// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "radio_aap.hpp"

namespace radio {
template <typename Hci>
void observe_windows_acl_transfer(Hci& link, Bytes frames) {
    while (frames.size() >= 4) {
        const auto size = std::size_t(little16(frames, 2)) + 4;
        if (size > frames.size()) return;
        link.windows_acl(frames.first(size));
        frames = frames.subspan(size);
    }
}

template <typename Hci>
Buffer route_controller_transfer(Hci& link, Bytes data, bool events) {
    const auto header = events ? 2u : 4u;
    const auto frame_size = [&](Bytes frame) {
        return header + (events ? std::size_t(frame[1]) : std::size_t(little16(frame, 2)));
    };
    // An unframed transfer can be an Intel bootloader event on the bulk pipe.
    for (auto frames = data; !frames.empty();) {
        if (frames.size() < header || frame_size(frames) > frames.size()) return Buffer(data.begin(), data.end());
        frames = frames.subspan(frame_size(frames));
    }
    Buffer visible;
    for (auto frames = data; !frames.empty();) {
        const auto frame = frames.first(frame_size(frames));
        const auto reply = events ? link.controller_event(frame) : link.controller_acl(frame);
        if (reply) visible.insert(visible.end(), reply->begin(), reply->end());
        frames = frames.subspan(frame.size());
    }
    return visible;
}

// Single Classic AAP session on the controller. The calling transport serializes
// access, and calls these methods at physical USB submission/completion time.
class HciMux {
public:
    bool ready() const { return channel_.ready(); }
    bool active() const { return channel_.active(); }
    std::size_t tracked_windows_cids(std::uint16_t handle) const {
        const auto it = windows_cids_.find(handle);
        return it == windows_cids_.end() ? 0 : it->second.size();
    }

    std::int32_t open(std::uint64_t address) {
        if (channel_.active()) return -16;
        if (!acl_mtu_) return -11;
        if (!reserved_ || host_inbound_flow_) return -95;
        const auto link = std::find_if(links_.begin(), links_.end(), [&](const auto& item) { return item.second == address; });
        if (link == links_.end()) return -107;
        handle_ = link->first;
        std::uint16_t cid = 0xfff0;
        while (cid >= 0xf000 && windows_cids_[handle_].contains(cid)) --cid;
        if (cid < 0xf000) return -16;
        const auto connect_id = next_id();
        const auto config_id = next_id();
        if (enqueue(channel_.open(cid, connect_id, config_id))) return 0;
        channel_.clear();
        return -12;
    }

    void close() {
        if (channel_.active() && !channel_.closing()) {
            const auto disconnect = channel_.close(next_id());
            if (disconnect.empty()) outgoing_.clear();
            else (void)enqueue(disconnect);
        }
        incoming_.clear();
    }

    bool transmit(Bytes data) {
        if (!channel_.ready() || !acl_mtu_) return false;
        // Leave enough queue slots for Disconnect (12-byte L2CAP signaling PDU).
        const std::size_t disconnect_slots = (12u + acl_mtu_ - 1u) / acl_mtu_;
        return enqueue(channel_.transmit(data), disconnect_slots);
    }

    std::optional<Buffer> receive() {
        if (incoming_.empty()) return std::nullopt;
        auto data = std::move(incoming_.front());
        incoming_.pop_front();
        return data;
    }

    std::optional<Buffer> next_to_controller() {
        if (outgoing_.empty() || windows_fragment_.contains(handle_) || !credits_.reserve_aap(handle_)) return std::nullopt;
        auto data = std::move(outgoing_.front());
        outgoing_.pop_front();
        return data;
    }

    void windows_command(Bytes command) {
        if (command.size() < 3 || command[2] != command.size() - 3) return;
        const auto opcode = little16(command, 0);
        if (opcode == 0x0c31 && command.size() == 4 && (command[3] & 1)) {
            host_inbound_flow_ = true;
            close();
        } else if (opcode == 0x0c03) {
            *this = HciMux{};
        }
    }

    void windows_acl(Bytes data) {
        const auto acl = parse_acl(data);
        if (!acl) return;
        credits_.sent_by_windows(acl->handle);
        if (acl->first) {
            if (acl->body.size() < 4) return;
            const auto size = std::size_t(little16(acl->body, 0)) + 4;
            if (size > acl->body.size()) windows_fragment_[acl->handle] = size - acl->body.size();
            else {
                windows_fragment_.erase(acl->handle);
                if (size == acl->body.size() && little16(acl->body, 2) == signaling_cid)
                    observe_cids(acl->handle, acl->body.subspan(4));
            }
        } else if (const auto f = windows_fragment_.find(acl->handle); f != windows_fragment_.end()) {
            if (acl->body.size() >= f->second) windows_fragment_.erase(f);
            else f->second -= acl->body.size();
        }
    }

    std::optional<Buffer> controller_event(Bytes data) {
        if (data.size() < 2 || data[1] != data.size() - 2) return Buffer(data.begin(), data.end());
        if (data[0] == 3 && data.size() == 13 && data[2] == 0 && data[11] == 1) {
            std::uint64_t address = 0;
            for (unsigned i = 0; i < 6; ++i) address |= std::uint64_t(data[5 + i]) << (i * 8);
            links_[little16(data, 3)] = address;
        } else if (data[0] == 5 && data.size() == 6 && data[2] == 0) {
            const auto handle = little16(data, 3);
            credits_.disconnect(handle);
            links_.erase(handle);
            windows_cids_.erase(handle);
            windows_fragment_.erase(handle);
            if (handle == handle_) {
                channel_.clear();
                outgoing_.clear();
                incoming_.clear();
                reassembly_.forget(handle);
                local_fragment_ = false;
            }
        } else if (data[0] == 0x0e && data.size() == 13 && little16(data, 3) == 0x1005 && data[5] == 0) {
            const auto buffers = little16(data, 9);
            acl_mtu_ = little16(data, 6);
            reserved_ = buffers >= 3 ? std::min<std::uint16_t>(2, buffers - 2) : 0;
            credits_.set_reserve(reserved_);
            Buffer changed(data.begin(), data.end());
            const auto host_buffers = buffers - reserved_;
            changed[9] = static_cast<std::uint8_t>(host_buffers);
            changed[10] = static_cast<std::uint8_t>(host_buffers >> 8);
            return changed;
        } else if (data[0] == 0x13 && data.size() >= 3 && data.size() == 3 + 4 * std::size_t(data[2])) {
            Buffer visible{0x13, 1, 0};
            for (std::size_t i = 3; i < data.size(); i += 4) {
                const auto handle = little16(data, i);
                const auto windows_count = credits_.complete(handle, little16(data, i + 2));
                if (!windows_count) continue;
                ++visible[2];
                add_le16(visible, handle);
                add_le16(visible, windows_count);
            }
            if (!visible[2]) return std::nullopt;
            visible[1] = static_cast<std::uint8_t>(visible.size() - 2);
            return visible;
        }
        return Buffer(data.begin(), data.end());
    }

    std::optional<Buffer> controller_acl(Bytes data) {
        const auto acl = parse_acl(data);
        if (!acl) return Buffer(data.begin(), data.end());
        if (acl->handle != handle_ || !channel_.active()) {
            if (acl->first && acl->body.size() >= 4 && little16(acl->body, 2) == signaling_cid &&
                std::size_t(little16(acl->body, 0)) + 4 == acl->body.size()) {
                observe_controller_cids(acl->handle, acl->body.subspan(4));
            }
            return Buffer(data.begin(), data.end());
        }
        if (acl->first) local_fragment_ = acl->body.size() >= 4 && channel_.owns_cid(little16(acl->body, 2));
        if (local_fragment_) {
            if (const auto pdu = reassembly_.append(*acl)) {
                local_fragment_ = false;
                if (incoming_.size() >= 64) incoming_.pop_front();
                incoming_.emplace_back(pdu->begin() + 4, pdu->end());
            }
            return std::nullopt;
        }
        if (!acl->first || acl->body.size() < 4 || little16(acl->body, 2) != signaling_cid ||
            std::size_t(little16(acl->body, 0)) + 4 != acl->body.size()) return Buffer(data.begin(), data.end());

        Buffer forward;
        const auto commands = acl->body.subspan(4);
        for (auto next = commands; !next.empty();) {
            if (next.size() < 4 || std::size_t(little16(next, 2)) + 4 > next.size()) return Buffer(data.begin(), data.end());
            next = next.subspan(4 + little16(next, 2));
        }
        for (auto next = commands; !next.empty();) {
            const auto command = next.first(4 + little16(next, 2));
            auto result = channel_.receive_signal(command);
            if (result.claimed) (void)enqueue(result.response);
            else {
                observe_controller_cids(acl->handle, command);
                forward.insert(forward.end(), command.begin(), command.end());
            }
            next = next.subspan(command.size());
        }
        if (forward.size() == commands.size()) return Buffer(data.begin(), data.end());
        if (forward.empty()) return std::nullopt;
        const auto pdu = l2cap(signaling_cid, forward);
        Buffer packet(data.begin(), data.begin() + 2);
        add_le16(packet, static_cast<std::uint16_t>(pdu.size()));
        packet.insert(packet.end(), pdu.begin(), pdu.end());
        return packet;
    }
private:
    std::uint8_t next_id() {
        if (++identifier_ == 0) identifier_ = 1;
        return identifier_;
    }

    bool enqueue(Bytes pdu, std::size_t reserve_slots = 0) {
        if (pdu.empty()) return true;
        if (!acl_mtu_) return false;
        auto packets = fragment(handle_, pdu, acl_mtu_);
        if (outgoing_.size() + packets.size() + reserve_slots > max_queue) return false;
        for (auto& packet : packets) outgoing_.push_back(std::move(packet));
        return true;
    }

    void forget_cid(std::uint16_t handle, std::uint16_t cid) {
        const auto it = windows_cids_.find(handle);
        if (it == windows_cids_.end()) return;
        it->second.erase(cid);
        if (it->second.empty()) windows_cids_.erase(it);
    }

    void observe_cids(std::uint16_t handle, Bytes commands) {
        while (commands.size() >= 4 && 4 + std::size_t(little16(commands, 2)) <= commands.size()) {
            const auto body = commands.subspan(4, little16(commands, 2));
            if (commands[0] == 0x02 && body.size() == 4) windows_cids_[handle].insert(little16(body, 2));
            else if (commands[0] == 0x03 && body.size() == 8 && little16(body, 4) == 0)
                windows_cids_[handle].insert(little16(body, 0));
            else if (commands[0] == 0x07 && body.size() == 4)
                forget_cid(handle, little16(body, 0));
            commands = commands.subspan(body.size() + 4);
        }
    }

    void observe_controller_cids(std::uint16_t handle, Bytes commands) {
        while (commands.size() >= 4 && 4 + std::size_t(little16(commands, 2)) <= commands.size()) {
            const auto body = commands.subspan(4, little16(commands, 2));
            if (commands[0] == 0x07 && body.size() == 4)
                forget_cid(handle, little16(body, 2));
            commands = commands.subspan(body.size() + 4);
        }
    }

    static constexpr std::size_t max_queue = 48;
    std::uint16_t handle_ = 0xffff, acl_mtu_ = 0, reserved_ = 0;
    std::uint8_t identifier_ = 0xdf;
    bool host_inbound_flow_ = false, local_fragment_ = false;
    Credits credits_{2};
    AapChannel channel_;
    Reassembly reassembly_;
    std::unordered_map<std::uint16_t, std::uint64_t> links_;
    std::unordered_map<std::uint16_t, std::size_t> windows_fragment_;
    std::unordered_map<std::uint16_t, std::unordered_set<std::uint16_t>> windows_cids_;
    std::deque<Buffer> outgoing_, incoming_;
};
}  // namespace radio
