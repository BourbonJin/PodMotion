#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace usbip {
using Byte = std::uint8_t;
using Bytes = std::span<const Byte>;
using Buffer = std::vector<Byte>;

inline constexpr std::uint16_t version = 0x0111;
inline constexpr std::uint16_t request_list = 0x8005, request_import = 0x8003;
inline constexpr std::size_t operation_size = 8, bus_id_size = 32, urb_header_size = 48;
inline constexpr std::uint32_t command_submit = 1, command_unlink = 2;
inline constexpr std::uint32_t reply_submit = 3, reply_unlink = 4;
inline constexpr std::uint32_t no_iso_packets = 0xffffffff;
inline constexpr std::uint32_t max_transfer = 64 * 1024;
inline constexpr std::uint32_t max_iso_packets = 256;
inline constexpr std::size_t iso_descriptor_size = 16;

inline std::uint16_t get16(Bytes b, std::size_t offset) {
    return static_cast<std::uint16_t>((b[offset] << 8) | b[offset + 1]);
}

inline std::uint32_t get32(Bytes b, std::size_t offset) {
    return (std::uint32_t(b[offset]) << 24) | (std::uint32_t(b[offset + 1]) << 16) |
           (std::uint32_t(b[offset + 2]) << 8) | b[offset + 3];
}

inline std::uint16_t little16(Bytes b, std::size_t offset) {
    return static_cast<std::uint16_t>(b[offset] | (b[offset + 1] << 8));
}

inline void add16(Buffer& b, std::uint16_t value) {
    b.push_back(static_cast<Byte>(value >> 8));
    b.push_back(static_cast<Byte>(value));
}

inline void add32(Buffer& b, std::uint32_t value) {
    add16(b, static_cast<std::uint16_t>(value >> 16));
    add16(b, static_cast<std::uint16_t>(value));
}

struct Interface {
    Byte number, device_class, subclass, protocol;
};

struct Device {
    std::string path, id;
    std::uint32_t bus, number, speed;
    std::uint16_t vendor, product, revision;
    Byte device_class, subclass, protocol, configuration, configuration_count;
    std::vector<Interface> interfaces;

    std::uint32_t wire_id() const { return (bus << 16) | number; }
};

inline std::optional<Device> from_descriptors(Bytes descriptor, Bytes config, std::uint32_t speed) {
    constexpr std::size_t device_length = 18, config_length = 9, interface_length = 9;
    if (descriptor.size() < device_length || descriptor[0] != device_length || descriptor[1] != 1 ||
        config.size() < config_length || config[0] != config_length || config[1] != 2 ||
        little16(config, 2) != config.size() || speed < 1 || speed > 3) return std::nullopt;

    Device result{"/podmotion/1-1", "1-1", 1, 1, speed, little16(descriptor, 8),
        little16(descriptor, 10), little16(descriptor, 12), descriptor[4], descriptor[5],
        descriptor[6], config[5], descriptor[17], {}};
    if (result.configuration_count != 1 || !result.configuration) return std::nullopt;

    std::array<bool, 256> seen{};
    for (auto entry = config.subspan(config_length); !entry.empty();) {
        if (entry.size() < 2 || entry[0] < 2 || entry[0] > entry.size()) return std::nullopt;
        if (entry[1] == 4) {
            if (entry[0] < interface_length) return std::nullopt;
            if (entry[3] == 0) {
                if (seen[entry[2]]) return std::nullopt;
                seen[entry[2]] = true;
                result.interfaces.push_back({entry[2], entry[5], entry[6], entry[7]});
            }
        }
        entry = entry.subspan(entry[0]);
    }
    if (result.interfaces.size() != config[4]) return std::nullopt;
    return result;
}

