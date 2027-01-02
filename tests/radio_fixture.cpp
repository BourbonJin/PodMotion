// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>

#include <cstdlib>
#include <future>
#include <initializer_list>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "../src/radio_pipe_server.hpp"
#include "../src/tracker.hpp"

namespace {
using namespace std::chrono_literals;
constexpr std::uint16_t handle = 0x27, peer_cid = 0x0048;

class Earbuds {
public:
    explicit Earbuds(std::uint8_t target_service = 16, bool simulate_gap = false, bool silent_first = false)
        : target_service_(target_service), simulate_gap_(simulate_gap), silent_first_(silent_first) {
        constexpr std::array<std::uint8_t, 13> buffer_size{0x0e,11,1,5,0x10,0,0xfd,3,0,8,0,0,0};
        constexpr std::array<std::uint8_t, 13> connected{3,11,0,0x27,0,0xff,0xee,0xdd,0xcc,0xbb,0xaa,1,1};
        link_.controller_event(buffer_size);
        link_.controller_event(connected);
    }

    void run(HANDLE ready = nullptr) {
        const radio::AapPipe pipe(link_);
        std::cout << "Simulated AirPods AABBCCDDEEFF ready (service " << unsigned(target_service_) << ")\n" << std::flush;
        if (ready) SetEvent(ready);
        const auto limit = std::chrono::steady_clock::now() + 24s;
        auto next = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() < limit) {
            const auto was_streaming = streaming_;
            while (const auto packet = link_.next_to_controller()) {
                const auto acl = radio::parse_acl(*packet);
                if (!acl || acl->body.size() < 4) throw std::runtime_error("Invalid packet from the simulated controller");
                const auto cid = radio::little16(acl->body, 2);
                if (cid == radio::signaling_cid) signaling(acl->body.subspan(4));
                else if (cid == peer_cid) command(acl->body.subspan(4));
                link_.controller_event(std::array<std::uint8_t, 7>{0x13,5,1,0x27,0,1,0});
            }
            if (disconnected_) {
                if (silent_first_ && opens_ == 1) {
                    disconnected_ = false;
                    streaming_ = false;
                    continue;
                }
                // The L2CAP disconnect ends the stream even if pipe closure raced
                // the best-effort request to stop the sensor service.
                std::cout << "Simulated AirPods received the "
                          << (stopped_ ? "stop and disconnect requests" : "disconnect request") << '\n';
                return;
            }
            const auto now = std::chrono::steady_clock::now();
            if (!was_streaming) next = now;
            if (streaming_ && now >= next) {
                const auto value = static_cast<std::uint16_t>(
                    sequence_ < 60 ? 3000 : (simulate_gap_ ? 9000 : 3000 + ((sequence_ - 60) % 50) * 155));
                const auto append_report = [&](radio::Buffer& out, std::uint16_t x_q15) {
                    const std::size_t base = out.size();
                    out.insert(out.end(), {0x3a, 62, 8, target_service_, 0x1a, 58});
                    out.resize(base + 64, 0);
                    out[base + 6] = 1;
                    out[base + 15] = 3;
                    out[base + 26] = static_cast<std::uint8_t>(x_q15);
                    out[base + 27] = static_cast<std::uint8_t>(x_q15 >> 8);
                };
                auto payload = radio::Buffer(std::begin(motion::sensor_header), std::end(motion::sensor_header));
                const bool batched_pair = simulate_gap_ && sequence_ >= 70 && sequence_ < 76;
                payload.insert(payload.end(), {static_cast<std::uint8_t>(batched_pair ? 128 : 64), 0});
                if (batched_pair) {
                    // Prepend a stale sub-frame inside the same AAP packet; tracker::bridge must emit only the latest.
                    append_report(payload, static_cast<std::uint16_t>(value - 600));
                }
                append_report(payload, value);
                send(radio::l2cap(client_cid_, payload));
                ++sequence_;
                next = simulate_gap_ && sequence_ == 85 ? now + 1250ms : next + 20ms;
            }
            std::this_thread::sleep_for(3ms);
        }
        throw std::runtime_error("The client did not complete its simulated AAP session");
    }
private:
    void send(radio::Bytes pdu) {
        for (const auto& acl : radio::fragment(handle, pdu, 1021)) {
            if (link_.controller_acl(acl)) throw std::runtime_error("Private AAP traffic was forwarded to Windows");
        }
    }

    void signaling(radio::Bytes command) {
        if (command.size() < 4) throw std::runtime_error("Invalid simulated signaling command");
        const auto id = command[1];
        radio::Buffer parameters;
        if (command[0] == 2 && command.size() == 8) {
            if (radio::little16(command, 4) != radio::aap_psm) throw std::runtime_error("Incorrect PSM");
            ++opens_;
            client_cid_ = radio::little16(command, 6);
            for (const auto field : {peer_cid, client_cid_, std::uint16_t(0), std::uint16_t(0)})
                radio::add_le16(parameters, field);
            send(radio::signal(3, id, parameters));
            parameters.clear();
            radio::add_le16(parameters, client_cid_);
            parameters.insert(parameters.end(), {0,0,1,2,0x9b,0x06});
            send(radio::signal(4, 7, parameters));
        } else if (command[0] == 4 && command.size() == 12) {
            radio::add_le16(parameters, client_cid_);
            parameters.insert(parameters.end(), {0,0,0,0});
            send(radio::signal(5, id, parameters));
        } else if (command[0] == 6 && command.size() == 8) {
            send(radio::signal(7, id, command.subspan(4)));
            disconnected_ = true;
        }
    }

