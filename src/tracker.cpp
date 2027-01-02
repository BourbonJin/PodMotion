// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <aclapi.h>
#include <bluetoothapis.h>

#include <bit>
#include <chrono>
#include <cmath>
#include <deque>
#include <fstream>
#include <limits>

#include "aap_requests.hpp"
#include "inertial_6dof.hpp"
#include "radio_pipe.hpp"
#include "sensor_service.hpp"
#include "tracker.hpp"
#include "yaw_drift.hpp"

namespace tracker {
namespace {
using Clock = std::chrono::steady_clock;

std::uint32_t sanitize_interval_us(std::uint32_t interval_us) noexcept {
    if (interval_us < high_refresh_sample_interval_us || interval_us > 100'000u) {
        return default_sample_interval_us;
    }
    return interval_us;
}

[[noreturn]] void system_error(const char* operation, DWORD code) {
    throw std::system_error(static_cast<int>(code), std::system_category(), operation);
}

bool allow_user_relay() {
#if defined(PODMOTION_TEST_RELAY) && PODMOTION_TEST_RELAY
    wchar_t value[8]{};
    const DWORD length = GetEnvironmentVariableW(L"PODMOTION_ALLOW_USER_RELAY", value, static_cast<DWORD>(std::size(value)));
    return length == 1 && value[0] == L'1';
#else
    return false;
#endif
}

void verify_pipe_owner(HANDLE pipe) {
    if (allow_user_relay()) return;
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const DWORD status = GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION,
                                         &owner, nullptr, nullptr, nullptr, &descriptor);
    if (status != ERROR_SUCCESS) system_error("Cannot verify the PodMotion relay pipe owner", status);
    const bool trusted = owner && (IsWellKnownSid(owner, WinLocalSystemSid) ||
                                   IsWellKnownSid(owner, WinBuiltinAdministratorsSid));
    LocalFree(descriptor);
    if (!trusted) system_error("The PodMotion relay pipe is not owned by the system service", ERROR_ACCESS_DENIED);
}

template <class Issue>
DWORD wait_io(HANDLE channel, HANDLE io_event, const char* operation, DWORD timeout_ms, HANDLE cancel, Issue issue) {
    ResetEvent(io_event);
    OVERLAPPED overlapped{};
    overlapped.hEvent = io_event;
    DWORD received = 0;
    const BOOL complete = issue(&received, &overlapped);
    if (complete) return received;
    const DWORD error = GetLastError();
    if (error != ERROR_IO_PENDING) system_error(operation, error);

    HANDLE events[] = {io_event, cancel};
    const DWORD result = WaitForMultipleObjects(cancel ? 2 : 1, events, FALSE, timeout_ms);
    if (result == WAIT_OBJECT_0) {
        if (!GetOverlappedResult(channel, &overlapped, &received, FALSE)) system_error(operation, GetLastError());
        return received;
    }
    const DWORD wait_error = GetLastError();
    CancelIoEx(channel, &overlapped);
    const BOOL finished = GetOverlappedResult(channel, &overlapped, &received, TRUE);
    if (result == WAIT_OBJECT_0 + 1) throw Cancelled{};
    if (result == WAIT_TIMEOUT && finished) return received;
    if (result == WAIT_TIMEOUT) return 0;
    system_error("Waiting for AAP I/O failed", wait_error);
}

DWORD exchange(HANDLE pipe, HANDLE io_event, void* buffer, DWORD size, bool write, DWORD timeout_ms, HANDLE cancel) {
    return wait_io(pipe, io_event, write ? "Pipe write failed" : "Pipe read failed", timeout_ms, cancel,
        [&](DWORD* bytes, OVERLAPPED* overlapped) {
            return write ? WriteFile(pipe, buffer, size, bytes, overlapped) : ReadFile(pipe, buffer, size, bytes, overlapped);
        });
}

void send(HANDLE pipe, HANDLE io_event, motion::Bytes bytes, HANDLE cancel) {
    const auto size = static_cast<DWORD>(bytes.size());
    if (exchange(pipe, io_event, const_cast<std::uint8_t*>(bytes.data()), size, true, 1500, cancel) != size)
        system_error("Timed out writing an AAP request", ERROR_SEM_TIMEOUT);
}

std::uint32_t little32(motion::Bytes data) {
    return data[0] | (std::uint32_t(data[1]) << 8) | (std::uint32_t(data[2]) << 16) |
           (std::uint32_t(data[3]) << 24);
}

void wait_or_cancel(HANDLE stop, DWORD milliseconds) {
    if (WaitForSingleObject(stop, milliseconds) == WAIT_OBJECT_0) throw Cancelled{};
}

void open_channel(HANDLE pipe, HANDLE io_event, std::uint64_t address, HANDLE stop) {
    std::array<std::uint8_t, 10> handshake{'A', 'P'};
    for (unsigned i = 0; i < 8; ++i) handshake[i + 2] = static_cast<std::uint8_t>(address >> (8 * i));
    send(pipe, io_event, handshake, stop);

    std::array<std::uint8_t, 32> reply{};
    const auto received = exchange(pipe, io_event, reply.data(), static_cast<DWORD>(reply.size()), false, 7500, stop);
    if (!received) system_error("Timed out opening the WinUSB AAP channel", ERROR_SEM_TIMEOUT);
    if (received != 5 || reply[0] != 2)
        throw std::runtime_error("No valid AAP open reply from the WinUSB relay.");
    const auto error = little32(motion::Bytes(reply).subspan(1, 4));
    if (error != 0) system_error("WinUSB relay could not open the AAP channel", error);
}

class UdpOutput {
public:
    UdpOutput() {
        WSADATA data{};
        const int startup_error = WSAStartup(MAKEWORD(2, 2), &data);
        if (startup_error) system_error("Cannot initialize UDP", startup_error);
        socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (socket_ == INVALID_SOCKET) {
            const int error = WSAGetLastError();
            WSACleanup();
            system_error("Cannot create the UDP telemetry socket", error);
        }
        u_long nonblocking = 1;
        if (ioctlsocket(socket_, FIONBIO, &nonblocking) == SOCKET_ERROR) {
            const int error = WSAGetLastError();
            closesocket(socket_);
            WSACleanup();
            system_error("Cannot make UDP telemetry nonblocking", error);
        }
        loopback_ = htonl(INADDR_LOOPBACK);
    }
    ~UdpOutput() { closesocket(socket_); WSACleanup(); }
    UdpOutput(const UdpOutput&) = delete;
    UdpOutput& operator=(const UdpOutput&) = delete;