// Export the standard control, interrupt and ACL transports of a Classic HCI
// interface. Extra vendor functions and SCO interfaces need separate backends.
inline std::optional<Buffer> classic_hci_configuration(Bytes config, Byte event_in, Byte acl_in, Byte acl_out) {
    if (config.size() < 9 || config[0] != 9 || config[1] != 2 || little16(config, 2) != config.size()) return std::nullopt;
    Buffer result(config.begin(), config.begin() + 9);
    bool selected = false;
    unsigned endpoints = 0;
    for (auto rest = config.subspan(9); !rest.empty();) {
        if (rest.size() < 2 || rest[0] < 2 || rest[0] > rest.size()) return std::nullopt;
        const auto descriptor = rest.first(rest[0]);
        rest = rest.subspan(descriptor.size());
        if (descriptor[1] == 4) {
            if (selected) break;
            if (descriptor.size() != 9) return std::nullopt;
            selected = descriptor[2] == 0 && descriptor[3] == 0 && descriptor[5] == 0xe0 &&
                       descriptor[6] == 1 && descriptor[7] == 1;
            if (selected) result.insert(result.end(), descriptor.begin(), descriptor.end());
        } else if (selected && descriptor[1] == 5) {
            if (descriptor.size() != 7) return std::nullopt;
            const auto address = descriptor[2];
            const auto type = descriptor[3] & 3;
            if ((address == event_in && type == 3) || ((address == acl_in || address == acl_out) && type == 2)) {
                result.insert(result.end(), descriptor.begin(), descriptor.end());
                ++endpoints;
            }
        }
    }
    if (endpoints != 3) return std::nullopt;
    result[2] = static_cast<Byte>(result.size());
    result[3] = 0;
    result[4] = 1;
    result[13] = 3;
    return result;
}

inline std::optional<Buffer> mediatek_configuration(Bytes config) {
    if (config.size() < 9 || config[0] != 9 || config[1] != 2 || little16(config, 2) != config.size() || config[4] != 3)
        return std::nullopt;
    std::array<bool, 3> interfaces{};
    for (auto rest = config.subspan(9); !rest.empty();) {
        if (rest.size() < 2 || rest[0] < 2 || rest[0] > rest.size() || rest[1] == 11) return std::nullopt;
        if (rest[1] == 4) {
            if (rest[0] != 9 || rest[2] >= interfaces.size() || rest[5] != 0xe0 || rest[6] != 1 || rest[7] != 1)
                return std::nullopt;
            if (rest[3] == 0) interfaces[rest[2]] = true;
        }
        rest = rest.subspan(rest[0]);
    }
    if (!interfaces[0] || !interfaces[1] || !interfaces[2]) return std::nullopt;
    // Keep the three interfaces under one MediaTek driver. Without an IAD,
    // Windows tries to create a separate Bluetooth radio from each interface.
    const std::array<Byte, 8> association{8, 11, 0, 3, 0xe0, 1, 1, 0};
    Buffer exported(config.begin(), config.begin() + 9);
    exported.insert(exported.end(), association.begin(), association.end());
    exported.insert(exported.end(), config.begin() + 9, config.end());
    if (exported.size() > 65535) return std::nullopt;
    exported[2] = static_cast<Byte>(exported.size());
    exported[3] = static_cast<Byte>(exported.size() >> 8);
    exported[7] &= ~0x20;  // The virtual USB link does not propagate remote wakeup.
    return exported;
}

enum class MediatekControl { passthrough, register_read, acknowledge };

inline MediatekControl mediatek_control(Bytes setup) {
    if (setup.size() != 8 || little16(setup, 6) != 4) return MediatekControl::passthrough;
    if (setup[0] == 0xc2 && setup[1] == 1) return MediatekControl::register_read;
    if (setup[0] == 0x42 && setup[1] == 2) return MediatekControl::acknowledge;
    return MediatekControl::passthrough;
}

inline std::optional<std::uint16_t> operation(Bytes b) {
    if (b.size() != operation_size || get16(b, 0) != version || get32(b, 4) != 0) return std::nullopt;
    const auto code = get16(b, 2);
    return code == request_list || code == request_import ? std::optional{code} : std::nullopt;
}

inline void fixed_text(Buffer& b, const std::string& text, std::size_t size) {
    if (text.size() >= size || text.find('\0') != std::string::npos) throw std::invalid_argument("Invalid USB/IP identifier");
    b.insert(b.end(), text.begin(), text.end());
    b.resize(b.size() + size - text.size());
}

