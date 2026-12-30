// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <charconv>
#include <chrono>
#include <cwctype>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string_view>

#include "tracker.hpp"

namespace {
using Clock = std::chrono::steady_clock;
HANDLE interrupted = nullptr;

class Handle {
public:
    explicit Handle(HANDLE value) : value_(value) {}
    ~Handle() { if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const { return value_; }
private:
    HANDLE value_;
};

BOOL WINAPI on_console_event(DWORD event) {
    if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
    SetEvent(interrupted);
    return TRUE;
}

std::uint64_t parse_address(std::wstring_view input) {
    std::string digits;
    for (wchar_t ch : input) {
        if (ch == L':' || ch == L'-') continue;
        if (ch > 0x7f) throw std::runtime_error("Use a Bluetooth address such as AA:BB:CC:DD:EE:FF.");
        digits.push_back(static_cast<char>(ch));
    }
    std::uint64_t address = 0;
    auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), address, 16);
    if (digits.size() != 12 || error != std::errc{} || end != digits.data() + digits.size() || !address)
        throw std::runtime_error("Use a Bluetooth address such as AA:BB:CC:DD:EE:FF.");
    return address;
}

void list_devices() {
    const auto devices = tracker::devices();
    if (devices.empty()) std::cout << "No paired Bluetooth Classic device found. Connect your AirPods first.\n";
    for (const auto& device : devices) {
        const auto count = WideCharToMultiByte(CP_UTF8, 0, device.name.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string name(static_cast<std::size_t>(count), '\0');
        if (count) WideCharToMultiByte(CP_UTF8, 0, device.name.c_str(), -1, name.data(), count, nullptr, nullptr);
        std::cout << std::hex << std::uppercase << std::setfill('0') << std::setw(12)
                  << device.address << std::dec << std::setfill(' ')
                  << "  " << (device.connected ? "connected     " : "disconnected  ")
                  << name.c_str() << '\n';
    }
}

int probe(std::uint64_t address, int seconds, std::uint8_t service, bool csv, HANDLE stop) {
    tracker::Stream stream(address, service, stop);
    auto& status = csv ? std::clog : std::cout;
    status << "AAP opened using PodMotion WinUSB relay"
           << ". Keep the AirPods in your ears, then turn left/right, look up/down, and tilt.\n"
           << "Request: service " << unsigned(service) << ", 50 Hz target, " << seconds << " s.\n" << std::flush;
    if (csv) std::cout << "elapsed_s,service,x,y,z,w\n" << std::fixed << std::setprecision(6);
    std::array<std::uint8_t, 8192> buffer{};
    std::array<std::size_t, 17> per_service{};
    std::array<std::optional<motion::Rotation>, 17> first_by_service{};
    std::size_t aap_packets = 0, sample_count = 0;
    double max_change = 0;
    std::optional<motion::Rotation> latest;
    std::optional<Clock::time_point> first_sample_at, last_sample_at;
    Clock::duration longest_sample_gap{};
    const auto start = Clock::now();
    const auto until = start + std::chrono::seconds(seconds);
    auto next_status = start + std::chrono::seconds(1);
    const auto print_status = [&] {
        status << "AAP packets: " << aap_packets << ", pose samples: " << sample_count;
        if (latest) status << std::fixed << std::setprecision(3) << ", sensor quaternion (x,y,z,w): "
                           << latest->x << ", " << latest->y << ", " << latest->z << ", " << latest->w
                           << ", max change: " << std::setprecision(1) << max_change << " deg";
        status << '\n' << std::flush;
    };
    std::size_t remotehid_samples = 0;
    std::optional<motion::Rotation> first_remotehid{};
    while (Clock::now() < until) {
        const auto packet = stream.receive(buffer, 250);
        if (!packet.empty()) {
            ++aap_packets;
            if (const auto rh = motion::find_remotehid_devmotion6(packet); rh && !stream.remotehid_active()) {
                stream.enable_remotehid(*rh);
                status << "RemoteHID devmotion6 detected (device " << unsigned(rh->device_id)
                       << ", side " << unsigned((rh->side_flag >> 1) & 1u) << "); streaming requested.\n" << std::flush;
            }
            for (const auto& rotation : motion::decode(packet)) {
                ++sample_count;
                if (rotation.service == motion::remotehid_service_marker) {
                    ++remotehid_samples;
                    if (!first_remotehid) first_remotehid = rotation;
                    max_change = std::max(max_change, motion::separation_deg(*first_remotehid, rotation));
                } else if (rotation.service < per_service.size()) {
                    ++per_service[rotation.service];
                    auto& first = first_by_service[rotation.service];
                    if (!first) first = rotation;
                    max_change = std::max(max_change, motion::separation_deg(*first, rotation));
                }
                latest = rotation;
                const auto received_at = Clock::now();
                if (!first_sample_at) first_sample_at = received_at;
                if (last_sample_at) longest_sample_gap = std::max(longest_sample_gap, received_at - *last_sample_at);
                last_sample_at = received_at;
                if (csv) {
                    std::cout << std::chrono::duration<double>(received_at - start).count() << ',' << rotation.service
                              << ',' << rotation.x << ',' << rotation.y << ',' << rotation.z << ',' << rotation.w << '\n';
                }
            }
        }
        if (Clock::now() >= next_status) {
            print_status();
            next_status = Clock::now() + std::chrono::seconds(1);
        }
    }
    print_status();
    for (std::size_t id : {std::size_t(6), std::size_t(14), std::size_t(15), std::size_t(16)}) {
        if (id < per_service.size() && per_service[id]) status << "Service " << id << ": " << per_service[id] << " samples\n";
    }
    if (remotehid_samples) status << "RemoteHID (devmotion6): " << remotehid_samples << " samples\n";
    if (!sample_count) {
        std::cerr << "No supported pose reports decoded. AAP access alone does not confirm motion support.\n";
        return 2;
    }
    const double observed_seconds = std::chrono::duration<double>(*last_sample_at - *first_sample_at).count();
    const auto max_gap = std::max(longest_sample_gap, Clock::now() - *last_sample_at);
    status << "Observed pose span: " << observed_seconds << " s; longest arrival gap after first pose: "
           << std::chrono::duration_cast<std::chrono::milliseconds>(max_gap).count() << " ms.\n";
    if (sample_count < 20 || max_change < 5 || observed_seconds < seconds * 0.75 || max_gap > std::chrono::seconds(1)) {
        std::cerr << "Pose frames arrived; repeat while moving to verify a sustained, changing stream.\n";
        return 3;
    }
    status << "Changing pose frames detected. Axis mapping and long-session behaviour still need validation.\n";
    return 0;
}

int bridge(std::uint64_t address, const head_pose::Axes& axes, int seconds, HANDLE stop) {
    std::optional<tracker::State> previous;
    const auto sent = tracker::bridge(address, axes, seconds, stop, [&](const tracker::Update& update) {
        if (previous == update.state) return;
        if (update.state == tracker::State::centering)
            std::cout << "UDP 127.0.0.1:4242. Look straight ahead while the stream settles.\n";
        else if (update.state == tracker::State::waiting)
            std::cout << "Pose interrupted. Waiting for data.\n";
        else
            std::cout << "Centered. Streaming poses over UDP.\n";
        std::cout << std::flush;
        previous = update.state;
    });
    std::cout << "Sent " << sent << " pose packets.\n";
    return sent ? 0 : 2;
}

int inspect_aap(std::uint64_t address, int seconds, std::uint8_t service, HANDLE stop) {
    tracker::Stream stream(address, service, stop);
    std::cout << "AAP inspect opened (service " << unsigned(service) << ", " << seconds
              << " s). Keep AirPods worn in both ears.\n" << std::flush;
    std::array<std::uint8_t, 8192> buffer{};
    std::size_t total = 0, sensor_packets = 0, decoded = 0;
    const auto until = Clock::now() + std::chrono::seconds(seconds);
    while (Clock::now() < until) {
        const auto packet = stream.receive(buffer, 250);
        if (packet.empty()) continue;
        ++total;
        if (const auto rh = motion::find_remotehid_devmotion6(packet); rh && !stream.remotehid_active()) {
            stream.enable_remotehid(*rh);
            std::cout << "  -> RemoteHID devmotion6 discovered (dev=" << unsigned(rh->device_id)
                      << ", side=" << unsigned((rh->side_flag >> 1) & 1u) << "); SetReport sent.\n" << std::flush;
        }
        const auto decoded_now = motion::decode(packet);
        decoded += decoded_now.size();
        const std::uint16_t opcode = packet.size() >= 6
            ? static_cast<std::uint16_t>(packet[4] | (std::uint16_t(packet[5]) << 8))
            : 0u;
        if (opcode == 0x0017) ++sensor_packets;
        if (total > 48 && opcode != 0x0017) continue;
        if (opcode == 0x0017 && sensor_packets > 12) continue;

        std::cout << "pkt #" << total << " len=" << packet.size()
                  << " op=0x" << std::hex << std::setfill('0') << std::setw(4) << opcode << std::dec;
        if (opcode == 0x0006 && packet.size() >= 8) {
            std::cout << " ear=0x" << std::hex << std::setw(2) << unsigned(packet[6])
                      << ",0x" << std::setw(2) << unsigned(packet[7]) << std::dec;
        } else if (opcode == 0x0004) {
            std::cout << " [battery]";
        } else if (opcode == 0x0017 && packet.size() >= 12) {
            std::cout << " sub=";
            for (std::size_t i = 6; i < 12; ++i) {
                std::cout << (i > 6 ? " " : "") << std::hex << std::setw(2) << unsigned(packet[i]);
            }
            std::cout << std::dec;
            if (packet.size() >= 16 &&
                std::equal(std::begin(motion::remotehid_header), std::end(motion::remotehid_header), packet.begin())) {
                const auto body_len = std::size_t(packet[10] | (unsigned(packet[11]) << 8));
                if (body_len >= 4 && body_len <= packet.size() - 12) {
                    const auto body = packet.subspan(12, body_len);
                    std::cout << " [RemoteHID v=" << unsigned(body[0]) << " gen=" << unsigned(body[1])
                              << " side=" << unsigned((body[3] >> 1) & 1u);
                    for (std::size_t pos = 4; pos + 4 <= body.size();) {
                        const auto h = motion::u32(body.subspan(pos, 4));
                        const unsigned dev_id = h & 0x3fu;
                        const std::size_t sub_len = (h >> 7) & 0x3ffu;
                        const unsigned kind = (h >> 17) & 0x7u;
                        const unsigned ts = (h >> 20) & 1u;
                        const unsigned resp = (h >> 21) & 1u;
                        if (sub_len < 4 || sub_len > body.size() - pos) break;
                        std::cout << " sub(dev=" << dev_id << ",k=" << kind << ",len=" << sub_len
                                  << ",ts=" << ts << ",r=" << resp << ")";
                        pos += sub_len;
                    }
                    if (!decoded_now.empty()) std::cout << " decoded=" << decoded_now.size();
                    std::cout << "]";
                }
            } else {
                motion::Bytes body = packet.subspan(12);
                int field_count = 0;
                while (!body.empty() && field_count < 10) {
                    const auto f = motion::read_field(body);
                    if (!f) { std::cout << " [pb-err rem=" << body.size() << "]"; break; }
                    ++field_count;
                    std::cout << " f" << f->number << "(w" << f->wire << ")=";
                    if (f->wire == 0) {
                        std::cout << f->value;
                    } else if (f->wire == 2) {
                        std::cout << "len(" << f->bytes.size() << ")";
                        if (f->number == 3 || f->number == 4 || f->number == 8 || f->number == 9) {
                            motion::Bytes nested = f->bytes;
                            if (f->number == 9 && nested.size() <= 8) {
                                std::cout << "[";
                                for (std::size_t b = 0; b < nested.size(); ++b) {
                                    std::cout << (b ? " " : "") << std::hex << std::setw(2) << unsigned(nested[b]);
                                }
                                std::cout << std::dec << "]";
                            } else {
                                std::cout << "{";
                                int nf_count = 0;
                                while (!nested.empty() && nf_count < 6) {
                                    const auto nf = motion::read_field(nested);
                                    if (!nf) break;
                                    if (nf_count++) std::cout << ",";
                                    std::cout << "f" << nf->number << "(w" << nf->wire << ")=";
                                    if (nf->wire == 0) std::cout << nf->value;
                                    else if (nf->wire == 2) {
                                        std::cout << "len(" << nf->bytes.size() << ")";
                                        if (nf->bytes.size() >= 10) {
                                            std::cout << "[";
                                            for (std::size_t b = 0; b < std::min<std::size_t>(nf->bytes.size(), 12); ++b) {
                                                std::cout << (b ? " " : "") << std::hex << std::setw(2) << unsigned(nf->bytes[b]);
                                            }
                                            std::cout << std::dec << "]";
                                        }
                                    } else std::cout << "?";
                                }
                                std::cout << "}";
                            }
                        }
                    } else {
                        std::cout << "?";
                    }
                }
            }
        }
        std::cout << '\n' << std::flush;
    }
    std::cout << "Summary: total_aap=" << total << ", sensor_0x0017=" << sensor_packets
              << ", decoded_poses=" << decoded << '\n' << std::flush;
    return decoded ? 0 : 2;
}

int scan_services(std::uint64_t address, HANDLE stop) {
    tracker::Stream stream(address, 16, stop);
    std::cout << "Scanning SensorDataWX services 1..31 (keep AirPods worn in both ears)...\n" << std::flush;
    std::array<std::uint8_t, 8192> buffer{};

    const auto drain_until = [&](Clock::time_point deadline, std::size_t& s_pkts, std::string& sample_note) {
        while (Clock::now() < deadline) {
            const auto packet = stream.receive(buffer, 150);
            if (packet.empty() || packet.size() < 6) continue;
            const std::uint16_t opcode = static_cast<std::uint16_t>(packet[4] | (std::uint16_t(packet[5]) << 8));
            if (opcode == 0x0006 && packet.size() >= 8 && sample_note.empty()) {
                std::ostringstream ear;
                ear << "ear=0x" << std::hex << std::setfill('0') << std::setw(2) << unsigned(packet[6])
                    << ",0x" << std::setw(2) << unsigned(packet[7]);
                std::cout << "  [" << ear.str() << "]\n" << std::flush;
            }
            if (opcode != 0x0017 || packet.size() < 12) continue;
            ++s_pkts;
            if (sample_note.empty() || packet.size() > 32) {
                std::ostringstream note;
                note << "len=" << packet.size();
                motion::Bytes body = packet.subspan(12);
                int fields = 0;
                while (!body.empty() && fields < 6) {
                    const auto f = motion::read_field(body);
                    if (!f) break;
                    ++fields;
                    note << " f" << f->number << "=";
                    if (f->wire == 0) note << f->value;
                    else if (f->wire == 2) {
                        note << "len(" << f->bytes.size() << ")";
                        if (f->bytes.size() <= 8) {
                            note << "[";
                            for (std::size_t b = 0; b < f->bytes.size(); ++b) {
                                note << (b ? " " : "") << std::hex << std::setfill('0') << std::setw(2)
                                     << unsigned(f->bytes[b]);
                            }
                            note << std::dec << "]";
                        } else if (f->number == 3 || f->number == 4 || f->number == 8) {
                            motion::Bytes nested = f->bytes;
                            note << "{";
                            int nf_n = 0;
                            while (!nested.empty() && nf_n < 4) {
                                const auto nf = motion::read_field(nested);
                                if (!nf) break;
                                if (nf_n++) note << ",";
                                note << "f" << nf->number << "=";
                                if (nf->wire == 0) note << nf->value;
                                else if (nf->wire == 2) {
                                    note << "len(" << nf->bytes.size() << ")[";
                                    for (std::size_t b = 0; b < std::min<std::size_t>(nf->bytes.size(), 10); ++b) {
                                        note << (b ? " " : "") << std::hex << std::setfill('0') << std::setw(2)
                                             << unsigned(nf->bytes[b]);
                                    }
                                    note << std::dec << "]";
                                } else note << "?";
                            }
                            note << "}";
                        }
                    } else note << "?";
                }
                if (sample_note.empty() || packet.size() > 32) sample_note = note.str();
            }
        }
    };

    std::size_t init_s = 0;
    std::string init_note;
    drain_until(Clock::now() + std::chrono::milliseconds(900), init_s, init_note);
    if (init_s) std::cout << "init(svc=16): 0x0017_pkts=" << init_s << " " << init_note << '\n' << std::flush;

    std::size_t streaming_hits = 0;
    for (std::uint8_t svc = 1; svc <= 31; ++svc) {
        stream.select_service(svc);
        std::size_t s_pkts = 0;
        std::string note;
        drain_until(Clock::now() + std::chrono::milliseconds(650), s_pkts, note);
        if (s_pkts >= 4) ++streaming_hits;
        if (s_pkts > 0) {
            std::cout << "svc=" << std::setw(2) << std::setfill(' ') << unsigned(svc)
                      << "  0x0017_pkts=" << std::setw(3) << s_pkts
                      << (s_pkts >= 4 ? "  [STREAMING] " : "  ") << note << '\n' << std::flush;
        }
    }
    std::cout << "Scan complete. Streaming services found: " << streaming_hits << '\n' << std::flush;
    return streaming_hits ? 0 : 2;
}

int imu_csv(std::uint64_t address, int seconds, std::uint8_t service, HANDLE stop) {
    tracker::Stream stream(address, service, stop);
    std::clog << "IMU CSV capture started (service " << unsigned(service) << ", " << seconds << " s).\n"
              << "Suggested 20 s test sequence:\n"
              << "  0-4 s : Hold still facing forward (bias & noise floor)\n"
              << "  4-9 s : Lean forward ~15 cm, hold 2 s, then lean back & hold 2 s\n"
              << "  9-14 s: Shift left ~10 cm, hold 2 s, then return & hold 2 s\n"
              << " 14-20 s: Keep torso still, turn head left/right +-60 deg twice (lever-arm test)\n"
              << std::flush;
    std::cout << "elapsed_s,service,ts1,ts2,qx,qy,qz,qw,f26x,f26y,f26z,f32x,f32y,f32z,ax,ay,az,gx,gy,gz\n"
              << std::fixed << std::setprecision(6);
    std::array<std::uint8_t, 8192> buffer{};
    std::size_t sample_count = 0;
    const auto start = Clock::now();
    const auto until = start + std::chrono::seconds(seconds);
    auto next_tick = start + std::chrono::seconds(1);
    while (Clock::now() < until) {
        const auto packet = stream.receive(buffer, 200);
        if (!packet.empty()) {
            const auto received_at = Clock::now();
            const double elapsed = std::chrono::duration<double>(received_at - start).count();
            for (const auto& frame : motion::decode_imu_frames(packet)) {
                ++sample_count;
                std::cout << elapsed << ',' << frame.rotation.service << ','
                          << frame.ts1 << ',' << frame.ts2 << ','
                          << frame.rotation.x << ',' << frame.rotation.y << ','
                          << frame.rotation.z << ',' << frame.rotation.w << ','
                          << frame.f26[0] << ',' << frame.f26[1] << ',' << frame.f26[2] << ','
                          << frame.f32[0] << ',' << frame.f32[1] << ',' << frame.f32[2] << ','
                          << frame.user_accel[0] << ',' << frame.user_accel[1] << ',' << frame.user_accel[2] << ','
                          << frame.gravity[0] << ',' << frame.gravity[1] << ',' << frame.gravity[2] << '\n';
            }
        }
        const auto now = Clock::now();
        if (now >= next_tick) {
            const auto sec = std::chrono::duration_cast<std::chrono::seconds>(now - start).count();
            const char* cue = sec < 4 ? "HOLD STILL"
                            : sec < 9 ? "LEAN FORWARD ~15cm -> HOLD -> RETURN"
                            : sec < 14 ? "SHIFT LEFT ~10cm -> HOLD -> RETURN"
                            : "PURE HEAD TURN LEFT/RIGHT +-60deg";
            std::clog << "[" << std::setw(2) << sec << "s/" << seconds << "s] samples=" << sample_count
                      << "  |  " << cue << '\n' << std::flush;
            next_tick = now + std::chrono::seconds(1);
        }
    }
    std::cout << std::flush;
    std::clog << "Capture complete. Total IMU frames: " << sample_count << '\n' << std::flush;
    return sample_count ? 0 : 2;
}

void usage() {
    std::cout << "PodMotionProbe.exe list\n"
              << "PodMotionProbe.exe probe ADDRESS [SECONDS] [SERVICE_ID] [--csv]\n"
              << "PodMotionProbe.exe probe-radio ADDRESS [SECONDS] [SERVICE_ID] [--csv]\n"
              << "PodMotionProbe.exe imu-csv ADDRESS [SECONDS] [SERVICE_ID]\n"
              << "PodMotionProbe.exe inspect ADDRESS [SECONDS] [SERVICE_ID]\n"
              << "PodMotionProbe.exe scan ADDRESS\n"
              << "SECONDS defaults to 20 (1-120). SERVICE_ID defaults to 16 (1-31 for inspect; 6, 14, 15, or 16 for probe).\n"
              << "--csv writes decoded samples to stdout and status to stderr.\n"
              << "PodMotionProbe.exe bridge ADDRESS CALIBRATION_FILE [SECONDS]\n"
              << "The bridge runs until Ctrl+C unless SECONDS is set.\n";
}

int number(std::wstring_view input) {
    std::string ascii;
    for (wchar_t ch : input) {
        if (ch > 0x7f) throw std::runtime_error("Expected a decimal number.");
        ascii.push_back(static_cast<char>(ch));
    }
    int value = 0;
    auto [end, error] = std::from_chars(ascii.data(), ascii.data() + ascii.size(), value);
    if (error != std::errc{} || end != ascii.data() + ascii.size())
        throw std::runtime_error("Expected a decimal number.");
    return value;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetConsoleOutputCP(CP_UTF8);
    try {
        const std::wstring_view command = argc > 1 ? argv[1] : L"--help";
        if (command == L"--help" && argc <= 2) { usage(); return 0; }
        if (command == L"list" && argc == 2) { list_devices(); return 0; }
        const bool probing = command == L"probe" || command == L"probe-radio";
        const bool imu_logging = command == L"imu-csv";
        const bool inspecting = command == L"inspect";
        const bool scanning = command == L"scan";
        const bool csv = probing && argc >= 4 && std::wstring_view(argv[argc - 1]) == L"--csv";
        if (csv) --argc;
        const bool bridging = command == L"bridge";
        if ((!bridging && !probing && !imu_logging && !inspecting && !scanning) ||
            (scanning && argc != 3) ||
            (!scanning && (argc < (bridging ? 4 : 3) || argc > 5))) { usage(); return 64; }
        const auto address = parse_address(argv[2]);
        const int seconds = bridging ? (argc == 5 ? number(argv[4]) : 0)
                                     : (argc >= 4 ? number(argv[3]) : (inspecting ? 8 : 20));
        const int service = !bridging && !scanning && argc >= 5 ? number(argv[4]) : 16;
        if ((bridging && argc == 5 && (seconds < 1 || seconds > 3600)) ||
            ((probing || imu_logging) &&
             (seconds < 1 || seconds > 120 || !motion::valid_sensor_service(static_cast<std::uint8_t>(service)))) ||
            (inspecting && (seconds < 1 || seconds > 120 || service < 1 || service > 31))) {
            usage();
            return 64;
        }
        Handle stop(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!stop.get()) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Creating the interrupt event failed");
        interrupted = stop.get();
        if (!SetConsoleCtrlHandler(on_console_event, TRUE))
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Cannot register Ctrl+C");
        struct RemoveHandler { ~RemoveHandler() { SetConsoleCtrlHandler(on_console_event, FALSE); } } remove_handler;
        if (bridging) return bridge(address, tracker::load_axes(std::filesystem::path(argv[3])), seconds, stop.get());
        if (scanning) return scan_services(address, stop.get());
        if (inspecting) return inspect_aap(address, seconds, static_cast<std::uint8_t>(service), stop.get());
        if (imu_logging) return imu_csv(address, seconds, static_cast<std::uint8_t>(service), stop.get());
        return probe(address, seconds, static_cast<std::uint8_t>(service), csv, stop.get());
    } catch (const tracker::Cancelled&) {
        std::cerr << "Stopped.\n";
        return 130;
    } catch (const std::system_error& e) {
        std::cerr << e.what() << " (Win32 " << e.code().value() << ")\n";
        return 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