    int emit(const telemetry::UdpConfig& cfg, const telemetry::FramePacket& frame) const noexcept {
        int error = 0;
        if (telemetry::sends_opentrack_binary(cfg.mode)) {
            const int err = send_datagram(cfg.opentrack_port,
                                          reinterpret_cast<const char*>(frame.opentrack_pose.data()),
                                          6 * sizeof(double));
            if (err != 0) error = err;
        }
        if (telemetry::sends_json_stream(cfg.mode)) {
            std::array<char, 512> json_buf{};
            const std::size_t n = telemetry::format_json_packet(frame, json_buf);
            if (n > 0) {
                const int err = send_datagram(cfg.json_port, json_buf.data(), static_cast<int>(n));
                if (err != 0 && error == 0) error = err;
            } else if (!error) {
                error = WSAEMSGSIZE;
            }
        }
        return error;
    }

private:
    int send_datagram(std::uint16_t port, const char* bytes, int length) const noexcept {
        static_assert(std::endian::native == std::endian::little);
        static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
        sockaddr_in target{};
        target.sin_family = AF_INET;
        target.sin_port = htons(port);
        target.sin_addr.s_addr = loopback_;
        if (sendto(socket_, bytes, length, 0,
                   reinterpret_cast<const sockaddr*>(&target), sizeof(target)) == SOCKET_ERROR) {
            return WSAGetLastError();
        }
        return 0;
    }

    SOCKET socket_;
    ULONG loopback_ = 0;
};

}  // namespace

std::vector<Device> devices() {
    BLUETOOTH_DEVICE_SEARCH_PARAMS parameters{};
    parameters.dwSize = sizeof(parameters);
    parameters.fReturnAuthenticated = TRUE;
    parameters.fReturnRemembered = TRUE;
    parameters.fReturnConnected = TRUE;
    BLUETOOTH_DEVICE_INFO info{};
    info.dwSize = sizeof(info);
    const auto found = BluetoothFindFirstDevice(&parameters, &info);
    if (!found) {
        const DWORD error = GetLastError();
        if (error == ERROR_NO_MORE_ITEMS) return {};
        system_error("Unable to enumerate Bluetooth Classic devices", error);
    }
    struct Search {
        HBLUETOOTH_DEVICE_FIND handle;
        ~Search() { BluetoothFindDeviceClose(handle); }
    } search{found};

    std::vector<Device> result;
    do {
        result.push_back({info.Address.ullLong, info.szName, info.fConnected != FALSE});
    } while (BluetoothFindNextDevice(search.handle, &info));
    return result;
}

