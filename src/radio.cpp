// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <winusb.h>
#include <usb.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cwchar>
#include <deque>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>
#include <unordered_map>

#include "usbip.hpp"
#include "adapter_quirks.hpp"
#include "radio_pipe_server.hpp"
#include "radio_trace.hpp"

namespace {
using usbip::Buffer;
using usbip::Bytes;

[[noreturn]] void fail(const char* context, DWORD code) {
    throw std::system_error(static_cast<int>(code), std::system_category(), context);
}

class Socket {
public:
    explicit Socket(SOCKET socket) : socket_(socket) {
        if (socket == INVALID_SOCKET) fail("USB/IP socket", WSAGetLastError());
    }
    ~Socket() { close(); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    SOCKET get() const { return socket_; }
    void close() noexcept {
        if (socket_ != INVALID_SOCKET) {
            closesocket(socket_);
            socket_ = INVALID_SOCKET;
        }
    }
private:
    SOCKET socket_;
};

struct Network {
    Network() {
        WSADATA data{};
        const int status = WSAStartup(MAKEWORD(2, 2), &data);
        if (status) fail("Initialize USB/IP socket library", status);
    }
    ~Network() { WSACleanup(); }
};

void write_all(SOCKET socket, Bytes data) {
    while (!data.empty()) {
        const int n = send(socket, reinterpret_cast<const char*>(data.data()), static_cast<int>(data.size()), 0);
        if (n <= 0) fail("Send USB/IP response", WSAGetLastError());
        data = data.subspan(static_cast<std::size_t>(n));
    }
}

bool read_all(SOCKET socket, std::span<std::uint8_t> data) {
    while (!data.empty()) {
        const int n = recv(socket, reinterpret_cast<char*>(data.data()), static_cast<int>(data.size()), 0);
        if (!n) return false;
        if (n < 0) fail("Read USB/IP request", WSAGetLastError());
        data = data.subspan(static_cast<std::size_t>(n));
    }
    return true;
}

struct Result {
    std::int32_t status = 0;
    std::uint32_t bytes = 0;
    Buffer data;
    DWORD win32_error = 0;
};

constexpr std::int32_t io_failed = -5, device_gone = -19, invalid = -22, stopped = -104, unsupported = -95, busy = -16;
Result usb_failure(DWORD error) {
    const bool disconnected = error == ERROR_DEVICE_NOT_CONNECTED || error == ERROR_DEV_NOT_EXIST ||
                              error == ERROR_DEVICE_REMOVED || error == ERROR_NO_SUCH_DEVICE ||
                              error == ERROR_INVALID_HANDLE;
    return {disconnected ? device_gone : io_failed, 0, {}, error};
}

bool trace_enabled() {
    return GetEnvironmentVariableW(L"PODMOTION_RADIO_TRACE", nullptr, 0) != 0 ||
           GetEnvironmentVariableW(L"AIRPODS_DCS_RADIO_TRACE", nullptr, 0) != 0;
}

class Device {
public:
    virtual ~Device() = default;
    virtual const usbip::Device& identity() const = 0;
    virtual Result transfer(const usbip::Urb&, Buffer&, std::stop_token) = 0;
    virtual std::uint8_t event_endpoint() const = 0;
    virtual std::jthread attached(SOCKET) { return {}; }
};

class Fixture final : public Device {
public:
    Fixture() : identity_(*usbip::from_descriptors(device_, config_, 2)) {}
    const usbip::Device& identity() const override { return identity_; }
    std::uint8_t event_endpoint() const override { return 1; }

