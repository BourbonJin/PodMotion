// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <bitset>
#include <chrono>

#include "radio_aap.hpp"

namespace radio {
inline bool is_hci_reset(Bytes packet) {
    return packet.size() == 3 && little16(packet, 0) == 0x0c03 && !packet[2];
}

// Keep the transfer-level entry point. Admission now happens atomically
// inside the mux rather than charging the first frames before a conflict.
template <typename Hci>
bool observe_windows_acl_transfer(Hci& link, Bytes frames) {
    return link.windows_acl(frames);
}

template <typename Visit>
bool visit_windows_acl(Bytes frames, Visit visit) {
    while (frames.size() >= 4) {
        const auto size = std::size_t(little16(frames, 2)) + 4;
        if (size > frames.size()) break; // Unframed firmware traffic.
        if (const auto acl = parse_acl(frames.first(size)); acl && !visit(*acl)) return false;
        frames = frames.subspan(size);
    }
    return true;
}

// A missing result is ordinary ACL traffic. An empty result consumes a
// partial or discarded signal, including late tails after timeout/overflow.
class SignalingFragments {
public:
    using Clock = std::chrono::steady_clock;
    std::optional<Buffer> collect(const AclPacket& acl, std::uint16_t flags, Clock::time_point now) {
        const auto handle = acl.handle;
        if (!parts_.empty()) {
            std::erase_if(parts_, [now](const auto& item) { return now >= item.second.deadline; });
        }
        if (acl.first) {
            forget(handle);
            if (acl.body.size() < 4 || little16(acl.body, 2) != signaling_cid) return std::nullopt;
            const auto length = std::size_t(little16(acl.body, 0)) + 4;
            signaling_.set(handle);
            if (length > max_bytes || acl.body.size() > length) return Buffer{};
            if (length == acl.body.size()) {
                Buffer packet;
                add_le16(packet, flags);
                add_le16(packet, static_cast<std::uint16_t>(length));
                packet.insert(packet.end(), acl.body.begin(), acl.body.end());
                return packet;
            }
            if (parts_.size() >= max_handles) return Buffer{};
            Part part{length, 1, now + std::chrono::seconds(2), {}};
            add_le16(part.packet, flags);
            add_le16(part.packet, static_cast<std::uint16_t>(length));
            part.packet.insert(part.packet.end(), acl.body.begin(), acl.body.end());
            parts_.emplace(handle, std::move(part));
            return Buffer{};
        }
        if (!signaling_.test(handle)) return std::nullopt;
        const auto it = parts_.find(handle);
        if (it == parts_.end()) return Buffer{};
        auto& part = it->second;
        if (++part.frames > max_frames || acl.body.empty() || acl.body.size() > part.length + 4 - part.packet.size()) {
            parts_.erase(it);
            return Buffer{};
        }
        part.packet.insert(part.packet.end(), acl.body.begin(), acl.body.end());
        if (part.packet.size() != part.length + 4) return Buffer{};
        auto packet = std::move(part.packet);
        parts_.erase(it);
        return packet;
    }