Stream::Stream(std::uint64_t address, std::uint8_t service, HANDLE stop, std::uint32_t interval_us)
    : stop_(stop), control_(service) {
    rate_.request(sanitize_interval_us(interval_us));
    const auto pipe_name = active_radio_pipe();
    io_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!io_event_) system_error("Creating an AAP completion event failed", GetLastError());

    channel_ = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (channel_ == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        CloseHandle(io_event_);
        system_error("Cannot open the PodMotion radio relay", error == ERROR_PIPE_BUSY ? ERROR_BUSY : error);
    }
    try {
        verify_pipe_owner(channel_);
        DWORD mode = PIPE_READMODE_MESSAGE;
        if (!SetNamedPipeHandleState(channel_, &mode, nullptr, nullptr)) system_error("Cannot select message mode", GetLastError());
        open_channel(channel_, io_event_, address, stop_);

        send_packet(aap::hello, stop_);
        wait_or_cancel(stop_, 300);
        send_packet(aap::features, stop_);
        wait_or_cancel(stop_, 150);
        send_packet(aap::notifications, stop_);
        wait_or_cancel(stop_, 150);
        nudge_service();
    } catch (...) {
        CloseHandle(channel_);
        CloseHandle(io_event_);
        throw;
    }
}

Stream::~Stream() {
    try {
        send_packet(control_.request(0), nullptr);
    } catch (const std::exception&) { /* Closing the endpoint also releases the AAP channel. */ }
    CloseHandle(channel_);
    CloseHandle(io_event_);
}

void Stream::select_source(motion::SensorSource source) {
    if (control_.target() == source) return;
    control_.select(source, sampling().requested_interval_us, [&](motion::Bytes bytes) { send_packet(bytes, stop_); });
    rate_.sent(Clock::now());
}

void Stream::set_interval(std::uint32_t next_interval_us) {
    const auto clamped = sanitize_interval_us(next_interval_us);
    rate_.request(clamped);
    if (clamped != interval_us()) nudge_service();
}

void Stream::nudge_service(bool retry) {
    send_packet(control_.request(sampling().requested_interval_us), stop_);
    rate_.sent(Clock::now(), retry);
}

void Stream::request_remotehid_devices() {
    send_packet(control_.discover(), stop_);
}

void Stream::send_packet(motion::Bytes bytes, HANDLE cancel) {
    send(channel_, io_event_, bytes, cancel);
}

motion::Bytes Stream::receive(std::span<std::uint8_t> buffer, DWORD timeout_ms) {
    wait_or_cancel(stop_, 0);
    const DWORD n = exchange(channel_, io_event_, buffer.data(), static_cast<DWORD>(buffer.size()), false, timeout_ms, stop_);
    const auto packet = motion::Bytes(buffer).first(n);
    if (!packet.empty() && packet.front() == 1) {
        const auto* message = "WinUSB relay ended the AAP channel";
        if (packet.size() == 5) system_error(message, little32(packet.subspan(1, 4)));
        throw std::runtime_error(message);
    }
    return packet.size() > 1 && packet.front() == 0 ? packet.subspan(1) : motion::Bytes{};
}

head_pose::Axes load_axes(const std::filesystem::path& path) {
    std::ifstream file(path);
    return head_pose::parse_axes(file);
}