    Result transfer(const usbip::Urb& urb, Buffer&, std::stop_token stop) override {
        if (urb.endpoint == 0 && urb.read && urb.setup[1] == USB_REQUEST_GET_DESCRIPTOR) {
            const auto type = urb.setup[3];
            const auto descriptor = type == USB_DEVICE_DESCRIPTOR_TYPE ? Bytes(device_) :
                                    type == USB_CONFIGURATION_DESCRIPTOR_TYPE ? Bytes(config_) : Bytes{};
            if (descriptor.empty()) return {unsupported, 0, {}};
            const auto bytes = static_cast<std::uint32_t>(std::min<std::size_t>(urb.length, descriptor.size()));
            return {0, bytes, Buffer(descriptor.begin(), descriptor.begin() + bytes)};
        }
        if (urb.endpoint == 0 && !urb.read && urb.setup[1] == USB_REQUEST_SET_CONFIGURATION) return {};
        if (urb.endpoint == 1 && urb.read) {
            std::condition_variable_any wait;
            std::mutex mutex;
            std::unique_lock lock(mutex);
            wait.wait(lock, stop, [] { return false; });
            return {stopped, 0, {}};
        }
        return {unsupported, 0, {}};
    }
private:
    static constexpr std::array<std::uint8_t, 18> device_{18,1,0,2,0,0,0,64,0xff,0xff,0x22,0x10,0,1,0,0,0,1};
    static constexpr std::array<std::uint8_t, 25> config_{9,2,25,0,1,1,0,0x80,0x32,9,4,0,0,1,0xff,0,0,0,7,5,0x81,3,16,0,8};
    usbip::Device identity_;
};

class WinUsbRadio final : public Device {
public:
    explicit WinUsbRadio(const wchar_t* device_path) {
        file_ = CreateFileW(device_path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, nullptr);
        if (file_ == INVALID_HANDLE_VALUE) fail("Open the radio's WinUSB interface", GetLastError());
        try {
            if (!WinUsb_Initialize(file_, &usb_)) fail("Initialize WinUSB", GetLastError());
            device_descriptor_ = get_descriptor(USB_DEVICE_DESCRIPTOR_TYPE, 18);
            const auto prefix = get_descriptor(USB_CONFIGURATION_DESCRIPTOR_TYPE, 9);
            if (prefix.size() < 9) throw std::runtime_error("Incomplete USB configuration descriptor");
            const auto length = usbip::little16(prefix, 2);
            if (length < 9 || length > 4096) throw std::runtime_error("Invalid USB configuration length");
            configuration_ = get_descriptor(USB_CONFIGURATION_DESCRIPTOR_TYPE, length);
            UCHAR speed = 0;
            ULONG bytes = sizeof(speed);
            if (!WinUsb_QueryDeviceInformation(usb_, DEVICE_SPEED, &bytes, &speed))
                fail("Read Bluetooth USB speed", GetLastError());
            USB_INTERFACE_DESCRIPTOR iface{};
            if (!WinUsb_QueryInterfaceSettings(usb_, 0, &iface)) fail("Read HCI interface settings", GetLastError());
            for (UCHAR i = 0; i < iface.bNumEndpoints; ++i) {
                WINUSB_PIPE_INFORMATION pipe{};
                if (!WinUsb_QueryPipe(usb_, 0, i, &pipe)) fail("Read HCI endpoint information", GetLastError());
                if (pipe.PipeType == UsbdPipeTypeBulk || pipe.PipeType == UsbdPipeTypeInterrupt) pipes_[pipe.PipeId] = true;
                if (pipe.PipeType == UsbdPipeTypeInterrupt && (pipe.PipeId & 0x80)) event_in_ = pipe.PipeId;
                if (pipe.PipeType == UsbdPipeTypeBulk) {
                    if (pipe.PipeId & 0x80) acl_in_ = pipe.PipeId;
                    else acl_out_ = pipe.PipeId;
                }
            }
            if (!event_in_ || !acl_in_ || !acl_out_) throw std::runtime_error("Bluetooth event and ACL endpoints were not present");
            if (device_descriptor_.size() != 18 || !device_descriptor_[17])
                throw std::runtime_error("Invalid Bluetooth USB device descriptor");
            const auto physical_bcd = usbip::little16(device_descriptor_, 2);
            const auto physical_cls = device_descriptor_[4];
            const auto physical_sub = device_descriptor_[5];
            const auto physical_pro = device_descriptor_[6];
            const auto physical_pkt0 = device_descriptor_[7];
            const auto physical_config_size = configuration_.size();
            const unsigned physical_ifaces = configuration_.size() >= 5 ? unsigned(configuration_[4]) : 0u;
            std::ostringstream phys_desc;
            for (std::size_t off = 9; off + 2 <= configuration_.size();) {
                const std::size_t dlen = configuration_[off];
                if (dlen < 2 || off + dlen > configuration_.size()) break;
                if (configuration_[off + 1] == 4 && dlen >= 9 && configuration_[off + 3] == 0) {
                    if (phys_desc.tellp() > 0) phys_desc << ' ';
                    phys_desc << unsigned(configuration_[off + 2]) << ':'
                              << std::hex << std::setfill('0') << std::setw(2) << unsigned(configuration_[off + 5])
                              << '/' << std::setw(2) << unsigned(configuration_[off + 6])
                              << '/' << std::setw(2) << unsigned(configuration_[off + 7])
                              << std::dec << '(' << unsigned(configuration_[off + 4]) << ')';
                }
                off += dlen;
            }
            const auto vendor = adapter::vendor({usbip::little16(device_descriptor_, 8), usbip::little16(device_descriptor_, 10)});
            mediatek_vendor_.store(vendor == adapter::Vendor::mediatek, std::memory_order_relaxed);
            auto exported = mediatek_vendor_.load(std::memory_order_relaxed) ? usbip::mediatek_configuration(configuration_) : std::nullopt;
            mediatek_ = exported.has_value();
            if (!exported) {
                if (!adapter::is_classic_hci(iface.bInterfaceClass, iface.bInterfaceSubClass, iface.bInterfaceProtocol))
                    throw std::runtime_error("The selected WinUSB interface does not advertise Classic Bluetooth HCI");
                exported = usbip::classic_hci_configuration(configuration_, event_in_, acl_in_, acl_out_, true);
            }
            if (!exported) throw std::runtime_error("Expected a standard Classic Bluetooth USB HCI interface");
            configuration_ = std::move(*exported);
            if (physical_bcd > 0x0200) {
                device_descriptor_[2] = 0;
                device_descriptor_[3] = 2;
            }
            device_descriptor_[17] = 1;  // Only configuration index 0 is exported.
            if (!mediatek_) {
                device_descriptor_[4] = 0xe0;
                device_descriptor_[5] = 1;
                device_descriptor_[6] = 1;
            }
            const auto device = usbip::from_descriptors(device_descriptor_, configuration_, usbip::wire_speed_from_winusb(speed));
            if (!device) throw std::runtime_error("Invalid exported Bluetooth USB descriptors");
            identity_ = *device;
            UCHAR auto_suspend = 0;
            WinUsb_SetPowerPolicy(usb_, AUTO_SUSPEND, sizeof(auto_suspend), &auto_suspend);
            synthetic_ready_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!synthetic_ready_) fail("Create synthetic HCI event handle", GetLastError());
            reset_controller_state(vendor);
            std::ostringstream summary;
            summary << "WinUSB radio: usb=" << std::hex << std::setfill('0') << std::setw(4) << identity_.vendor
                    << ':' << std::setw(4) << identity_.product << " cls=" << std::setw(2) << unsigned(physical_cls)
                    << '/' << std::setw(2) << unsigned(physical_sub) << '/' << std::setw(2) << unsigned(physical_pro)
                    << " bcd=0x" << std::setw(4) << physical_bcd << std::dec
                    << " pkt0=" << unsigned(physical_pkt0) << " speed=" << unsigned(speed) << "->" << identity_.speed
                    << " cfg=" << physical_config_size << "->" << configuration_.size()
                    << " ifaces=" << physical_ifaces << "->" << identity_.interfaces.size()
                    << " [" << phys_desc.str() << "]";
            std::cerr << summary.str() << '\n' << std::flush;
        } catch (...) {
            close();
            throw;
        }
    }