    void forget(std::uint16_t handle) {
        parts_.erase(handle);
        if (handle < signaling_.size()) signaling_.reset(handle);
    }
    bool pending(std::uint16_t handle) const {
        const auto it = parts_.find(handle);
        return it != parts_.end() && Clock::now() < it->second.deadline;
    }

private:
    static constexpr std::size_t max_bytes = 4096, max_frames = 256, max_handles = 32;
    struct Part {
        std::size_t length, frames;
        Clock::time_point deadline;
        Buffer packet;
    };
    std::unordered_map<std::uint16_t, Part> parts_;
    // One bit per wire handle keeps discarded tails private without retaining any payload.
    std::bitset<4096> signaling_;
};

template <typename Hci>
Buffer route_controller_transfer(Hci& link, Bytes data, bool events, std::size_t capacity) {
    if (data.size() > capacity || capacity > usbip::max_transfer)
        throw std::invalid_argument("Invalid controller transfer length");
    if (!events) return link.controller_bulk(data, capacity);
    for (auto frames = data; !frames.empty();) {
        if (frames.size() < 2 || 2u + frames[1] > frames.size()) return Buffer(data.begin(), data.end());
        frames = frames.subspan(2u + frames[1]);
    }
    Buffer visible;
    for (auto frames = data; !frames.empty();) {
        const auto frame = frames.first(2u + frames[1]);
        if (const auto reply = link.controller_event(frame))
            visible.insert(visible.end(), reply->begin(), reply->end());
        frames = frames.subspan(frame.size());
    }
    return visible;
}

template <typename Hci>
Buffer route_controller_transfer(Hci& link, Bytes data, bool events) {
    return route_controller_transfer(link, data, events, data.size());
}

// Single Classic AAP session on the controller. The calling transport serializes
// access, and calls these methods at physical USB submission/completion time.
class HciMux {
public:
    using Clock = std::chrono::steady_clock;
    bool ready() const { return !control_fault() && channel_.ready(); }
    bool active() const { return channel_.active(); }
    bool control_fault() const { return control_fault_ || (close_deadline_ && Clock::now() >= *close_deadline_); }
    void fail_control() noexcept { control_fault_ = true; }
    std::optional<Clock::time_point> close_deadline() const { return close_deadline_; }
    std::uint16_t private_handle() const { return handle_; }
    std::size_t tracked_windows_cids(std::uint16_t handle) const {
        const auto it = windows_cids_.find(handle);
        return it == windows_cids_.end() ? 0 : it->second.size();
    }

    std::int32_t open(std::uint64_t address) {
        if (control_fault()) return -5;
        if (channel_.active() || !outgoing_.empty()) return -16;
        if (!acl_mtu_) return -11;
        if (!reserved_ || host_inbound_flow_) return -95;
        const auto link = std::find_if(links_.begin(), links_.end(), [&](const auto& item) { return item.second == address; });
        if (link == links_.end()) return -107;
        if (out_signals_.pending(link->first)) return -11; // Windows may still be announcing its CID.
        handle_ = link->first;
        std::uint16_t cid = 0xfff0;
        while (cid >= 0xf000 && windows_cids_[handle_].contains(cid)) --cid;
        if (cid < 0xf000) return -16;
        const auto connect_id = next_id();
        const auto config_id = next_id();
        submit_control(channel_.open(cid, connect_id, config_id));
        return control_fault() ? -5 : 0;
    }

    void close(Clock::time_point deadline = Clock::now() + std::chrono::seconds(6)) noexcept {
        incoming_.clear();
        try {
            if (!channel_.active() || channel_.closing() || control_fault()) return;
            close_deadline_ = deadline;
            const auto disconnect = channel_.close(next_id());
            if (disconnect.empty()) {
                discard_session();
                if (outgoing_.empty()) close_deadline_.reset();
            } else submit_control(disconnect);
        } catch (...) { fail_control(); }
    }

    bool transmit(Bytes data) {
        if (!ready() || !acl_mtu_) return false;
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
        if (control_fault() || outgoing_.empty() || windows_fragment_.contains(handle_) ||
            !credits_.reserve_aap(handle_)) return std::nullopt;
        auto data = std::move(outgoing_.front());
        outgoing_.pop_front();
        if (!channel_.active() && outgoing_.empty()) close_deadline_.reset();
        return data;
    }

    void windows_command(Bytes command) {
        if (command.size() < 3 || command[2] != command.size() - 3) return;
        const auto opcode = little16(command, 0);
        if (opcode == 0x0c31 && command.size() == 4 && (command[3] & 1)) {
            host_inbound_flow_ = true;
            close();
        } else if (is_hci_reset(command)) {
            *this = HciMux{};
        }
    }

    // There is one private channel. A continuation at the FIFO head means
    // its handle is still owned by AAP even when all credits are in flight.
    bool windows_blocked(Bytes frames) const {
        if (outgoing_.empty() || parse_acl(outgoing_.front())->first) return false;
        return !visit_windows_acl(frames, [&](const AclPacket& acl) { return acl.handle != handle_; });
    }