    void command(radio::Bytes data) {
        bool active = false;
        if (!aap::valid_service_request(data, &active)) return;
        const std::uint8_t service = data[17];
        if (service != target_service_) return;
        if (active) streaming_ = !silent_first_ || opens_ > 1;
        else { streaming_ = false; stopped_ = true; }
    }

    radio::Link link_;
    std::uint8_t target_service_ = 16;
    std::uint16_t client_cid_ = 0;
    unsigned sequence_ = 0;
    unsigned opens_ = 0;
    bool streaming_ = false, stopped_ = false, disconnected_ = false;
    bool simulate_gap_;
    bool silent_first_;
};

class Winsock {
public:
    Winsock() {
        WSADATA data{};
        const int result = WSAStartup(MAKEWORD(2, 2), &data);
        if (result) throw std::system_error(result, std::system_category(), "Start Winsock for fixture");
    }
    ~Winsock() { WSACleanup(); }
    Winsock(const Winsock&) = delete;
    Winsock& operator=(const Winsock&) = delete;
};

class UdpReceiver {
public:
    UdpReceiver() : socket_(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)) {
        if (socket_ == INVALID_SOCKET) throw socket_error("Create fixture UDP receiver");
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int size = sizeof(address);
        if (bind(socket_, reinterpret_cast<const sockaddr*>(&address), size) == SOCKET_ERROR ||
            getsockname(socket_, reinterpret_cast<sockaddr*>(&address), &size) == SOCKET_ERROR) {
            const auto error = socket_error("Bind fixture UDP receiver");
            closesocket(socket_);
            throw error;
        }
        port_ = ntohs(address.sin_port);
    }
    ~UdpReceiver() { closesocket(socket_); }
    UdpReceiver(const UdpReceiver&) = delete;
    UdpReceiver& operator=(const UdpReceiver&) = delete;

    std::uint16_t port() const { return port_; }

    std::string receive(std::chrono::milliseconds timeout) const {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(socket_, &readable);
        const auto ms = timeout.count();
        timeval wait{static_cast<long>(ms / 1000), static_cast<long>((ms % 1000) * 1000)};
        const int ready = select(0, &readable, nullptr, nullptr, &wait);
        if (ready == SOCKET_ERROR) throw socket_error("Wait for fixture UDP packet");
        if (ready == 0) return {};
        std::array<char, 512> buffer{};
        const int bytes = recv(socket_, buffer.data(), static_cast<int>(buffer.size()), 0);
        if (bytes == SOCKET_ERROR) throw socket_error("Read fixture UDP packet");
        return {buffer.data(), static_cast<std::size_t>(bytes)};
    }

    void check_inactive() const {
        for (unsigned i = 0; i < 64; ++i) {
            if (receive(0ms).empty() && receive(150ms).empty()) return;
        }
        throw std::runtime_error("The previous UDP endpoint still receives datagrams");
    }

private:
    static std::system_error socket_error(const char* message) {
        return {WSAGetLastError(), std::system_category(), message};
    }

    SOCKET socket_;
    std::uint16_t port_ = 0;
};

void check_formats(const UdpReceiver& binary, const UdpReceiver& json, std::uint8_t service,
                   std::chrono::milliseconds timeout) {
    if (binary.receive(timeout).size() != 6 * sizeof(double))
        throw std::runtime_error("Expected an OpenTrack binary datagram");
    const auto packet = json.receive(timeout);
    if (!packet.starts_with("{\"app\":\"PodMotion\",") || !packet.ends_with("}\n") ||
        packet.find("\"service\":" + std::to_string(service) + ",") == std::string::npos)
        throw std::runtime_error("Expected a PodMotion JSON datagram for the selected service");
}