    ~WinUsbRadio() override {
        {
            const std::lock_guard lock(pipe_mutex_);
            closing_ = true;
            pipe_.reset();
        }
        if (usb_) {
            for (const UCHAR ep : {event_in_, acl_in_, acl_out_}) {
                if (ep) WinUsb_AbortPipe(usb_, ep);
            }
        }
        close();
    }
    WinUsbRadio(const WinUsbRadio&) = delete;
    WinUsbRadio& operator=(const WinUsbRadio&) = delete;
    const usbip::Device& identity() const override { return identity_; }
    std::uint8_t event_endpoint() const override { return static_cast<std::uint8_t>(event_in_ & 0x0f); }

    std::jthread attached(SOCKET client) override {
        return std::jthread([this, client](std::stop_token stop) {
            try { send_injected(stop); }
            catch (const std::exception&) { link_.fail_control(); }
            if (!stop.stop_requested()) {
                // Outstanding credits remain owned by this physical session.
                shutdown(client, SD_BOTH);
                std::cerr << "HCI_AAP control or ACL write failed; restarting relay\n" << std::flush;
            }
        });
    }

    Result transfer(const usbip::Urb& urb, Buffer& data, std::stop_token stop) override {
        using usbip::little16;
        const auto pipe = static_cast<std::uint8_t>(urb.endpoint | (urb.read ? 0x80 : 0));
        if (radio::is_usb_hci_command(urb)) {
            ensure_pipe_started();
            if (mediatek_vendor_.load(std::memory_order_relaxed) && data.size() == 4 &&
                data[0] == 0x38 && data[1] == 0xfc && data[2] == 0x01 && data[3] == 0x01) {
                // MediaTek's vendor HCI 0xFC38(0x01) puts the physical USB PHY into selective suspend,
                // which drops the active WinUSB pipes (Win32 31 -> 433). Acknowledge locally instead.
                {
                    const std::lock_guard lock(synthetic_mutex_);
                    synthetic_events_.push_back({0x0e, 0x04, 0x01, 0x38, 0xfc, 0x00});
                    SetEvent(synthetic_ready_);
                }
                return {0, static_cast<std::uint32_t>(data.size()), {}};
            }
            if (radio::is_hci_reset(data)) {
                // Do not clear fragment ownership underneath an in-flight
                // write or accept a new ACL packet before submitting Reset.
                const std::lock_guard lock(acl_writes_);
                if (stop.stop_requested()) return {stopped, 0, {}};
                link_.windows_command(data);
                auto result = physical_transfer(urb, data, stop, nullptr, 6000);
                if (result.status) link_.fail_control();
                return result;
            }
            link_.windows_command(data);
        } else if (pipe == acl_out_) {
            std::unique_lock lock(acl_writes_);
            if (!link_.acquire_windows_acl(data, lock, stop))
                return {stop.stop_requested() ? stopped : io_failed, 0, {}};
            auto result = physical_transfer(urb, data, stop);
            if (result.status) link_.fail_control();
            return result;
        } else if (pipe == event_in_ || pipe == acl_in_) {
            while (!stop.stop_requested()) {
                if (pipe == event_in_) {
                    if (auto synth = pop_synthetic_event(urb.length)) {
                        return {0, static_cast<std::uint32_t>(synth->size()), std::move(*synth)};
                    }
                } else if (auto pending = link_.drain_bulk(urb.length)) {
                    return {0, static_cast<std::uint32_t>(pending->size()), std::move(*pending)};
                }
                data.resize(urb.length);
                auto result = physical_transfer(urb, data, stop, pipe == event_in_ ? synthetic_ready_ : nullptr);
                if (pipe == event_in_ && result.status == stopped && !stop.stop_requested()) {
                    if (auto synth = pop_synthetic_event(urb.length)) {
                        return {0, static_cast<std::uint32_t>(synth->size()), std::move(*synth)};
                    }
                    continue;
                }
                if (result.status || result.data.empty()) return result;
                if (pipe == event_in_) {
                    observe_hci_event_diagnostics(result.data);
                    if (const auto mfg = adapter::hci_local_version_manufacturer(result.data);
                        mfg && *mfg == adapter::mediatek_hci_company_id) {
                        mediatek_vendor_.store(true, std::memory_order_relaxed);
                    }
                }
                auto visible = radio::route_controller_transfer(link_, result.data, pipe == event_in_, urb.length);
                if (!visible.empty()) return {0, static_cast<std::uint32_t>(visible.size()), std::move(visible)};
            }
            return {stopped, 0, {}};
        }
        return physical_transfer(urb, data, stop);
    }
private:
    void send_injected(std::stop_token stop) {
        while (!stop.stop_requested()) {
            const auto revision = link_.revision();
            {
                const std::lock_guard lock(acl_writes_);
                while (!stop.stop_requested()) {
                    auto packet = link_.next_to_controller();
                    if (!packet) break;
                    usbip::Urb urb{};
                    urb.endpoint = acl_out_;
                    urb.length = static_cast<std::uint32_t>(packet->size());
                    if (physical_transfer(urb, *packet, stop).status) {
                        link_.fail_control();
                        return;
                    }
                }
            }
            if (link_.control_fault()) return;
            link_.wait_change(revision, stop);
        }
    }