inline bool matches_id(Bytes b, const std::string& id) {
    if (b.size() != bus_id_size || id.size() >= b.size()) return false;
    for (std::size_t i = 0; i < b.size(); ++i)
        if (b[i] != (i < id.size() ? static_cast<Byte>(id[i]) : 0)) return false;
    return true;
}

inline Buffer device_reply(std::uint16_t request, const Device* device) {
    if (request != request_list && request != request_import) throw std::invalid_argument("Invalid USB/IP operation");
    Buffer b;
    add16(b, version);
    add16(b, static_cast<std::uint16_t>(request & 0x7fff));
    add32(b, request == request_import && !device ? 1 : 0);
    if (request == request_list) add32(b, device ? 1 : 0);
    if (!device) return b;
    if (device->interfaces.size() > 255 || device->bus > 65535 || device->number > 65535)
        throw std::invalid_argument("USB/IP device identity is out of range");
    fixed_text(b, device->path, 256);
    fixed_text(b, device->id, bus_id_size);
    add32(b, device->bus);
    add32(b, device->number);
    add32(b, device->speed);
    add16(b, device->vendor);
    add16(b, device->product);
    add16(b, device->revision);
    b.insert(b.end(), {device->device_class, device->subclass, device->protocol, device->configuration,
                       device->configuration_count, static_cast<Byte>(device->interfaces.size())});
    if (request == request_list)
        for (const auto& i : device->interfaces) b.insert(b.end(), {i.device_class, i.subclass, i.protocol, 0});
    return b;
}

struct Urb {
    std::uint32_t command, sequence, device_id, endpoint, length, unlink_sequence;
    bool read;
    std::array<Byte, 8> setup;
    std::uint32_t iso_packets, start_frame;
};

inline std::optional<Urb> parse_urb(Bytes b) {
    if (b.size() != urb_header_size) return std::nullopt;
    Urb result{get32(b, 0), get32(b, 4), get32(b, 8), get32(b, 16), get32(b, 24), get32(b, 20),
               get32(b, 12) == 1, {}, 0, 0};
    if (result.command == command_unlink) return result;
    const auto iso = get32(b, 32);
    if (result.command != command_submit || result.endpoint > 15 || get32(b, 12) > 1 ||
        result.length > max_transfer || (iso != no_iso_packets && iso > max_iso_packets)) return std::nullopt;
    if (iso != no_iso_packets) {
        result.iso_packets = iso;
        if (iso) result.start_frame = get32(b, 28);
    }
    for (std::size_t i = 0; i < result.setup.size(); ++i) result.setup[i] = b[40 + i];
    return result;
}

inline Buffer urb_reply(const Urb& urb, std::int32_t status, std::uint32_t actual = 0, Bytes data = {}) {
    if (actual > urb.length || data.size() != (urb.command == command_submit && urb.read ? actual : 0))
        throw std::invalid_argument("Invalid USB/IP completion length");
    Buffer b;
    add32(b, urb.command == command_submit ? reply_submit : reply_unlink);
    add32(b, urb.sequence);
    b.resize(20);
    add32(b, static_cast<std::uint32_t>(status));
    if (urb.command == command_submit) {
        add32(b, actual);
        add32(b, urb.start_frame);
        add32(b, urb.iso_packets ? urb.iso_packets : no_iso_packets);
        add32(b, urb.iso_packets);
    }
    b.resize(urb_header_size);
    b.insert(b.end(), data.begin(), data.end());
    return b;
}

inline Buffer failed_iso_reply(const Urb& urb, std::int32_t status, Bytes descriptors) {
    if (!urb.iso_packets || !status || descriptors.size() != urb.iso_packets * iso_descriptor_size)
        throw std::invalid_argument("Invalid USB/IP isochronous completion");
    auto reply = urb_reply(urb, status);
    for (auto packet = descriptors; !packet.empty(); packet = packet.subspan(iso_descriptor_size)) {
        add32(reply, get32(packet, 0));  // Offset in the original transfer buffer.
        add32(reply, get32(packet, 4));
        add32(reply, 0);
        add32(reply, static_cast<std::uint32_t>(status));
    }
    return reply;
}
}  // namespace usbip