    bool windows_acl(Bytes frames, Clock::time_point now = Clock::now()) {
        // Admit the entire URB before accounting for even its first packet.
        if (windows_blocked(frames)) return false;
        return visit_windows_acl(frames, [&](const AclPacket& acl) {
            credits_.sent_by_windows(acl.handle);
            if (const auto packet = out_signals_.collect(acl, acl.handle, now); packet && !packet->empty())
                observe_cids(acl.handle, Bytes(*packet).subspan(8));
            if (acl.first) windows_fragment_.erase(acl.handle);
            if (acl.first && acl.body.size() >= 4) {
                const auto size = std::size_t(little16(acl.body, 0)) + 4;
                if (size > acl.body.size()) windows_fragment_[acl.handle] = size - acl.body.size();
            } else if (!acl.first) {
                const auto f = windows_fragment_.find(acl.handle);
                if (f != windows_fragment_.end()) {
                    if (acl.body.size() >= f->second) windows_fragment_.erase(f);
                    else f->second -= acl.body.size();
                }
            }
            return true;
        });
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
            in_signals_.forget(handle);
            out_signals_.forget(handle);
            std::erase_if(bulk_pending_, [handle](const auto& item) {
                const auto acl = parse_acl(item.packet);
                return acl && acl->handle == handle;
            });
            if (handle == handle_) {
                control_fault_ = false;
                close_deadline_.reset();
                channel_.clear();
                outgoing_.clear();
                incoming_.clear();
                reassembly_.forget(handle);
                local_fragment_ = false;
            }
        } else if (data[0] == 0x0e && data.size() == 13 && little16(data, 3) == 0x1005 && data[5] == 0) {
            const auto buffers = little16(data, 9);
            const auto mtu = little16(data, 6);
            acl_mtu_ = mtu >= 4 ? mtu : 0;
            // Controllers such as Intel AX200/AX201/AX210 expose only 4-6 total Classic ACL buffers;
            // reserve just 1 slot below 8 buffers so high-bitrate A2DP stereo audio retains >=75% headroom.
            reserved_ = acl_mtu_ && buffers >= 3 ? static_cast<std::uint16_t>(buffers >= 8 ? 2 : 1) : 0;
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

    // One physical bulk read at a time. Drain its replies before the next
    // read: at most one USB transfer plus the bounded partial SDUs can queue.
    Buffer controller_bulk(Bytes data, std::size_t capacity) {
        if (!bulk_pending_.empty() || data.size() > capacity || capacity > usbip::max_transfer)
            throw std::invalid_argument("Invalid bulk IN submission");
        // Intel firmware traffic must pass through without changing mux state.
        for (auto frames = data; !frames.empty();) {
            if (frames.size() < 4 || 4u + little16(frames, 2) > frames.size())
                return Buffer(data.begin(), data.end());
            frames = frames.subspan(4u + little16(frames, 2));
        }
        for (auto frames = data; !frames.empty();) {
            const auto frame = frames.first(4u + little16(frames, 2));
            if (auto packet = controller_acl(frame)) bulk_pending_.push_back({std::move(*packet), 0});
            frames = frames.subspan(frame.size());
        }
        return drain_bulk(capacity).value_or(Buffer{});
    }

    // nullopt means read the device. A short URB that cannot even hold the
    // headers completes with zero bytes and leaves the entire frame pending.
    std::optional<Buffer> drain_bulk(std::size_t capacity) {
        if (bulk_pending_.empty()) return std::nullopt;
        capacity = std::min<std::size_t>(capacity, usbip::max_transfer);
        Buffer visible;
        while (!bulk_pending_.empty()) {
            auto& [packet, offset] = bulk_pending_.front();
            const auto room = capacity - visible.size();
            if (!offset && packet.size() <= room) {
                visible.insert(visible.end(), packet.begin(), packet.end());
                bulk_pending_.pop_front();
                continue;
            }
            const auto acl = parse_acl(packet);
            const bool first = !offset && acl && acl->first;
            if (!acl || room < (first ? 8u : 5u)) break;
            const auto body = acl->body.subspan(offset);
            const auto take = std::min(body.size(), room - 4);
            add_le16(visible, first ? little16(packet, 0) : static_cast<std::uint16_t>(acl->handle | 0x1000));
            add_le16(visible, static_cast<std::uint16_t>(take));
            visible.insert(visible.end(), body.begin(), body.begin() + take);
            offset += take;
            if (offset == acl->body.size()) bulk_pending_.pop_front();
        }
        return visible;
    }

    std::optional<Buffer> controller_acl(Bytes data, Clock::time_point now = Clock::now()) {
        const auto acl = parse_acl(data);
        if (!acl) return Buffer(data.begin(), data.end());
        const bool local = acl->handle == handle_ && channel_.active();
        if (local && acl->first) {
            reassembly_.forget(acl->handle);
            local_fragment_ = acl->body.size() >= 4 && channel_.owns_cid(little16(acl->body, 2));
        }
        if (auto packet = in_signals_.collect(*acl, little16(data, 0), now)) {
            if (packet->empty()) return std::nullopt;
            return filter_signals(acl->handle, std::move(*packet), local);
        }
        if (!local) return Buffer(data.begin(), data.end());
        if (local_fragment_) {
            if (acl->first && little16(acl->body, 0) > preferred_mtu) {
                // Keep consuming this private PDU's continuations until the next start.
                reassembly_.forget(acl->handle);
                return std::nullopt;
            }
            if (const auto pdu = reassembly_.append(*acl)) {
                local_fragment_ = false;
                if (incoming_.size() >= 64) incoming_.pop_front();
                incoming_.emplace_back(pdu->begin() + 4, pdu->end());
            }
            return std::nullopt;
        }
        return Buffer(data.begin(), data.end());
    }

private:
    std::optional<Buffer> filter_signals(std::uint16_t handle, Buffer data, bool local) {
        Buffer forward;
        const auto commands = Bytes(data).subspan(8);
        if (!local) {
            observe_controller_cids(handle, commands);
            return data;
        }
        for (auto next = commands; !next.empty();) {
            if (next.size() < 4 || std::size_t(little16(next, 2)) + 4 > next.size()) return std::nullopt;
            next = next.subspan(4 + little16(next, 2));
        }
        for (auto next = commands; !next.empty();) {
            const auto command = next.first(4 + little16(next, 2));
            // A late reply cannot clear an expired close.
            if (close_deadline_ && Clock::now() >= *close_deadline_) fail_control();
            auto result = channel_.receive_signal(command);
            if (result.claimed) {
                if (!channel_.active()) discard_session();
                submit_control(result.response);
                if (!channel_.active()) {
                    if (outgoing_.empty()) close_deadline_.reset();
                    else if (!close_deadline_) close_deadline_ = Clock::now() + std::chrono::seconds(6);
                }
            } else {
                observe_controller_cids(handle, command);
                forward.insert(forward.end(), command.begin(), command.end());
            }
            next = next.subspan(command.size());
        }
        if (forward.size() == commands.size()) return data;
        if (forward.empty()) return std::nullopt;
        const auto pdu = l2cap(signaling_cid, forward);
        Buffer packet(data.begin(), data.begin() + 2);
        add_le16(packet, static_cast<std::uint16_t>(pdu.size()));
        packet.insert(packet.end(), pdu.begin(), pdu.end());
        return packet;
    }

    void submit_control(Bytes pdu) noexcept {
        try {
            if (!enqueue(pdu)) fail_control();
        } catch (...) { fail_control(); }
    }

    void discard_session() {
        // Finish only the PDU that has already started on this handle.
        const auto unsent = std::find_if(outgoing_.begin(), outgoing_.end(),
            [](const Buffer& packet) { return parse_acl(packet)->first; });
        outgoing_.erase(unsent, outgoing_.end());
        incoming_.clear();
        reassembly_.forget(handle_);
        local_fragment_ = false;
    }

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
    bool control_fault_ = false;
    std::optional<Clock::time_point> close_deadline_;
    Credits credits_{2};
    AapChannel channel_;
    Reassembly reassembly_;
    SignalingFragments in_signals_, out_signals_;
    struct PendingAcl { Buffer packet; std::size_t offset; };
    std::deque<PendingAcl> bulk_pending_;
    std::unordered_map<std::uint16_t, std::uint64_t> links_;
    std::unordered_map<std::uint16_t, std::size_t> windows_fragment_;
    std::unordered_map<std::uint16_t, std::unordered_set<std::uint16_t>> windows_cids_;
    std::deque<Buffer> outgoing_, incoming_;
};
}  // namespace radio