    void reset_controller_state(adapter::Vendor vendor) noexcept {
        // Clear stalled pipes, data-toggle state, and residual HCI/ACL packets
        // when reusing a WinUSB-bound adapter across hot updates or reconnects.
        for (const UCHAR ep : {event_in_, acl_in_, acl_out_}) {
            if (!ep) continue;
            WinUsb_AbortPipe(usb_, ep);
            WinUsb_ResetPipe(usb_, ep);
            if (ep & 0x80) WinUsb_FlushPipe(usb_, ep);
        }
        // Leave non-MediaTek firmware boot/download startup sequences (Intel, Realtek, Qualcomm, CSR, etc.)
        // to the Windows Bluetooth driver; only MediaTek needs pre-attach HCI_Reset draining.
        if (vendor != adapter::Vendor::mediatek) return;

        ULONG timeout = 120;
        WinUsb_SetPipePolicy(usb_, event_in_, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout);
        WinUsb_SetPipePolicy(usb_, acl_in_, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout);

        std::array<UCHAR, 3> hci_reset{0x03, 0x0c, 0x00};
        WINUSB_SETUP_PACKET setup{0x20, 0x00, 0, 0, static_cast<USHORT>(hci_reset.size())};
        ULONG transferred = 0;
        if (WinUsb_ControlTransfer(usb_, setup, hci_reset.data(), static_cast<ULONG>(hci_reset.size()), &transferred, nullptr)) {
            std::array<UCHAR, 260> event_buf{};
            for (int i = 0; i < 16; ++i) {
                ULONG n = 0;
                if (!WinUsb_ReadPipe(usb_, event_in_, event_buf.data(), static_cast<ULONG>(event_buf.size()), &n, nullptr)) break;
                if (n >= 6 && event_buf[0] == 0x0e && event_buf[3] == 0x03 && event_buf[4] == 0x0c) break;
            }
        }
        std::array<UCHAR, 1024> acl_buf{};
        for (int i = 0; i < 8; ++i) {
            ULONG n = 0;
            if (!WinUsb_ReadPipe(usb_, acl_in_, acl_buf.data(), static_cast<ULONG>(acl_buf.size()), &n, nullptr) || !n) break;
        }

        timeout = 0;
        WinUsb_SetPipePolicy(usb_, event_in_, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout);
        WinUsb_SetPipePolicy(usb_, acl_in_, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout);
        WinUsb_FlushPipe(usb_, event_in_);
        WinUsb_FlushPipe(usb_, acl_in_);
    }

    std::optional<Buffer> pop_synthetic_event(std::uint32_t max_len) {
        const std::lock_guard lock(synthetic_mutex_);
        if (synthetic_events_.empty()) {
            ResetEvent(synthetic_ready_);
            return std::nullopt;
        }
        auto event = std::move(synthetic_events_.front());
        synthetic_events_.pop_front();
        if (synthetic_events_.empty()) ResetEvent(synthetic_ready_);
        if (event.size() > max_len) event.resize(max_len);
        return event;
    }