void check_telemetry(std::initializer_list<std::uint8_t> expected_services, bool silent_first = false) {
    const auto service = *(expected_services.end() - 1);
    const bool simulate_gap = service == 16 && !silent_first;
    const UdpReceiver binary, json, new_binary, new_json;
    tracker::Controls controls;
    controls.apply_udp({telemetry::OutputMode::dual_stream, binary.port(), json.port()});
    const auto axes = head_pose::calibrate({0, 0, -1}, {0, -1, 0});
    const radio::Event ready, stop;
    auto fixture = std::async(std::launch::async, [&] { Earbuds{service, simulate_gap, silent_first}.run(ready.get()); });
    if (WaitForSingleObject(ready.get(), 5000) != WAIT_OBJECT_0) {
        if (fixture.wait_for(0s) == std::future_status::ready) fixture.get();
        throw std::runtime_error("The isolated fixture pipe did not start");
    }
    std::vector<std::uint8_t> observed_services;
    std::promise<bool> recovered_pose;
    auto recovery = recovered_pose.get_future();
    auto worker = std::async(std::launch::async, [&] {
        auto previous_at = std::chrono::steady_clock::now();
        double previous_roll = 0;
        bool gap_observed = false;
        const auto run_bridge = [&](bool reopen_silent_channel) {
            tracker::bridge(0xaabbccddeeffULL, axes, 20, stop.get(), [&](const tracker::Update& update) {
                if (observed_services.empty() || observed_services.back() != update.service)
                    observed_services.push_back(update.service);
            }, &controls, {}, [&](const std::array<double, 6>& pose) {
                const auto now = std::chrono::steady_clock::now();
                if (simulate_gap && !gap_observed && now - previous_at > 1s) {
                    if (std::abs(previous_roll) > 10) {
                        recovered_pose.set_value(std::abs(pose[5] - previous_roll) < 0.1 && now - previous_at < 2s);
                        gap_observed = true;
                    }
                }
                previous_at = now;
                previous_roll = pose[5];
            }, 16, reopen_silent_channel);
        };
        try {
            if (silent_first) {
                try {
                    run_bridge(true);
                    throw std::runtime_error("The silent initial channel was left running");
                } catch (const tracker::PoseUnavailable& e) {
                    if (e.reason != tracker::PoseUnavailable::Reason::reopen_channel)
                        throw std::runtime_error("The initial channel did not request a fresh AAP session");
                }
                if (WaitForSingleObject(stop.get(), 2000) == WAIT_OBJECT_0) return;
            }
            run_bridge(false);
        } catch (const tracker::Cancelled&) {}
    });
    try {
        check_formats(binary, json, service, 16s);
        controls.apply_udp({telemetry::OutputMode::dual_stream, new_binary.port(), new_json.port()});
        check_formats(new_binary, new_json, service, 1s);
        binary.check_inactive();
        json.check_inactive();
        controls.apply_udp({telemetry::OutputMode::json_stream, new_binary.port(), new_json.port()});
        new_binary.check_inactive();
        const auto packet = new_json.receive(1s);
        if (!packet.starts_with("{\"app\":\"PodMotion\",")) throw std::runtime_error("JSON-only output stopped");
        if (simulate_gap && (recovery.wait_for(4s) != std::future_status::ready || !recovery.get()))
            throw std::runtime_error("Sampling did not resume at the same off-center pose after a gap");
    } catch (...) {
        SetEvent(stop.get());
        worker.get();
        throw;
    }
    SetEvent(stop.get());
    worker.get();
    fixture.get();
    if (!std::equal(observed_services.begin(), observed_services.end(), expected_services.begin(), expected_services.end()))
        throw std::runtime_error("Unexpected SensorDataWX service probe order");
}

void check_unread_status(const std::wstring& name) {
    radio::Link link;
    const radio::AapPipe server(link);
    const HANDLE client = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                      OPEN_EXISTING, 0, nullptr);
    if (client == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot open fixture pipe");
    const std::array<std::uint8_t, 10> invalid_address{'A', 'P'};
    DWORD bytes = 0;
    // Keep the peer open without consuming the error. The instance must
    // accept another connection without waiting for this peer to close.
    const bool released = WriteFile(client, invalid_address.data(), invalid_address.size(), &bytes, nullptr) &&
                          bytes == invalid_address.size() && WaitNamedPipeW(name.c_str(), 1500);
    CloseHandle(client);
    if (!released) throw std::runtime_error("Unread status blocked the next AAP client");
}

void check_telemetry_fixture() {
    const auto pipe_name = L"\\\\.\\pipe\\PodMotion.Test.Telemetry." + std::to_wstring(GetCurrentProcessId());
    if (!SetEnvironmentVariableW(L"PODMOTION_PIPE_NAME", pipe_name.c_str()) ||
        !SetEnvironmentVariableW(L"PODMOTION_ALLOW_USER_RELAY", L"1"))
        throw std::runtime_error("Could not set up the isolated fixture pipe");
    const Winsock winsock;
    check_unread_status(pipe_name);
    check_telemetry({16});
    check_telemetry({16, 15});
    check_telemetry({16, 15, 14});
    check_telemetry({16, 15, 14, 6});
    check_telemetry({16}, true);
    std::cout << "Silent first channel reopening, service fallback, dual UDP, live port changes and clean AAP shutdown passed\n";
}
}  // namespace

int main(int argc, char** argv) {
    std::uint8_t service = 16;
    if (argc == 3 && std::string_view(argv[1]) == "--service") {
        const int parsed = std::atoi(argv[2]);
        if (parsed == 6 || parsed == 14 || parsed == 15 || parsed == 16) service = static_cast<std::uint8_t>(parsed);
    }
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--check-telemetry") check_telemetry_fixture();
        else Earbuds{service}.run();
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
