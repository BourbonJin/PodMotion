#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <charconv>
#include <chrono>
#include <cwctype>
#include <iomanip>
#include <iostream>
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
    while (Clock::now() < until) {
        const auto packet = stream.receive(buffer, 250);
        if (!packet.empty()) {
            ++aap_packets;
            for (const auto& rotation : motion::decode(packet)) {
                ++sample_count;
                ++per_service[rotation.service];
                auto& first = first_by_service[rotation.service];
                if (!first) first = rotation;
                latest = rotation;
                max_change = std::max(max_change, motion::separation_deg(*first, rotation));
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
    for (std::size_t id : {6, 14, 16}) if (per_service[id]) status << "Service " << id << ": " << per_service[id] << " samples\n";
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

void usage() {
    std::cout << "PodMotionProbe.exe list\n"
              << "PodMotionProbe.exe probe ADDRESS [SECONDS] [SERVICE_ID] [--csv]\n"
              << "PodMotionProbe.exe probe-radio ADDRESS [SECONDS] [SERVICE_ID] [--csv]\n"
              << "SECONDS defaults to 20 (1-120). SERVICE_ID defaults to 16 (6, 14, or 16).\n"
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
        const bool csv = probing && argc >= 4 && std::wstring_view(argv[argc - 1]) == L"--csv";
        if (csv) --argc;
        const bool bridging = command == L"bridge";
        if ((!bridging && !probing) || argc < (bridging ? 4 : 3) || argc > 5) { usage(); return 64; }
        const auto address = parse_address(argv[2]);
        const int seconds = bridging ? (argc == 5 ? number(argv[4]) : 0) : (argc >= 4 ? number(argv[3]) : 20);
        const int service = !bridging && argc >= 5 ? number(argv[4]) : 16;
        if ((bridging && argc == 5 && (seconds < 1 || seconds > 3600)) ||
            (!bridging && (seconds < 1 || seconds > 120 || (service != 6 && service != 14 && service != 16)))) {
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