    Result physical_transfer(const usbip::Urb& urb, Buffer& data, std::stop_token stop, HANDLE extra_wake = nullptr,
                             DWORD timeout = INFINITE) {
        if (stop.stop_requested()) return {stopped, 0, {}};
        if (urb.endpoint == 0) {
            if (urb.read && urb.setup[0] == 0x80 && urb.setup[1] == USB_REQUEST_GET_DESCRIPTOR && !urb.setup[2]) {
                const auto type = urb.setup[3];
                const auto descriptor = type == USB_DEVICE_DESCRIPTOR_TYPE ? Bytes(device_descriptor_) :
                                        type == USB_CONFIGURATION_DESCRIPTOR_TYPE ? Bytes(configuration_) : Bytes{};
                if (!descriptor.empty()) {
                    const auto count = static_cast<std::uint32_t>(std::min({std::size_t(urb.length), descriptor.size(),
                                                                           std::size_t(usbip::little16(urb.setup, 6))}));
                    return {0, count, Buffer(descriptor.begin(), descriptor.begin() + count)};
                }
            }
            if (!urb.read && urb.setup[0] == 0 && urb.setup[1] == USB_REQUEST_SET_CONFIGURATION) {
                if (urb.setup[2] != identity_.configuration) return {unsupported, 0, {}};
                ensure_pipe_started();
                return {};
            }
            if (!urb.read && urb.setup[0] == 1 && urb.setup[1] == USB_REQUEST_SET_INTERFACE) {
                const auto alternate = usbip::little16(urb.setup, 2);
                const auto interface_number = usbip::little16(urb.setup, 4);
                // MediaTek's driver selects an alternate on its diagnostic
                // interface during startup. The physical HCI interface stays at 0.
                if (alternate == 0 || (mediatek_ && interface_number == 2 && alternate == 1)) return {};
                return {unsupported, 0, {}};
            }
            if (usbip::little16(urb.setup, 6) != data.size() || bool(urb.setup[0] & 0x80) != urb.read) return {invalid, 0, {}};
            if (mediatek_ && usbip::mediatek_control(urb.setup) == usbip::MediatekControl::acknowledge)
                return {0, static_cast<std::uint32_t>(data.size()), {}};
        }
        const auto pipe = static_cast<UCHAR>(urb.endpoint | (urb.read ? 0x80 : 0));
        if (urb.endpoint && !pipes_[pipe]) return {unsupported, 0, {}};

        struct ThreadEvents {
            HANDLE finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            HANDLE cancelled = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            ~ThreadEvents() {
                if (finished) CloseHandle(finished);
                if (cancelled) CloseHandle(cancelled);
            }
        };
        thread_local ThreadEvents thread_events;
        if (!thread_events.finished || !thread_events.cancelled) return {io_failed, 0, {}};
        ResetEvent(thread_events.finished);
        ResetEvent(thread_events.cancelled);
        // request_stop() can execute the callback on a different thread.
        const std::stop_callback on_stop(stop, [cancel = thread_events.cancelled] { SetEvent(cancel); });
        OVERLAPPED overlapped{};
        overlapped.hEvent = thread_events.finished;
        ULONG bytes = 0;
        const auto size = static_cast<ULONG>(data.size());
        BOOL completed;
        if (!urb.endpoint) {
            WINUSB_SETUP_PACKET setup{urb.setup[0], urb.setup[1], usbip::little16(urb.setup, 2),
                usbip::little16(urb.setup, 4), usbip::little16(urb.setup, 6)};
            if (mediatek_ && usbip::mediatek_control(urb.setup) == usbip::MediatekControl::register_read) {
                setup.RequestType = 0xc0;
                setup.Request = 0x63;
            }
            completed = WinUsb_ControlTransfer(usb_, setup, data.data(), size, &bytes, &overlapped);
        } else if (urb.read) {
            completed = WinUsb_ReadPipe(usb_, pipe, data.data(), size, &bytes, &overlapped);
        } else {
            completed = WinUsb_WritePipe(usb_, pipe, data.data(), size, &bytes, &overlapped);
        }
        if (!completed) {
            const auto error = GetLastError();
            if (error != ERROR_IO_PENDING) return usb_failure(error);
            HANDLE events[] = {thread_events.finished, thread_events.cancelled, extra_wake};
            const DWORD count = extra_wake ? 3u : 2u;
            const DWORD waited = WaitForMultipleObjects(count, events, FALSE, pipe == acl_out_ ? 6000 : timeout);
            if (waited != WAIT_OBJECT_0) {
                CancelIoEx(file_, &overlapped);
                const BOOL finished = GetOverlappedResult(file_, &overlapped, &bytes, TRUE);
                if (waited == WAIT_TIMEOUT) return {io_failed, 0, {}, ERROR_SEM_TIMEOUT};
                if (waited == WAIT_OBJECT_0 + 2 && finished && bytes > 0 && bytes <= size && urb.read) {
                    data.resize(bytes);
                    return {0, bytes, std::move(data)};
                }
                return {stopped, 0, {}};
            }
            if (!WinUsb_GetOverlappedResult(usb_, &overlapped, &bytes, FALSE)) return usb_failure(GetLastError());
        }
        if (!urb.read && pipe == acl_out_ && bytes != size) return {io_failed, 0, {}, ERROR_WRITE_FAULT};
        if (bytes > size) return {io_failed, 0, {}};
        if (!urb.read) return {0, bytes, {}};
        data.resize(bytes);
        return {0, bytes, std::move(data)};
    }
    Buffer get_descriptor(UCHAR type, ULONG length) const {
        Buffer data(length);
        ULONG copied = 0;
        if (!WinUsb_GetDescriptor(usb_, type, 0, 0, data.data(), length, &copied))
            fail("Read Bluetooth USB descriptors", GetLastError());
        data.resize(copied);
        return data;
    }

    void ensure_pipe_started() {
        const std::lock_guard lock(pipe_mutex_);
        if (closing_ || pipe_) return;
        try {
            pipe_ = std::make_unique<radio::AapPipe>(link_);
        } catch (const std::exception& e) {
            std::cerr << "AAP pipe init error: " << e.what() << '\n' << std::flush;
        }
    }

    void observe_hci_event_diagnostics(Bytes data) noexcept {
        if (data.size() < 3) return;
        const std::uint8_t evt = data[0];
        if (evt == 0x0e && data.size() >= 6) {
            const auto op = usbip::little16(data, 3);
            const auto rc = data[5];
            if (op == 0x1001 && rc == 0x00 && data.size() >= 14 && hci_ver_logs_.fetch_add(1, std::memory_order_relaxed) < 4) {
                const auto mfg = usbip::little16(data, 10);
                const auto sub = usbip::little16(data, 12);
                std::ostringstream line;
                line << "HCI_VER mfg=0x" << std::hex << std::setfill('0') << std::setw(4) << mfg
                     << " lmp=0x" << std::setw(2) << unsigned(data[9])
                     << " sub=0x" << std::setw(4) << sub << '\n';
                std::cerr << line.str() << std::flush;
            } else if (rc != 0x00 && hci_err_logs_.fetch_add(1, std::memory_order_relaxed) < 16) {
                std::ostringstream line;
                line << "HCI_ERR op=0x" << std::hex << std::setfill('0') << std::setw(4) << op
                     << " rc=0x" << std::setw(2) << unsigned(rc) << '\n';
                std::cerr << line.str() << std::flush;
            }
        } else if (evt == 0x0f && data.size() >= 6 && data[2] != 0x00) {
            if (hci_err_logs_.fetch_add(1, std::memory_order_relaxed) < 16) {
                const auto op = usbip::little16(data, 4);
                std::ostringstream line;
                line << "HCI_STAT op=0x" << std::hex << std::setfill('0') << std::setw(4) << op
                     << " rc=0x" << std::setw(2) << unsigned(data[2]) << '\n';
                std::cerr << line.str() << std::flush;
            }
        } else if (evt == 0x03 && data.size() >= 13 && data[2] != 0x00) {
            if (hci_err_logs_.fetch_add(1, std::memory_order_relaxed) < 16) {
                std::ostringstream line;
                line << "HCI_CONN rc=0x" << std::hex << std::setfill('0') << std::setw(2) << unsigned(data[2]) << '\n';
                std::cerr << line.str() << std::flush;
            }
        }
    }