std::size_t bridge(std::uint64_t address, const head_pose::Axes& axes, int seconds, HANDLE stop,
                   const std::function<void(const Update&)>& report, Controls* controls,
                   const SampleHandler& sample, const PoseHandler& on_pose,
                   std::uint8_t preferred_service, bool reopen_silent_channel) {
    using namespace std::chrono_literals;
    const UdpOutput udp;
    auto now = Clock::now();
    motion::ServiceProbe probe(preferred_service, now);
    const auto initial_interval = controls
        ? controls->sample_interval_us.load(std::memory_order_relaxed)
        : default_sample_interval_us;
    Stream stream(address, probe.current(), stop, initial_interval);
    now = Clock::now();
    const auto session_origin = now;
    probe = motion::ServiceProbe(preferred_service, now);
    const auto until = seconds ? now + std::chrono::seconds(seconds) : Clock::time_point::max();
    head_pose::EquatorStabilizer equator_stabilizer;
    std::optional<std::uint32_t> previous_ts1;
    head_pose::PoseContinuity continuity;
    head_pose::NeutralHold neutral_hold;
    std::optional<head_pose::Reference> center;
    std::optional<head_pose::Reference> preview_center;
    head_pose::YawDriftCompensator yaw_drift;
    inertial_6dof::Estimator translation_6dof;
    inertial_6dof::Mode last_translation_mode = inertial_6dof::Mode::off;
    auto previous_at = now;
    auto service_attempt_at = now;
    bool nudged_service = false;
    auto last_report = now;
    // Displayed rate counts decoded sensor frames over a 1 s sliding window. A 250 ms window
    // holds only 12-13 frames at 50 Hz, so it alternated between 48 and 52 Hz on its own, and
    // counting UDP packets hid frames the firmware batched into one AAP packet.
    std::size_t sensor_frames = 0;
    std::deque<std::pair<Clock::time_point, std::size_t>> rate_history;
    std::size_t consecutive_udp_errors = 0;
    bool was_holding_center = false;
    Update update{State::centering};
    update.sampling = stream.sampling();
    update.service = probe.current();
    report(update);

    std::array<std::uint8_t, 8192> buffer{};
    while (Clock::now() < until) {
        if (controls) {
            const auto sent_interval = stream.interval_us();
            stream.set_interval(controls->sample_interval_us.load(std::memory_order_relaxed));
            if (stream.interval_us() != sent_interval) {
                previous_ts1.reset();
                rate_history.assign(1, {Clock::now(), sensor_frames});
            }
        }
        // Apply the newest UI target before considering a retry from the last batch.
        if (stream.retry_due()) stream.nudge_service(true);
        update.sampling = stream.sampling();
        const auto packet = stream.receive(buffer, 200);
        if (airpods::update_battery(packet, update.battery)) report(update);
        if (const auto rh = motion::find_remotehid_devmotion6(packet); rh && !probe.locked() && !stream.remotehid_active()) {
            stream.enable_remotehid(*rh);
            service_attempt_at = Clock::now();
            nudged_service = false;
        }

        // Advance continuity and calibration across all samples in a batched AAP packet,
        // but emit only the freshest frame per packet over UDP so microsecond packet bursts
        // never distort downstream OpenTrack Accela velocity derivatives.
        const auto batch_now = Clock::now();
        const std::uint8_t raw_mode = controls ? controls->translation_mode.load(std::memory_order_relaxed) : 0u;
        const auto translation_mode = raw_mode <= 3u
            ? static_cast<inertial_6dof::Mode>(raw_mode)
            : inertial_6dof::Mode::off;
        if (translation_mode != last_translation_mode) {
            translation_6dof.on_mode_change(translation_mode);
            last_translation_mode = translation_mode;
        }
        std::optional<motion::ImuFrame> latest_frame;
        SampleFeedback latest_feedback{};
        double batch_max_gyro_deg_s = 0.0;
        bool batch_has_gyro = false;
        for (const auto& imu : motion::decode_imu_frames(packet)) {
            const bool locked = probe.locked();
            const auto previous_source = probe.source();
            if (!probe.accept_frame(static_cast<std::uint8_t>(imu.rotation.service), batch_now, imu.hid)) continue;
            const bool migrated = locked && previous_source != probe.source();
            if (!locked || migrated) stream.select_source(probe.source());
            update.service = probe.current();
            stream.observe_rate(imu.ts1, batch_now);
            update.sampling = stream.sampling();
            if (migrated) continuity = {};
            if (!continuity.accept(imu.rotation, batch_now)) continue;
            if (migrated || continuity.reference_changed()) {
                // Drop the old reference before any sample callback or translation
                // update can interpret a new bud in the previous bud's coordinates.
                center.reset();
                preview_center.reset();
                neutral_hold.reset();
                translation_6dof.reset();
                yaw_drift.reset_all();
                equator_stabilizer.reset();
                previous_ts1.reset();
                was_holding_center = false;
                batch_max_gyro_deg_s = 0;
                rate_history.clear();
                update.pose = {};
                update.yaw_drift_rate = update.rate = 0;
                update.state = State::centering;
                report(update);
            }
            ++sensor_frames;
            const double gx = imu.f26[0] * inertial_6dof::Estimator::gyro_scale_deg_s;
            const double gy = imu.f26[1] * inertial_6dof::Estimator::gyro_scale_deg_s;
            const double gz = imu.f26[2] * inertial_6dof::Estimator::gyro_scale_deg_s;
            const double frame_gyro_deg_s = std::sqrt(gx * gx + gy * gy + gz * gz);
            auto stabilized_imu = imu;
            // Unsigned subtraction handles the 32-bit sensor counter wrapping.
            const std::uint32_t ticks = imu.ts1 - previous_ts1.value_or(imu.ts1);
            previous_ts1 = imu.ts1;
            const auto fallback_us = update.sampling.observed_interval_us ?
                update.sampling.observed_interval_us : stream.interval_us();
            const double dt_s = ticks >= 2'000 && ticks <= 1'000'000
                ? ticks / inertial_6dof::Estimator::ts1_ticks_per_sec : fallback_us * 1e-6;
            stabilized_imu.rotation = equator_stabilizer.apply(imu.rotation, frame_gyro_deg_s, dt_s);
            const auto& candidate = stabilized_imu.rotation;
            batch_max_gyro_deg_s = std::max(batch_max_gyro_deg_s, frame_gyro_deg_s);
            batch_has_gyro = true;
            const SampleFeedback fb = sample ? sample(candidate, batch_now) : SampleFeedback{};
            if (fb.neutral_output) {
                center.reset();
                was_holding_center = false;
                neutral_hold.reset();
                translation_6dof.reset();
            } else if (translation_mode != inertial_6dof::Mode::off && center) {
                const double fallback_dt = std::max(0.005, fallback_us * 1e-6);
                const auto ot_rot = head_pose::opentrack(*center, candidate);
                translation_6dof.update(translation_mode, *center, stabilized_imu, ot_rot[4], fallback_dt);
            }
            latest_frame = stabilized_imu;
            latest_feedback = fb;
        }

        if (latest_frame) {
            const auto& q = latest_frame->rotation;
            now = batch_now;
            if (!update.first_frame) update.first_frame = now;
            if (update.last_frame) update.longest_gap = std::max(update.longest_gap,
                std::chrono::duration_cast<std::chrono::milliseconds>(now - previous_at));
            update.last_frame = now;
            previous_at = now;

            const bool neutral_output = latest_feedback.neutral_output;
            if (neutral_output) {
                if (latest_feedback.preview_neutral) {
                    preview_center = head_pose::recenter(axes, *latest_feedback.preview_neutral);
                } else if (!preview_center) {
                    preview_center = head_pose::recenter(axes, q);
                }
            }
            const bool hold_center = controls && controls->hold_center.load(std::memory_order_relaxed) && center.has_value();
            const bool recenter_tap = controls && controls->recenter.exchange(false, std::memory_order_relaxed) && center.has_value();
            const bool recentering = recenter_tap || hold_center;
            const bool recenter_event = recenter_tap || (hold_center && !was_holding_center);
            was_holding_center = hold_center;
            if (!neutral_output && !center && !neutral_hold.settled(q, now)) {
                preview_center.reset();
                if (update.state != State::centering) {
                    update.state = State::centering;
                    update.rate = 0;
                    report(update);
                }
            } else {
                if (!neutral_output && (!center || recentering)) {
                    center = head_pose::recenter(axes, q);
                    yaw_drift.on_recenter();
                    translation_6dof.reset();
                }
                if (!neutral_output) preview_center = center;

                const bool invert_roll = controls && controls->invert_roll.load(std::memory_order_relaxed);
                update.pose = neutral_output || recentering ? std::array<double, 6>{} : head_pose::opentrack(*center, q);
                if (!neutral_output && !recentering && translation_mode != inertial_6dof::Mode::off) {
                    const auto pos_cm = translation_6dof.position_cm();
                    update.pose[0] = pos_cm[0];
                    update.pose[1] = pos_cm[1];
                    update.pose[2] = pos_cm[2];
                }
                if (!neutral_output && !recentering && (!controls || controls->compensate_yaw_drift.load(std::memory_order_relaxed))) {
                    const std::optional<double> gyro_mag = batch_has_gyro
                        ? std::optional<double>{batch_max_gyro_deg_s}
                        : std::nullopt;
                    const std::optional<std::uint32_t> hw_ts1 = latest_frame->ts1 != 0
                        ? std::optional<std::uint32_t>{latest_frame->ts1}
                        : std::nullopt;
                    update.pose[3] = yaw_drift.apply(q, update.pose[3], update.pose[4], update.pose[5], now, gyro_mag, hw_ts1);
                    update.yaw_drift_rate = yaw_drift.bias_rate_deg_s();
                } else if (neutral_output) {
                    yaw_drift.on_recenter();
                }
                if (invert_roll) update.pose[5] = -update.pose[5];

                ++update.packets;
                const auto elapsed_ms = static_cast<std::uint64_t>(
                    std::max<long long>(0, std::chrono::duration_cast<std::chrono::milliseconds>(now - session_origin).count()));
                const telemetry::UdpConfig udp_cfg = controls ? controls->current_udp() : telemetry::UdpConfig{};
                const auto relative_quat = telemetry::sends_json_stream(udp_cfg.mode)
                    ? head_pose::rotation_from_opentrack(update.pose, q.service)
                    : motion::Rotation{q.service, 0, 0, 0, 1};
                const telemetry::FramePacket frame{
                    update.packets,
                    elapsed_ms,
                    update.service,
                    update.pose,
                    relative_quat,
                    q,
                    update.battery,
                };
                const int send_err = udp.emit(udp_cfg, frame);
                if (send_err == 0) {
                    consecutive_udp_errors = 0;
                    if (update.udp_error != 0) {
                        update.udp_error = 0;
                        report(update);
                    }
                } else {
                    ++consecutive_udp_errors;
                    const bool transient = send_err == WSAEWOULDBLOCK || send_err == WSAENOBUFS;
                    if ((!transient || consecutive_udp_errors >= 8) && update.udp_error != send_err) {
                        update.udp_error = send_err;
                        report(update);
                    }
                }

                if (on_pose) {
                    if (!neutral_output) {
                        on_pose(update.pose);
                    } else if (preview_center) {
                        auto live_pose = head_pose::opentrack(*preview_center, q);
                        if (invert_roll) live_pose[5] = -live_pose[5];
                        on_pose(live_pose);
                    }
                }
                if (recenter_event) {
                    ++update.recenters;
                    report(update);
                }
                if (update.state != State::tracking) {
                    update.state = State::tracking;
                    report(update);
                    last_report = now;
                    rate_history.assign(1, {now, sensor_frames});
                }
            }
        }

        now = Clock::now();
        if (!probe.locked()) {
            const bool saw_battery = update.battery.left.has_value() || update.battery.right.has_value() ||
                                     update.battery.charging_case.has_value();
            if (!nudged_service && now - service_attempt_at >= 1200ms) {
                stream.nudge_service();
                if (!stream.remotehid_active()) stream.request_remotehid_devices();
                nudged_service = true;
            }
            const auto action = probe.poll_fallback(now, 4s);
            if (reopen_silent_channel && action != motion::ServiceProbe::FallbackAction::none)
                throw PoseUnavailable(PoseUnavailable::Reason::reopen_channel, saw_battery);
            if (action == motion::ServiceProbe::FallbackAction::switch_service) {
                stream.select_service(probe.current());
                update.sampling = stream.sampling();
                update.service = probe.current();
                previous_at = now;
                service_attempt_at = now;
                nudged_service = false;
                report(update);
            } else if (action == motion::ServiceProbe::FallbackAction::exhausted) {
                throw PoseUnavailable(PoseUnavailable::Reason::services_exhausted, saw_battery);
            }
        } else if (now - previous_at >= 8s) {
            system_error("No WinUSB pose frames for eight seconds", ERROR_TIMEOUT);
        }
        if (now - previous_at > 1s && update.state != State::waiting) {
            update.state = State::waiting;
            update.rate = 0;
            report(update);
        } else if (update.state == State::tracking && now - last_report >= 250ms) {
            rate_history.emplace_back(now, sensor_frames);
            while (rate_history.size() > 2 && now - rate_history[1].first >= 1s) rate_history.pop_front();
            const auto& [since, frames_then] = rate_history.front();
            const double window = std::chrono::duration<double>(now - since).count();
            if (window > 0) update.rate = (sensor_frames - frames_then) / window;
            report(update);
            last_report = now;
        }
    }
    return update.packets;
}
}  // namespace tracker