    void close() {
        if (usb_) WinUsb_Free(usb_);
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
        if (synthetic_ready_) {
            CloseHandle(synthetic_ready_);
            synthetic_ready_ = nullptr;
        }
    }

    HANDLE file_ = INVALID_HANDLE_VALUE;
    WINUSB_INTERFACE_HANDLE usb_{};
    HANDLE synthetic_ready_ = nullptr;
    std::mutex synthetic_mutex_;
    std::deque<Buffer> synthetic_events_;
    usbip::Device identity_{};
    Buffer device_descriptor_, configuration_;
    bool mediatek_ = false;
    std::atomic<bool> mediatek_vendor_{false};
    std::atomic<unsigned> hci_ver_logs_{0};
    std::atomic<unsigned> hci_err_logs_{0};
    std::array<bool, 256> pipes_{};
    std::uint8_t event_in_ = 0, acl_in_ = 0, acl_out_ = 0;
    radio::Link link_;
    std::mutex acl_writes_;
    std::mutex pipe_mutex_;
    bool closing_ = false;
    std::unique_ptr<radio::AapPipe> pipe_;
};

// At most one outstanding physical operation per endpoint lane. Control,
// incoming events, ACL reads and ACL writes can still progress concurrently.
class Session {
public:
    Session(SOCKET socket, Device& device) : socket_(socket), device_(device), trace_(trace_enabled()),
        vendor_(adapter::vendor({device.identity().vendor, device.identity().product})) {}
    ~Session() {
        shutdown(socket_, SD_BOTH);
        bool ended_during_startup;
        {
            const std::lock_guard lock(mutex_);
            ended_during_startup = in_startup();
            closed_ = true;
            for (const auto& [sequence, job] : pending_) job->stop.request_stop();
        }
        for (auto& cv : lane_changed_) cv.notify_all();
        for (auto& worker : workers_) {
            if (worker.joinable()) worker.join();
        }
        if (ended_during_startup && !startup_trace_.empty()) {
            for (const auto& line : startup_trace_) std::cerr << "  " << line << '\n';
            std::cerr << std::flush;
        }
    }

    void run() {
        for (std::size_t i = 0; i < workers_.size(); ++i) workers_[i] = std::jthread([this, i] { drain(i); });
        std::array<std::uint8_t, usbip::urb_header_size> header{};
        bool reported_first_transfer = false;
        while (read_all(socket_, header)) {
            const auto urb = usbip::parse_urb(header);
            if (!urb || urb->device_id != device_.identity().wire_id()) {
                if (trace_) {
                    std::ostringstream line;
                    line << "Unsupported USB/IP header, command " << usbip::get32(header, 0)
                         << ", device " << usbip::get32(header, 8) << ", endpoint " << usbip::get32(header, 16)
                         << ", packets " << usbip::get32(header, 32) << '\n';
                    std::cerr << line.str();
                }
                return;
            }
            if (!reported_first_transfer && urb->command == usbip::command_submit) {
                std::cerr << "First USB/IP transfer received, endpoint " << urb->endpoint
                          << ", request " << static_cast<unsigned>(urb->setup[1])
                          << " at boot uptime " << GetTickCount64() << " ms\n" << std::flush;
                reported_first_transfer = true;
            }
            if (urb->command == usbip::command_unlink) {
                Buffer reply;
                const std::lock_guard write_lock(write_mutex_);
                {
                    const std::lock_guard lock(mutex_);
                    const auto job = pending_.find(urb->unlink_sequence);
                    if (trace_) {
                        std::cerr << "CMD_UNLINK seq=" << urb->sequence << " target=" << urb->unlink_sequence
                                  << " ep=" << urb->endpoint << " found=" << (job != pending_.end()) << '\n' << std::flush;
                    }
                    if (job == pending_.end()) reply = usbip::urb_reply(*urb, 0);
                    else {
                        job->second->stop.request_stop();
                        pending_.erase(job);
                        reply = usbip::urb_reply(*urb, stopped);
                    }
                }
                write_all(socket_, reply);
                continue;
            }
            Buffer data(urb->length);
            if (!urb->read && !read_all(socket_, data)) return;
            if (urb->iso_packets) {
                Buffer descriptors(urb->iso_packets * usbip::iso_descriptor_size);
                if (!read_all(socket_, descriptors)) return;
                const auto reply = usbip::failed_iso_reply(*urb, unsupported, descriptors);
                const std::lock_guard write_lock(write_mutex_);
                write_all(socket_, reply);
                continue;
            }
            const auto lane = urb->endpoint == 0 ? 0u : !urb->read ? 3u : urb->endpoint == device_.event_endpoint() ? 1u : 2u;
            bool full = false;
            {
                const std::lock_guard lock(mutex_);
                if (closed_ || pending_.contains(urb->sequence)) return;
                if (pending_.size() >= max_queued_urbs || lanes_[lane].size() >= max_queued_urbs) {
                    full = true;
                } else {
                    auto job = std::make_shared<Job>(*urb, std::move(data));
                    pending_.emplace(urb->sequence, job);
                    lanes_[lane].push_back(std::move(job));
                }
            }
            if (full) {
                const auto reply = usbip::urb_reply(*urb, busy);
                const std::lock_guard write_lock(write_mutex_);
                write_all(socket_, reply);
                continue;
            }
            lane_changed_[lane].notify_one();
        }
    }
private:
    static constexpr std::size_t startup_trace_capacity = 16;
    static constexpr std::size_t max_queued_urbs = 256;
    static constexpr unsigned startup_data_transfers = 32;

    struct Job {
        usbip::Urb urb;
        Buffer data;
        std::stop_source stop;
    };

    bool in_startup() const {
        return successful_data_transfers_ < startup_data_transfers || GetTickCount64() - started_at_ < 45'000;
    }

    void record_transfer_diagnostics(const Job& job, const Result& result) {
        const auto& urb = job.urb;
        const bool startup = in_startup();
        const bool trace_control = trace_ && urb.endpoint == 0;
        if (startup || trace_control) {
            const auto endpoint = static_cast<std::uint8_t>(urb.endpoint | (urb.read ? 0x80 : 0));
            const auto event = urb.read && urb.endpoint == device_.event_endpoint() ? Bytes(result.data) : Bytes{};
            auto line = urb.endpoint == 0
                ? radio::format_control_trace(urb, result.bytes, result.status, result.win32_error,
                                              urb.read ? Bytes{} : Bytes(job.data))
                : radio::format_pipe_trace(endpoint, result.bytes, result.status, result.win32_error, event, vendor_);
            if (trace_control) std::cerr << line << '\n' << std::flush;
            if (startup) {
                if (startup_trace_.size() == startup_trace_capacity) startup_trace_.pop_front();
                startup_trace_.push_back(std::move(line));
            }
        }
        if (result.status != 0 && result.status != stopped && error_logs_ < 20) {
            ++error_logs_;
            const auto& setup = urb.setup;
            std::ostringstream line;
            line << "URB ep=" << urb.endpoint << (urb.read ? " IN" : " OUT") << " seq=" << urb.sequence;
            if (urb.endpoint == 0) {
                line << " setup=" << std::hex << std::setfill('0') << std::setw(2) << unsigned(setup[0])
                     << '/' << std::setw(2) << unsigned(setup[1])
                     << " val=0x" << usbip::little16(setup, 2) << " idx=0x" << usbip::little16(setup, 4);
                if (!urb.read && setup[0] == 0x20 && setup[1] == 0x00 && job.data.size() >= 2) {
                    line << " op=0x" << std::setw(4) << usbip::little16(job.data, 0);
                }
                line << std::dec;
            }
            line << " req=" << urb.length << " actual=" << result.bytes << " status=" << result.status
                 << " win32=" << result.win32_error << '\n';
            std::cerr << line.str() << std::flush;
        }
    }

    void drain(std::size_t lane) {
        auto& queue = lanes_[lane];
        auto& cv = lane_changed_[lane];
        for (;;) {
            std::shared_ptr<Job> job;
            {
                std::unique_lock lock(mutex_);
                cv.wait(lock, [&] { return closed_ || !queue.empty(); });
                if (closed_) return;
                job = std::move(queue.front());
                queue.pop_front();
            }
            if (job->stop.stop_requested()) continue;
            Result result;
            try { result = device_.transfer(job->urb, job->data, job->stop.get_token()); }
            catch (const std::exception&) { result = {io_failed, 0, {}}; }
            if (result.status == device_gone) {
                {
                    const std::lock_guard lock(mutex_);
                    record_transfer_diagnostics(*job, result);
                }
                shutdown(socket_, SD_BOTH);
                return;
            }
            const auto& urb = job->urb;
            const auto reply = usbip::urb_reply(urb, result.status, result.bytes, result.data);
            const std::lock_guard write_lock(write_mutex_);
            {
                const std::lock_guard lock(mutex_);
                record_transfer_diagnostics(*job, result);
                const auto current = pending_.find(urb.sequence);
                if (closed_ || current == pending_.end() || current->second != job) continue;
                pending_.erase(current);
                if (urb.endpoint != 0 && result.status == 0 && successful_data_transfers_ < startup_data_transfers)
                    ++successful_data_transfers_;
            }
            try {
                write_all(socket_, reply);
            }
            catch (const std::exception&) { shutdown(socket_, SD_BOTH); return; }
        }
    }

    SOCKET socket_;
    Device& device_;
    const bool trace_;
    const adapter::Vendor vendor_;
    const ULONGLONG started_at_ = GetTickCount64();
    std::mutex write_mutex_;
    std::mutex mutex_;
    std::array<std::condition_variable, 4> lane_changed_;
    bool closed_ = false;
    unsigned successful_data_transfers_ = 0, error_logs_ = 0;
    std::unordered_map<std::uint32_t, std::shared_ptr<Job>> pending_;
    std::deque<std::string> startup_trace_;
    std::array<std::deque<std::shared_ptr<Job>>, 4> lanes_;
    std::array<std::jthread, 4> workers_;
};

bool windows_usbip_peer(SOCKET client) {
    sockaddr_in local{}, peer{};
    int local_size = sizeof(local), peer_size = sizeof(peer);
    if (getsockname(client, reinterpret_cast<sockaddr*>(&local), &local_size) ||
        getpeername(client, reinterpret_cast<sockaddr*>(&peer), &peer_size)) return false;
    if (peer.sin_addr.s_addr != htonl(INADDR_LOOPBACK) || local.sin_addr.s_addr != htonl(INADDR_LOOPBACK))
        return false;
    DWORD bytes = 0;
    GetExtendedTcpTable(nullptr, &bytes, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0);
    if (!bytes) return false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::vector<DWORD> storage((std::size_t(bytes) + sizeof(DWORD) - 1) / sizeof(DWORD));
        const auto error = GetExtendedTcpTable(storage.data(), &bytes, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0);
        if (error == ERROR_INSUFFICIENT_BUFFER) continue;
        if (error != NO_ERROR) return false;
        const auto& table = *reinterpret_cast<const MIB_TCPTABLE_OWNER_PID*>(storage.data());
        for (DWORD index = 0; index < table.dwNumEntries; ++index) {
            const auto& row = table.table[index];
            if (row.dwLocalAddr == peer.sin_addr.s_addr && row.dwRemoteAddr == local.sin_addr.s_addr &&
                static_cast<unsigned short>(row.dwLocalPort) == peer.sin_port &&
                static_cast<unsigned short>(row.dwRemotePort) == local.sin_port)
                return row.dwOwningPid == 4;  // usbip-win2 connects from the Windows System process.
        }
        return false;
    }
    return false;
}

void serve(Device& device, unsigned short port, bool require_kernel = false) {
    const Network network;
    Socket listener(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    const BOOL exclusive = TRUE;
    if (setsockopt(listener.get(), SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)))
        fail("Reserve the local USB/IP port", WSAGetLastError());
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(port);
    local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener.get(), reinterpret_cast<const sockaddr*>(&local), sizeof(local)) || listen(listener.get(), 16))
        fail("Listen on the local USB/IP port", WSAGetLastError());
    int local_size = sizeof(local);
    if (getsockname(listener.get(), reinterpret_cast<sockaddr*>(&local), &local_size))
        fail("Read the local USB/IP port", WSAGetLastError());
    std::cout << "USB/IP 127.0.0.1:" << ntohs(local.sin_port) << " bus ID " << device.identity().id << '\n' << std::flush;

    for (;;) {
        const Socket client(accept(listener.get(), nullptr, nullptr));
        if (require_kernel && !windows_usbip_peer(client.get())) continue;
        const DWORD timeout = 3000;
        if (setsockopt(client.get(), SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout)) ||
            setsockopt(client.get(), SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout)))
            fail("Configure the USB/IP handshake timeout", WSAGetLastError());
        std::array<std::uint8_t, usbip::operation_size> header{};
        try {
            if (!read_all(client.get(), header)) continue;
            const auto request = usbip::operation(header);
            if (!request) continue;
            if (*request == usbip::request_list) {
                write_all(client.get(), usbip::device_reply(*request, &device.identity()));
                continue;
            }
            std::array<std::uint8_t, usbip::bus_id_size> id{};
            if (!read_all(client.get(), id)) continue;
            if (!usbip::matches_id(id, device.identity().id)) {
                write_all(client.get(), usbip::device_reply(*request, nullptr));
                continue;
            }
            const DWORD no_timeout = 0;
            if (setsockopt(client.get(), SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&no_timeout), sizeof(no_timeout)))
                fail("Configure the USB/IP transfer socket", WSAGetLastError());
            // usbip2_ude sends with WSK_FLAG_NODELAY and Linux usbipd also disables Nagle. Small URB
            // completions (HCI events, A2DP OUT acks) must not wait for a delayed ACK on loopback.
            const BOOL no_delay = TRUE;
            if (setsockopt(client.get(), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&no_delay), sizeof(no_delay)))
                std::cerr << "TCP_NODELAY unavailable: " << WSAGetLastError() << '\n' << std::flush;
            const int socket_buffer = 262144;
            (void)setsockopt(client.get(), SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&socket_buffer), sizeof(socket_buffer));
            (void)setsockopt(client.get(), SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&socket_buffer), sizeof(socket_buffer));
            listener.close();
            // Join the injector before releasing the socket it can shut down.
            const auto injector = device.attached(client.get());
            try {
                write_all(client.get(), usbip::device_reply(*request, &device.identity()));
                std::cerr << "USB/IP import response sent at boot uptime " << GetTickCount64() << " ms\n" << std::flush;
                Session session(client.get(), device);
                session.run();
            }
            catch (const std::system_error& e) { std::cerr << e.what() << '\n'; }
            return;
        } catch (const std::system_error& e) {
            std::cerr << e.what() << '\n';
        }
    }
}

bool is_wpods_running() {
    const auto manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) fail("Check ownership of the Bluetooth radio", GetLastError());
    const auto service = OpenServiceW(manager, L"WPodsService", SERVICE_QUERY_STATUS);
    const auto error = service ? ERROR_SUCCESS : GetLastError();
    CloseServiceHandle(manager);
    if (error == ERROR_SERVICE_DOES_NOT_EXIST) return false;
    if (error != ERROR_SUCCESS) fail("Check WPods service state", error);
    SERVICE_STATUS status{};
    const auto ok = QueryServiceStatus(service, &status);
    const auto query_error = ok ? ERROR_SUCCESS : GetLastError();
    CloseServiceHandle(service);
    if (query_error != ERROR_SUCCESS) fail("Read WPods service state", query_error);
    return status.dwCurrentState != SERVICE_STOPPED;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    try {
        const std::wstring_view mode = argc > 1 ? argv[1] : L"";
        if (((mode != L"fixture" && mode != L"kernel-fixture" && mode != L"managed-relay") || argc != 3) &&
            (mode != L"relay" || argc != 4)) {
            std::cout << "PodMotionRadio.exe fixture PORT\nPodMotionRadio.exe relay PORT WINUSB_INTERFACE_PATH\n";
            return argc == 1 ? 0 : 64;
        }
        unsigned short port = 0;
        if (mode == L"fixture" || mode == L"relay") {
            wchar_t* end = nullptr;
            const auto value = std::wcstoul(argv[2], &end, 10);
            if (*end || value < 1024 || value > 65535) throw std::runtime_error("Choose a USB/IP port from 1024 to 65535");
            port = static_cast<unsigned short>(value);
        }
        if (mode == L"fixture" || mode == L"kernel-fixture") {
            Fixture fixture;
            serve(fixture, port, mode == L"kernel-fixture");
        } else {
            if (is_wpods_running()) throw std::runtime_error("WPods was detected running; both services cannot use the same Bluetooth adapter simultaneously.");
            // Match Windows UMDF / audio transport priority so CPU-saturated games cannot starve A2DP + HCI completions.
            (void)SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
            WinUsbRadio device(argv[mode == L"relay" ? 3 : 2]);
            serve(device, port, true);
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
