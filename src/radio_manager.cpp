// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cfg.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <initguid.h>
#include <devpkey.h>
#include <devguid.h>
#include <usbiodef.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

#include "adapter_quirks.hpp"
#include "backend_status.hpp"
#include "radio_pipe.hpp"

namespace {
using Path = std::filesystem::path;
constexpr GUID podmotion_winusb_interface{0x6a2f9b41, 0x4c7e, 0x48d3, {0x9a, 0x56, 0x1e, 0x8c, 0x3f, 0x20, 0xb7, 0xd4}};
constexpr GUID winusb_interface{0xdee824ef, 0x729b, 0x4a0e, {0x9c, 0x14, 0xb7, 0x11, 0x7d, 0x33, 0xa8, 0x17}};

[[noreturn]] void fail(const char* action, DWORD error = GetLastError()) {
    throw std::system_error(static_cast<int>(error), std::system_category(), action);
}

class TimestampedLogBuf final : public std::streambuf {
public:
    explicit TimestampedLogBuf(std::streambuf* dest) : dest_(dest), pid_(GetCurrentProcessId()) {}

protected:
    int overflow(int ch) override {
        if (!dest_) return traits_type::eof();
        if (ch == traits_type::eof()) return dest_->pubsync() == 0 ? 0 : traits_type::eof();
        if (line_start_) {
            write_prefix();
            line_start_ = false;
        }
        if (ch == '\n') line_start_ = true;
        return dest_->sputc(static_cast<char>(ch));
    }

    int sync() override {
        return dest_ ? dest_->pubsync() : 0;
    }

private:
    void write_prefix() {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        const auto boot_ms = static_cast<unsigned long long>(GetTickCount64());
        char prefix[96]{};
        const int len = std::snprintf(
            prefix, sizeof(prefix),
            "[%04u-%02u-%02u %02u:%02u:%02u.%03u | boot=%llums | pid=%lu] ",
            unsigned(st.wYear), unsigned(st.wMonth), unsigned(st.wDay),
            unsigned(st.wHour), unsigned(st.wMinute), unsigned(st.wSecond),
            unsigned(st.wMilliseconds), boot_ms, static_cast<unsigned long>(pid_));
        if (len > 0) dest_->sputn(prefix, len);
    }

    std::streambuf* dest_;
    DWORD pid_;
    bool line_start_ = true;
};

class StatusWriter {
public:
    explicit StatusWriter(Path directory)
        : file_(std::move(directory) / L"runtime-status.ini") {
        snap_.pid = GetCurrentProcessId();
    }

    bool publish(backend_status::Phase phase, std::string_view stage,
                 unsigned port = 0, unsigned failures = 0, bool bump_session = false) noexcept {
        try {
            if (bump_session) ++snap_.session;
            snap_.boot_uptime_ms = GetTickCount64();
            snap_.phase = phase;
            snap_.usbip_port = port;
            snap_.failures = failures;
            snap_.stage = backend_status::sanitize_stage_token(stage);

            auto tmp = file_;
            tmp += L"." + std::to_wstring(snap_.pid) + L".tmp";
            const auto payload = backend_status::format_runtime_status(snap_);
            {
                std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
                out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
                out.flush();
                if (!out) {
                    DeleteFileW(tmp.c_str());
                    return false;
                }
            }
            if (!MoveFileExW(tmp.c_str(), file_.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                DeleteFileW(tmp.c_str());
                return false;
            }
            return true;
        } catch (...) { return false; }
    }

private:
    Path file_;
    backend_status::RuntimeSnapshot snap_{};
};

bool radio_pipe_ready() {
    const auto pipe_name = active_radio_pipe();
    return WaitNamedPipeW(pipe_name.c_str(), 1) || GetLastError() == ERROR_SEM_TIMEOUT;
}

class Handle {
public:
    explicit Handle(HANDLE value = nullptr) : value_(value) {}
    ~Handle() { if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const { return value_; }
private:
    HANDLE value_;
};

Path program_directory() {
    wchar_t file[32768]{};
    const auto size = GetModuleFileNameW(nullptr, file, static_cast<DWORD>(std::size(file)));
    if (!size || size == std::size(file)) fail("Locate the radio service executable");
    return Path(file).parent_path();
}

std::wstring command_argument(std::wstring_view word) {
    // Windows argv quoting. Preserve trailing backslashes before the closing quote.
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const auto ch : word) {
        if (ch == L'\\') { ++slashes; continue; }
        result.append(ch == L'\"' ? 2 * slashes + 1 : slashes, L'\\');
        result.push_back(ch);
        slashes = 0;
    }
    result.append(2 * slashes, L'\\');
    result.push_back(L'\"');
    return result;
}

class Child {
public:
    Child(HANDLE job, const Path& program, std::initializer_list<std::wstring> args) {
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        HANDLE reader = nullptr, writer = nullptr;
        if (!CreatePipe(&reader, &writer, &inherit, 0)) fail("Create a radio child output pipe");
        const Handle output(writer);
        const Handle input(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));
        reader_ = reader;
        try {
            if (input.get() == INVALID_HANDLE_VALUE || !SetHandleInformation(reader_, HANDLE_FLAG_INHERIT, 0))
                fail("Set radio child standard handles");
            STARTUPINFOW config{};
            config.cb = sizeof(config);
            config.dwFlags = STARTF_USESTDHANDLES;
            config.hStdInput = input.get();
            config.hStdOutput = config.hStdError = output.get();
            auto line = command_argument(program.wstring());
            for (const auto& arg : args) line += L" " + command_argument(arg);
            PROCESS_INFORMATION process{};
            if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED,
                                nullptr, program.parent_path().c_str(), &config, &process)) fail("Launch a radio backend command");
            process_ = process.hProcess;
            const Handle thread(process.hThread);
            if (!AssignProcessToJobObject(job, process_) || ResumeThread(thread.get()) == DWORD(-1))
                fail("Start the supervised radio backend command");
        } catch (...) { close(); throw; }
    }
    ~Child() { close(); }
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    HANDLE process() const { return process_; }
    bool active() const { return WaitForSingleObject(process_, 0) == WAIT_TIMEOUT; }

    void collect() {
        DWORD available = 0;
        for (int reads = 0; reads < 16 && PeekNamedPipe(reader_, nullptr, 0, nullptr, &available, nullptr) && available; ++reads) {
            char chunk[512];
            DWORD length = 0;
            if (!ReadFile(reader_, chunk, std::min<DWORD>(available, sizeof(chunk)), &length, nullptr) || !length) break;
            if (output_.size() < 8192) output_.append(chunk, length);
        }
    }

    DWORD finish(DWORD timeout) {
        const auto deadline = GetTickCount64() + timeout;
        while (active() && GetTickCount64() < deadline) {
            collect();
            WaitForSingleObject(process_, 75);
        }
        collect();
        if (active()) throw std::runtime_error("The radio backend command timed out: " + output_);
        DWORD code = 0;
        if (!GetExitCodeProcess(process_, &code)) fail("Read radio backend command exit code");
        return code;
    }

    const std::string& output() const { return output_; }
private:
    void close() noexcept {
        if (process_) {
            if (active()) {
                TerminateProcess(process_, ERROR_CANCELLED);
                WaitForSingleObject(process_, 2000);
            }
            CloseHandle(process_);
        }
        if (reader_) CloseHandle(reader_);
    }

    HANDLE process_ = nullptr, reader_ = nullptr;
    std::string output_;
};

class Devices {
public:
    explicit Devices(const GUID* interface = nullptr)
        : set_(interface ? SetupDiGetClassDevsW(interface, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE)
                         : SetupDiCreateDeviceInfoList(nullptr, nullptr)) {
        if (set_ == INVALID_HANDLE_VALUE) fail("Enumerate the radio device interfaces");
    }
    ~Devices() { SetupDiDestroyDeviceInfoList(set_); }
    Devices(const Devices&) = delete;
    Devices& operator=(const Devices&) = delete;
    HDEVINFO get() const { return set_; }
private:
    HDEVINFO set_;
};

bool physical_present(const std::wstring& instance) {
    DEVINST node{};
    return CM_Locate_DevNodeW(&node, const_cast<wchar_t*>(instance.c_str()), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS;
}

std::wstring driver_inf(const std::wstring& instance) {
    const Devices devices;
    SP_DEVINFO_DATA item{};
    item.cbSize = sizeof(item);
    if (!SetupDiOpenDeviceInfoW(devices.get(), instance.c_str(), nullptr, 0, &item)) return {};
    DEVPROPTYPE type = 0;
    wchar_t result[MAX_PATH]{};
    if (!SetupDiGetDevicePropertyW(devices.get(), &item, &DEVPKEY_Device_DriverInfPath, &type,
                                  reinterpret_cast<BYTE*>(result), sizeof(result), nullptr, 0) || type != DEVPROP_TYPE_STRING) return {};
    return result;
}

template <std::size_t N>
std::wstring_view devnode_string(DEVINST device, const DEVPROPKEY& key, wchar_t (&buffer)[N]) {
    DEVPROPTYPE type = 0;
    ULONG size = sizeof(buffer);
    if (CM_Get_DevNode_PropertyW(device, &key, &type, reinterpret_cast<BYTE*>(buffer), &size, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_STRING || size < sizeof(wchar_t) || size > sizeof(buffer) ||
        size % sizeof(wchar_t) != 0) return {};
    const auto length = size / sizeof(wchar_t) - 1;
    if (buffer[length] != L'\0') return {};
    return {buffer, length};
}

struct UsbipAncestry {
    bool under_usbip = false;
    ULONG root_port = 0;
};

ULONG devnode_address(DEVINST device) {
    ULONG address = 0, type = 0, size = sizeof(address);
    if (CM_Get_DevNode_Registry_PropertyW(device, CM_DRP_ADDRESS, &type, &address, &size, 0) != CR_SUCCESS ||
        type != REG_DWORD || size != sizeof(address)) return 0;
    return address;
}

UsbipAncestry find_usbip_ancestry(DEVINST node) {
    DEVINST child = node;
    DEVINST parent{};
    while (CM_Get_Parent(&parent, child, 0) == CR_SUCCESS) {
        wchar_t service[128]{};
        if (adapter::iequals_ascii(devnode_string(parent, DEVPKEY_Device_Service, service), L"usbip2_ude")) {
            return {true, devnode_address(child)};
        }
        child = parent;
    }
    return {};
}

bool native_bluetooth_driver_active(const std::wstring& instance) {
    DEVINST node{};
    if (CM_Locate_DevNodeW(&node, const_cast<wchar_t*>(instance.c_str()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return false;
    wchar_t inf[MAX_PATH]{}, service[128]{};
    GUID class_guid{};
    DEVPROPTYPE type = 0;
    ULONG size = sizeof(class_guid);
    const bool bluetooth_class =
        CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_ClassGuid, &type,
                                 reinterpret_cast<BYTE*>(&class_guid), &size, 0) == CR_SUCCESS &&
        type == DEVPROP_TYPE_GUID && size == sizeof(class_guid) &&
        IsEqualGUID(class_guid, GUID_DEVCLASS_BLUETOOTH);
    return adapter::is_native_bluetooth_driver(
        devnode_string(node, DEVPKEY_Device_DriverInfPath, inf),
        devnode_string(node, DEVPKEY_Device_Service, service),
        bluetooth_class);
}

bool winusb_devnode_ready(DEVINST device) {
    ULONG status = 0, problem = 0;
    if (CM_Get_DevNode_Status(&status, &problem, device, 0) != CR_SUCCESS) return false;
    wchar_t inf[MAX_PATH]{}, service[128]{};
    return adapter::winusb_interface_ready(find_usbip_ancestry(device).under_usbip,
        (status & DN_STARTED) != 0, (status & DN_NEED_RESTART) != 0, problem,
        devnode_string(device, DEVPKEY_Device_DriverInfPath, inf),
        devnode_string(device, DEVPKEY_Device_Service, service));
}

std::wstring find_radio_path(const std::wstring& instance, const GUID& interface_class) {
    const Devices devices(&interface_class);
    for (DWORD index = 0;; ++index) {
        SP_DEVICE_INTERFACE_DATA interface{};
        interface.cbSize = sizeof(interface);
        if (!SetupDiEnumDeviceInterfaces(devices.get(), nullptr, &interface_class, index, &interface)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) return {};
            fail("Enumerate WinUSB radio interfaces");
        }
        DWORD bytes = 0;
        SetupDiGetDeviceInterfaceDetailW(devices.get(), &interface, nullptr, 0, &bytes, nullptr);
        if (bytes < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        std::vector<DWORD> storage((std::size_t(bytes) + sizeof(DWORD) - 1) / sizeof(DWORD));
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(*detail);
        SP_DEVINFO_DATA item{};
        item.cbSize = sizeof(item);
        wchar_t id[MAX_DEVICE_ID_LEN]{};
        if (SetupDiGetDeviceInterfaceDetailW(devices.get(), &interface, detail, bytes, nullptr, &item) &&
            SetupDiGetDeviceInstanceIdW(devices.get(), &item, id, static_cast<DWORD>(std::size(id)), nullptr) &&
            _wcsicmp(id, instance.c_str()) == 0 && winusb_devnode_ready(item.DevInst)) return detail->DevicePath;
    }
}

std::wstring radio_path(const std::wstring& instance) {
    if (auto path = find_radio_path(instance, podmotion_winusb_interface); !path.empty()) return path;
    if (auto path = find_radio_path(instance, winusb_interface); !path.empty()) return path;
    // The hub publishes this interface even when the original driver owns the device.
    return find_radio_path(instance, GUID_DEVINTERFACE_USB_DEVICE);
}

void log_missing_winusb_interface(const std::wstring& instance, std::wstring_view original, std::ostream& log) {
    const auto product = adapter::usb_product(instance);
    if (!product) return;
    char usb[10]{};
    std::snprintf(usb, sizeof(usb), "%04X:%04X", unsigned(product->vid), unsigned(product->pid));
    log << "WinUSB PnP: usb=" << usb;
    if (std::wstring_view(instance).substr(21).starts_with(L"&MI_")) {
        log << " mi=" << static_cast<char>(instance[25]) << static_cast<char>(instance[26]);
    }

    DEVINST device{};
    const auto located = CM_Locate_DevNodeW(&device, const_cast<wchar_t*>(instance.c_str()), CM_LOCATE_DEVNODE_NORMAL);
    if (located == CR_SUCCESS) {
        ULONG status = 0, problem = 0;
        const auto status_result = CM_Get_DevNode_Status(&status, &problem, device, 0);
        if (status_result == CR_SUCCESS) {
            log << " status=0x" << std::hex << status << std::dec << " prob=" << problem;
        } else {
            log << " status_query=0x" << std::hex << status_result << std::dec;
        }

        wchar_t inf_buffer[MAX_PATH]{}, service_buffer[128]{};
        const auto inf = devnode_string(device, DEVPKEY_Device_DriverInfPath, inf_buffer);
        const auto service = devnode_string(device, DEVPKEY_Device_Service, service_buffer);
        log << " inf=" << (inf.empty() ? "unavailable" : adapter::iequals_ascii(inf, L"winusb.inf") ? "winusb" :
                            adapter::iequals_ascii(inf, original) ? "original" : "other")
            << " service=" << (service.empty() ? "unavailable" : adapter::iequals_ascii(service, L"winusb") ? "winusb" : "other");
    } else {
        log << " locate=0x" << std::hex << located << std::dec;
    }

    const auto log_interface = [&](GUID interface_class, std::string_view name) {
        ULONG length = 0;
        const auto listed = CM_Get_Device_Interface_List_SizeW(&length, &interface_class,
            const_cast<wchar_t*>(instance.c_str()), CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
        log << ' ' << name << '=';
        if (listed == CR_SUCCESS) {
            log << (length > 1 ? "present" : "missing");
        } else {
            log << "query-error(0x" << std::hex << listed << std::dec << ')';
        }
    };
    log_interface(podmotion_winusb_interface, "pm_if");
    log_interface(winusb_interface, "winusb_if");
    log_interface(GUID_DEVINTERFACE_USB_DEVICE, "usb_dev_if");
    log << '\n' << std::flush;
}

class ScHandle {
public:
    explicit ScHandle(SC_HANDLE value) : value_(value) {}
    ~ScHandle() { if (value_) CloseServiceHandle(value_); }
    ScHandle(const ScHandle&) = delete;
    ScHandle& operator=(const ScHandle&) = delete;
    SC_HANDLE get() const { return value_; }
private:
    SC_HANDLE value_;
};

bool service_running(const wchar_t* name) {
    const ScHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!manager.get()) fail("Open the Windows service manager");
    const ScHandle service(OpenServiceW(manager.get(), name, SERVICE_QUERY_STATUS));
    if (!service.get()) {
        if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) return false;
        fail("Open the Windows service");
    }
    SERVICE_STATUS status{};
    if (!QueryServiceStatus(service.get(), &status)) fail("Read the Windows service status");
    return status.dwCurrentState == SERVICE_RUNNING;
}

void require_idle_wpods() {
    const ScHandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!manager.get()) fail("Check the Bluetooth adapter owner");
    const ScHandle wpods(OpenServiceW(manager.get(), L"WPodsService", SERVICE_QUERY_STATUS | SERVICE_QUERY_CONFIG));
    if (!wpods.get()) {
        if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) return;
        fail("Check the WPods service");
    }
    SERVICE_STATUS status{};
    if (!QueryServiceStatus(wpods.get(), &status)) fail("Read the WPods service status");
    DWORD bytes = 0;
    QueryServiceConfigW(wpods.get(), nullptr, 0, &bytes);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) fail("Size the WPods service configuration");
    std::vector<std::max_align_t> buffer((bytes + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
    auto* config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buffer.data());
    if (!QueryServiceConfigW(wpods.get(), config, bytes, &bytes)) fail("Read the WPods service configuration");
    if (status.dwCurrentState != SERVICE_STOPPED || config->dwStartType != SERVICE_DISABLED)
        throw std::runtime_error("WPodsService was detected; both services cannot share the Bluetooth adapter. Stop and disable WPodsService first.");
}

std::wstring usbip_controller_instance() {
    constexpr ULONG flags = CM_GETIDLIST_FILTER_SERVICE | CM_GETIDLIST_FILTER_PRESENT;
    ULONG count = 0;
    if (CM_Get_Device_ID_List_SizeW(&count, L"usbip2_ude", flags) != CR_SUCCESS || count <= 1) return {};
    std::vector<wchar_t> instances(count);
    if (CM_Get_Device_ID_ListW(L"usbip2_ude", instances.data(), count, flags) != CR_SUCCESS) return {};
    const std::wstring instance(instances.data());
    constexpr std::wstring_view prefix = L"ROOT\\USB\\";
    if (instance.size() + 2 != count || !adapter::istarts_with_ascii(instance, prefix) ||
        instance.size() != prefix.size() + 4 ||
        instance.find_first_not_of(L"0123456789ABCDEFabcdef", prefix.size()) != std::wstring::npos) return {};
    return instance;
}

std::unordered_set<std::wstring> snapshot_virtual_bt_instances(const std::wstring& physical) {
    std::unordered_set<std::wstring> existing;
    const auto product = adapter::usb_product(physical);
    if (!product) return existing;
    const auto set = SetupDiGetClassDevsW(&GUID_DEVCLASS_BLUETOOTH, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return existing;
    struct DeviceList {
        HDEVINFO set;
        ~DeviceList() { SetupDiDestroyDeviceInfoList(set); }
    } devices{set};
    SP_DEVINFO_DATA item{};
    item.cbSize = sizeof(item);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devices.set, i, &item); ++i) {
        wchar_t id[MAX_DEVICE_ID_LEN]{};
        if (CM_Get_Device_IDW(item.DevInst, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS ||
            _wcsupr_s(id, std::size(id)) != 0 || !_wcsicmp(id, physical.c_str()) ||
            adapter::usb_product(id) != product) continue;
        if (find_usbip_ancestry(item.DevInst).under_usbip) {
            existing.emplace(id);
        }
    }
    return existing;
}

bool virtual_radio_ready(const std::wstring& physical, unsigned attached_port,
                         const std::unordered_set<std::wstring>& pre_existing) {
    const auto product = adapter::usb_product(physical);
    if (!product) return false;
    const auto set = SetupDiGetClassDevsW(&GUID_DEVCLASS_BLUETOOTH, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) fail("Enumerate Bluetooth devices");
    struct DeviceList {
        HDEVINFO set;
        ~DeviceList() { SetupDiDestroyDeviceInfoList(set); }
    } devices{set};
    SP_DEVINFO_DATA item{};
    item.cbSize = sizeof(item);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(devices.set, i, &item); ++i) {
        wchar_t id[MAX_DEVICE_ID_LEN]{};
        ULONG status = 0, problem = 0;
        if (CM_Get_Device_IDW(item.DevInst, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS ||
            _wcsupr_s(id, std::size(id)) != 0 || !_wcsicmp(id, physical.c_str()) || adapter::usb_product(id) != product ||
            CM_Get_DevNode_Status(&status, &problem, item.DevInst, 0) != CR_SUCCESS ||
            !(status & DN_STARTED) || (status & DN_NEED_RESTART) || problem != 0) continue;
        const auto ancestry = find_usbip_ancestry(item.DevInst);
        if (!ancestry.under_usbip) continue;
        if (attached_port != 0 && ancestry.root_port != 0) {
            if (ancestry.root_port != attached_port) continue;
        } else if (pre_existing.contains(id)) {
            continue;
        }
        return true;
    }
    return false;
}

std::string describe_usbip_children() {
    const auto ctrl_id = usbip_controller_instance();
    if (ctrl_id.empty()) return "usbip2_ude=not-found";
    DEVINST ctrl{};
    if (CM_Locate_DevNodeW(&ctrl, const_cast<wchar_t*>(ctrl_id.c_str()), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return "usbip2_ude=not-present";
    ULONG ctrl_status = 0, ctrl_problem = 0;
    CM_Get_DevNode_Status(&ctrl_status, &ctrl_problem, ctrl, 0);
    std::ostringstream out;
    out << "usbip2_ude(status=0x" << std::hex << ctrl_status << std::dec << ",prob=" << ctrl_problem << ")";
    DEVINST child{};
    if (CM_Get_Child(&child, ctrl, 0) != CR_SUCCESS) {
        out << " children=none";
        return out.str();
    }
    const auto describe_usb_identity = [&](DEVINST node) {
        out << "port=" << devnode_address(node);
        wchar_t id[MAX_DEVICE_ID_LEN]{};
        if (CM_Get_Device_IDW(node, id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS || _wcsupr_s(id, std::size(id)) != 0) return;
        if (const auto product = adapter::usb_product(id)) {
            char vp[10]{};
            std::snprintf(vp, sizeof(vp), "%04X:%04X", unsigned(product->vid), unsigned(product->pid));
            out << " usb=" << vp;
        }
    };
    out << " children=[";
    bool first_item = true;
    for (DEVINST cur = child;;) {
        if (!first_item) out << "; ";
        first_item = false;
        ULONG st = 0, prob = 0;
        CM_Get_DevNode_Status(&st, &prob, cur, 0);
        describe_usb_identity(cur);
        out << " status=0x" << std::hex << st << std::dec << " prob=" << prob;
        DEVINST grand{};
        if (CM_Get_Child(&grand, cur, 0) == CR_SUCCESS) {
            out << " sub=(";
            bool sub_first = true;
            for (DEVINST sub = grand;;) {
                if (!sub_first) out << ", ";
                sub_first = false;
                ULONG sst = 0, sprob = 0;
                CM_Get_DevNode_Status(&sst, &sprob, sub, 0);
                out << "0x" << std::hex << sst << std::dec << "/p" << sprob << ' ';
                describe_usb_identity(sub);
                wchar_t buffer[128]{};
                const auto service = devnode_string(sub, DEVPKEY_Device_Service, buffer);
                const bool safe_service = !service.empty() && std::all_of(service.begin(), service.end(), [](wchar_t ch) {
                    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') ||
                           ch == L'_' || ch == L'-' || ch == L'.';
                });
                out << " svc=" << (safe_service ? std::string(service.begin(), service.end()) : "unavailable");
                DEVINST next_sub{};
                if (CM_Get_Sibling(&next_sub, sub, 0) != CR_SUCCESS) break;
                sub = next_sub;
            }
            out << ")";
        }
        DEVINST next{};
        if (CM_Get_Sibling(&next, cur, 0) != CR_SUCCESS) break;
        cur = next;
    }
    out << "]";
    return out.str();
}

unsigned parse_port(std::string_view text, unsigned limit) {
    unsigned port = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), port);
    if (parsed.ec != std::errc() || parsed.ptr != text.data() + text.size() || !port || port > limit)
        throw std::runtime_error("Unexpected USB/IP port response");
    return port;
}

unsigned relay_port(Child& relay, HANDLE stop) {
    const auto deadline = GetTickCount64() + 12000;
    const std::string_view prefix = "USB/IP 127.0.0.1:";
    while (GetTickCount64() < deadline && WaitForSingleObject(stop, 0) == WAIT_TIMEOUT) {
        relay.collect();
        // The physical descriptor summary can precede the listener announcement.
        for (std::string_view output = relay.output(); !output.empty();) {
            const auto newline = output.find('\n');
            const auto line = output.substr(0, newline);
            if (line.starts_with(prefix)) {
                const auto space = line.find(' ', prefix.size());
                if (space != std::string_view::npos)
                    return parse_port(line.substr(prefix.size(), space - prefix.size()), 65535);
            }
            if (newline == std::string_view::npos) break;
            output.remove_prefix(newline + 1);
        }
        if (!relay.active()) break;
        WaitForSingleObject(stop, 80);
    }
    throw std::runtime_error("The radio relay did not open a local listener: " + relay.output());
}

ULONG64 serve_radio(HANDLE job, HANDLE stop, const Path& directory, const Path& usbip,
                    const std::wstring& interface, std::ostream& log, HANDLE refresh = nullptr,
                    const std::function<void(unsigned)>& on_attached = {},
                    const std::function<bool(std::string_view, ULONGLONG, unsigned, bool)>& monitor = {}) {
    const bool fixture = !refresh;
    const Path relay_exe = directory / L"PodMotionRadio.exe";
    Child relay(job, relay_exe, fixture ? std::initializer_list<std::wstring>{L"kernel-fixture", L"auto"} :
                                         std::initializer_list<std::wstring>{L"managed-relay", interface});
    const auto local = relay_port(relay, stop);
    const auto local_port = std::to_wstring(local);
    const auto location = "-> usbip://127.0.0.1:" + std::to_string(local) + "/1-1";
    unsigned port = 0;
    ULONGLONG started = 0;
    const HANDLE handles[]{stop, relay.process(), refresh};
    DWORD result{};
    DWORD interval_ms = fixture ? 4500 : 250;
    std::exception_ptr failure;
    try {
        // Use low-latency (WSK receive events + kernel ring buffer) instead of default zero-copy
        // (wsk_receive_irp.cpp), which unlocks IN URB TransferBuffer MDLs on the next loop iteration
        // after enqueue_for_completion() and can trigger PFN_LIST_CORRUPT (0x4E / 0x9A) in BTHport.
        Child attach(job, usbip, {L"--tcp-port", local_port, L"attach", L"--remote", L"127.0.0.1",
                                 L"--bus-id", L"1-1", L"--once", L"--receive-mode", L"low-latency", L"--terse"});
        if (attach.finish(15000) != 0) throw std::runtime_error("USB/IP attach failed: " + attach.output());
        auto answer = std::string_view(attach.output());
        const auto start = answer.find_first_not_of(" \r\n\t");
        if (start == std::string_view::npos) throw std::runtime_error("USB/IP reported no attached port");
        answer = answer.substr(start, answer.find_last_not_of(" \r\n\t") - start + 1);
        port = parse_port(answer, 255);
        started = GetTickCount64();
        if (on_attached) on_attached(port);
        log << "Bluetooth USB/IP attached to 127.0.0.1:" << local << " on port " << port
            << " (low-latency) at boot uptime " << started << " ms\n" << std::flush;
        do {
            result = WaitForMultipleObjects(fixture ? 2 : 3, handles, FALSE, interval_ms);
            if (result == WAIT_FAILED) fail("Wait for the radio backend");
            if (fixture || result != WAIT_TIMEOUT) break;
            relay.collect();
            interval_ms = monitor(relay.output(), started, port, false) ? 5000 : 250;
        } while (true);
        if (!fixture && result == WAIT_OBJECT_0 + 1) {
            relay.collect();
            monitor(relay.output(), started, port, true);
        }
    } catch (...) { failure = std::current_exception(); }
    try {
        if (port) {
            const auto port_arg = std::to_wstring(port);
            Child inspect(job, usbip, {L"port", port_arg});
            if (inspect.finish(4000) != 0) throw std::runtime_error("USB/IP port query failed: " + inspect.output());
            // A failed import can disappear and its port can already belong to another device.
            if (inspect.output().find(location + "\r\n") != std::string::npos ||
                inspect.output().find(location + "\n") != std::string::npos) {
                Child detach(job, usbip, {L"detach", L"--port", port_arg});
                if (detach.finish(4000) != 0) log << "USB/IP detach reported " << detach.output() << '\n';
            }
        }
    } catch (const std::exception& e) { log << "USB/IP detach: " << e.what() << '\n' << std::flush; }
    try {
        Child cancel(job, usbip, {L"--tcp-port", local_port, L"attach", L"--remote", L"127.0.0.1",
                                 L"--bus-id", L"1-1", L"--stop"});
        if (cancel.finish(4000) != 0) log << "USB/IP reconnect cancellation failed: " << cancel.output() << '\n';
    } catch (const std::exception& e) { log << "USB/IP reconnect cancellation: " << e.what() << '\n' << std::flush; }
    // Detach closes the session socket. Give the relay time to join workers and flush its startup trace.
    WaitForSingleObject(relay.process(), 1000);
    relay.collect();
    if (failure) {
        if (!relay.output().empty()) log << "Relay output: " << relay.output() << '\n' << std::flush;
        std::rethrow_exception(failure);
    }
    if (!fixture && result == WAIT_OBJECT_0 + 1) {
        log << "Bluetooth relay disconnected. " << relay.output() << '\n' << std::flush;
    }
    if (fixture && result != WAIT_TIMEOUT) throw std::runtime_error("The simulated device disconnected before the session finished");
    return GetTickCount64() - started;
}

std::wstring required_setting(const Path& config, const wchar_t* key) {
    wchar_t value[1024]{};
    const auto size = GetPrivateProfileStringW(L"radio", key, L"", value, static_cast<DWORD>(std::size(value)), config.c_str());
    if (!size || size == std::size(value) - 1) throw std::runtime_error("The installed radio configuration is incomplete");
    return value;
}

Path windows_inf(const std::wstring& name) {
    wchar_t directory[MAX_PATH]{};
    const auto size = GetSystemWindowsDirectoryW(directory, static_cast<UINT>(std::size(directory)));
    if (!size || size >= std::size(directory)) fail("Find the Windows WinUSB package");
    return Path(directory) / L"INF" / name;
}

struct ServiceEvents {
    const Handle stop{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    const Handle refresh{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::atomic_bool suspended{false};
    std::atomic_bool shutting_down{false};
    std::atomic_bool keep_adapter{false};
    std::atomic_uint power_changes{0};
    bool running() const { return WaitForSingleObject(stop.get(), 0) == WAIT_TIMEOUT; }
};

enum class OemRestoreResult { ready, reboot_required };

class RadioManager {
public:
    RadioManager() : job_(CreateJobObjectW(nullptr, nullptr)), directory_(program_directory()) {
        if (!job_.get()) fail("Create the radio backend process job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(job_.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
            fail("Set radio backend process lifetime");
    }

    void run(ServiceEvents& events, std::ostream& log, bool try_online_activation) {
        StatusWriter status_writer(directory_);
        status_writer.publish(backend_status::Phase::starting, "service-init", 0, 0, true);

        const auto config = directory_ / L"radio.ini";
        const auto instance = required_setting(config, L"instance");
        const auto original = required_setting(config, L"original-inf");
        const auto section = required_setting(config, L"original-section");
        const Path usbip(required_setting(config, L"usbip"));
        const auto rollback = directory_ / L"rollback.flag";
        const auto reboot_pending = directory_ / L"reboot-required.flag";
        const auto oem_reboot_pending = directory_ / L"oem-reboot-required.flag";
        const auto product = adapter::usb_product(instance);
        const bool oem_inf = original.starts_with(L"oem") && original.ends_with(L".inf") &&
                             original.size() > 7 && original.find_first_not_of(L"0123456789", 3) == original.size() - 4;
        if (!product || (!oem_inf && original != L"bth.inf") ||
            !usbip.is_absolute() || _wcsicmp(usbip.filename().c_str(), L"usbip.exe"))
            throw std::runtime_error("The installed radio configuration is invalid");
        const auto vendor = adapter::vendor(*product);

        // Only the installer starts us with the one-time activation argument.
        // On the next boot an uncommitted first install must never rebind WinUSB.
        const bool interrupted = !try_online_activation && std::filesystem::exists(directory_ / L"installing.flag");
        if (interrupted) {
            log << "Interrupted first install; restoring OEM Bluetooth\n" << std::flush;
            std::ofstream(rollback) << "Interrupted first install\n";
        }

        const auto restore = [&]() -> OemRestoreResult {
            // Only setup may clear this marker after a verified reboot and PnP check.
            if (std::filesystem::exists(oem_reboot_pending)) return OemRestoreResult::reboot_required;
            require_idle_wpods();
            const auto current = driver_inf(instance);
            bool reboot_requested = false;
            if (!_wcsicmp(current.c_str(), L"winusb.inf")) {
                reboot_requested = command({L"bind", instance, windows_inf(original).wstring(), section});
            }
            const auto after = driver_inf(instance);
            const bool exact_original = !_wcsicmp(after.c_str(), original.c_str());
            if (!reboot_requested && !exact_original && !native_bluetooth_driver_active(instance)) {
                status_writer.publish(backend_status::Phase::rollback_failed, "oem-inf-mismatch");
                throw std::runtime_error("OEM Bluetooth recovery incomplete. Use EmergencyRestoreBluetooth.bat.");
            }
            std::error_code marker_error;
            std::filesystem::remove(reboot_pending, marker_error);
            const auto deadline = GetTickCount64() + 20000;
            ULONG dev_status = 0, dev_problem = 0;
            bool need_restart = reboot_requested;
            while (true) {
                DEVINST node{};
                if (CM_Locate_DevNodeW(&node, const_cast<wchar_t*>(instance.c_str()), CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
                    CM_Get_DevNode_Status(&dev_status, &dev_problem, node, 0) == CR_SUCCESS) {
                    if ((dev_status & DN_NEED_RESTART) || dev_problem == CM_PROB_NEED_RESTART) {
                        need_restart = true;
                        break;
                    }
                    if ((dev_status & DN_STARTED) && dev_problem == 0 && !reboot_requested) {
                        log << "Restored the original Windows Bluetooth driver\n" << std::flush;
                        return OemRestoreResult::ready;
                    }
                }
                if (need_restart || GetTickCount64() >= deadline) break;
                Sleep(250);
            }
            if (need_restart) {
                {
                    std::ofstream marker(oem_reboot_pending, std::ios::trunc);
                    marker << "Windows requested a restart to finish restoring the original Bluetooth driver\n" << std::flush;
                    if (!marker) throw std::runtime_error("Could not record the requested OEM restart");
                }
                log << "Windows requested a restart to finish restoring the original Bluetooth driver (status=0x"
                    << std::hex << dev_status << std::dec << ", problem=" << dev_problem << ")\n" << std::flush;
                return OemRestoreResult::reboot_required;
            }
            status_writer.publish(backend_status::Phase::rollback_failed, "oem-device-not-started");
            log << "OEM driver bound, but adapter did not start (status=0x"
                << std::hex << dev_status << std::dec << ", problem=" << dev_problem << ")\n" << std::flush;
            throw std::runtime_error("OEM Bluetooth recovery incomplete. Use EmergencyRestoreBluetooth.bat.");
        };

        unsigned failures = 0;
        bool startup_reset_available = !try_online_activation;
        bool virtual_reset_available = true;
        bool virtual_reset_pending = false;
        ULONGLONG missing_ude_since = 0;
        bool waiting = false;
        unsigned handled_power = 0;
        while (events.running()) {
            if (events.suspended) {
                WaitForSingleObject(events.stop.get(), 500);
                continue;
            }
            // serve_radio may already have consumed the auto-reset wakeup.
            WaitForSingleObject(events.refresh.get(), 0);
            const auto power_before = events.power_changes.load();
            if (power_before != handled_power) {
                handled_power = power_before;
                try_online_activation = false;
                failures = 0;
                startup_reset_available = true;
                virtual_reset_available = true;
                virtual_reset_pending = false;
                missing_ude_since = 0;
                waiting = false;
                log << "System power state resumed; re-arming Bluetooth recovery\n" << std::flush;
                status_writer.publish(backend_status::Phase::retrying, "power-resume");
                WaitForSingleObject(events.stop.get(), 1800);
                continue;
            }
            const bool present = physical_present(instance);
            if (interrupted || std::filesystem::exists(rollback) || std::filesystem::exists(oem_reboot_pending)) {
                if (!present) {
                    status_writer.publish(backend_status::Phase::waiting_adapter, "rollback-adapter-absent", 0, failures);
                    WaitForSingleObject(events.stop.get(), 2000);
                    continue;
                }
                const auto oem_res = restore();
                status_writer.publish(
                    oem_res == OemRestoreResult::reboot_required ? backend_status::Phase::rolled_back_reboot_required
                                                                 : backend_status::Phase::rolled_back,
                    oem_res == OemRestoreResult::reboot_required ? "oem-reboot-required" : "oem-restored",
                    0, failures);
                throw std::runtime_error("Bluetooth takeover is latched off. See the installation recovery instructions.");
            }
            if (!present) {
                if (!waiting) log << "Waiting for the commissioned physical Bluetooth adapter\n" << std::flush;
                waiting = true;
                status_writer.publish(backend_status::Phase::waiting_adapter, "physical-absent", 0, failures);
                WaitForSingleObject(events.stop.get(), 2000);
                continue;
            }
            std::string failure_stage = "relay-error";
            try {
                require_idle_wpods();
                const auto current = driver_inf(instance);
                const bool winusb = !_wcsicmp(current.c_str(), L"winusb.inf");
                if (!service_running(L"usbip2_ude") || current.empty()) {
                    if (!waiting) log << "Waiting for the Bluetooth and USB/IP driver stack\n" << std::flush;
                    waiting = true;
                    status_writer.publish(backend_status::Phase::waiting_usbip, "waiting-driver-stack", 0, failures);
                    const auto now = GetTickCount64();
                    if (!missing_ude_since) missing_ude_since = now;
                    if (!winusb || now - missing_ude_since < 120000) {
                        WaitForSingleObject(events.stop.get(), 2000);
                        continue;
                    }
                    failure_stage = "usbip-unavailable";
                    throw std::runtime_error("USB/IP stayed unavailable while the physical adapter was bound to WinUSB");
                }
                waiting = false;
                missing_ude_since = 0;
                if (!winusb && _wcsicmp(current.c_str(), original.c_str())) {
                    failure_stage = "unexpected-driver";
                    throw std::runtime_error("The commissioned Bluetooth adapter now has a different driver");
                }
                std::wstring interface;
                if (!winusb) {
                    status_writer.publish(backend_status::Phase::activating_winusb, "binding-winusb", 0, failures);
                    const bool activate_now = std::exchange(try_online_activation, false);
                    if (command({L"bind", instance, windows_inf(L"winusb.inf").wstring(), L"WINUSB"})) {
                        if (std::filesystem::exists(reboot_pending)) {
                            failure_stage = "winusb-still-needs-restart";
                            throw std::runtime_error("WinUSB still requires a restart after the previous installation attempt");
                        }
                        if (activate_now && events.running() && !events.suspended && events.power_changes == power_before) {
                            interface = reset_winusb(instance, events, power_before, log, false);
                        }
                        if (!events.running()) break;
                        if (interface.empty()) {
                            {
                                std::ofstream marker(reboot_pending);
                                marker << "Windows requested a restart to activate WinUSB\n" << std::flush;
                                if (!marker) throw std::runtime_error("Could not record the requested WinUSB restart");
                            }
                            status_writer.publish(backend_status::Phase::winusb_reboot_required, "winusb-reboot-pending", 0, failures);
                            log << "Waiting for Windows restart to activate WinUSB\n" << std::flush;
                            WaitForSingleObject(events.stop.get(), INFINITE);
                            break;
                        }
                    }
                }
                if (!events.running() || events.suspended) continue;
                const bool did_virtual_reset =
                    std::exchange(virtual_reset_pending, false) && events.power_changes == power_before;
                if (did_virtual_reset) {
                    status_writer.publish(backend_status::Phase::retrying, "restarting-usbip-controller", 0, failures);
                    restart_usbip_controller(usbip, events, power_before, log);
                    if (!events.running() || events.suspended || !service_running(L"usbip2_ude")) continue;
                }
                // Intel firmware can re-enumerate during startup. Retry attachment before cycling the port,
                // and let an idle USB/IP controller restart try one clean attach before cycling physical USB.
                if (!did_virtual_reset && winusb && adapter::startup_port_reset_due(vendor, failures) &&
                    std::exchange(startup_reset_available, false)) {
                    status_writer.publish(backend_status::Phase::retrying, "resetting-usb-port", 0, failures);
                    interface = reset_winusb(instance, events, power_before, log, true);
                }
                if (!events.running() || events.suspended) continue;
                if (interface.empty()) interface = radio_path(instance);
                for (int poll = 0; interface.empty() && poll < 40 &&
                    WaitForSingleObject(events.stop.get(), 250) == WAIT_TIMEOUT && !events.suspended; ++poll)
                    interface = radio_path(instance);
                if (!events.running() || events.suspended) continue;
                if (interface.empty()) {
                    failure_stage = "winusb-interface-missing";
                    log_missing_winusb_interface(instance, original, log);
                    throw std::runtime_error("The commissioned WinUSB interface did not appear");
                }
                const auto pre_existing_virtual = snapshot_virtual_bt_instances(instance);
                backend_status::RadioReadiness health(GetTickCount64());
                std::size_t logged_relay_offset = 0;
                const auto flush_relay_diagnostics = [&](std::string_view relay_output) {
                    if (logged_relay_offset >= relay_output.size()) return;
                    const auto chunk = relay_output.substr(logged_relay_offset);
                    const auto last_nl = chunk.rfind('\n');
                    if (last_nl == std::string_view::npos) return;
                    const auto complete = chunk.substr(0, last_nl + 1);
                    logged_relay_offset += complete.size();
                    std::size_t pos = 0;
                    while (pos < complete.size()) {
                        const auto end = complete.find('\n', pos);
                        auto line = complete.substr(pos, end - pos);
                        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
                        if (line.starts_with("WinUSB radio:") || line.starts_with("URB ") || line.starts_with("HCI_")) {
                            log << line << '\n' << std::flush;
                        }
                        pos = end + 1;
                    }
                };
                status_writer.publish(backend_status::Phase::enumerating, "attaching-usbip", 0, failures, true);
                serve_radio(
                    job_.get(), events.stop.get(), directory_, usbip, interface, log, events.refresh.get(),
                    [&](unsigned attached_port) {
                        status_writer.publish(backend_status::Phase::enumerating, "usbip-attached", attached_port, failures);
                    },
                    [&](std::string_view relay_output, ULONGLONG attached_at, unsigned attached_port, bool relay_exited) {
                        require_idle_wpods();
                        if (radio_path(instance) != interface || !service_running(L"usbip2_ude")) {
                            failure_stage = "device-or-ude-changed";
                            throw std::runtime_error("Bluetooth device path or USB/IP controller changed");
                        }
                        const auto now = GetTickCount64();
                        if (!health.ready && (relay_exited || now - attached_at >= 4000) &&
                            relay_output.find("First USB/IP transfer received") == std::string_view::npos) {
                            log << "No USB transfers after attach (" << (now - attached_at) << " ms); "
                                << describe_usbip_children() << '\n' << std::flush;
                            virtual_reset_pending = std::exchange(virtual_reset_available, false);
                            failure_stage = "no-usb-transfers";
                            throw std::runtime_error("USB/IP imported the Bluetooth adapter but Windows sent no USB transfers");
                        }
                        if (relay_exited) {
                            if (!health.ready) log << "Bluetooth relay exited during enumeration; " << describe_usbip_children()
                                            << '\n' << std::flush;
                            failure_stage = health.ready ? "relay-disconnected" : "relay-exited-during-enum";
                            return false;
                        }
                        const bool healthy = virtual_radio_ready(instance, attached_port, pre_existing_virtual) && radio_pipe_ready();
                        const bool was_published = health.published_ready;
                        if (health.stable(healthy, now)) {
                            if (!health.published_ready) {
                                std::error_code ec;
                                std::filesystem::remove(reboot_pending, ec);
                                health.published_ready = status_writer.publish(backend_status::Phase::ready, "bluetooth-ready", attached_port, failures);
                                if (health.published_ready) log << "Bluetooth adapter is ready\n" << std::flush;
                                startup_reset_available = false;
                            }
                            flush_relay_diagnostics(relay_output);
                            if (now - *health.ready_since >= 60000) failures = 0;
                        } else {
                            if (was_published) {
                                status_writer.publish(backend_status::Phase::enumerating, "virtual-radio-unready", attached_port, failures);
                            }
                            if (!healthy && health.timed_out(now)) {
                                log << "Virtual Bluetooth enumeration timed out; "
                                    << describe_usbip_children() << '\n' << std::flush;
                                failure_stage = health.ready ? "virtual-radio-lost" : "enumeration-timeout";
                                throw std::runtime_error("The USB/IP Bluetooth adapter did not enumerate or no longer responds");
                            }
                        }
                        return health.published_ready;
                    });
                if (events.running() && !events.suspended) {
                    if (events.power_changes != power_before) continue;
                    if (physical_present(instance)) ++failures;
                    status_writer.publish(backend_status::Phase::retrying, failure_stage, 0, failures);
                    if (!virtual_reset_pending) WaitForSingleObject(events.stop.get(), 1500);
                }
            } catch (const std::exception& e) {
                if (events.power_changes != power_before) continue;
                if (events.running() && !events.suspended && physical_present(instance)) ++failures;
                status_writer.publish(backend_status::Phase::retrying, failure_stage, 0, failures);
                log << e.what() << '\n' << std::flush;
            }
            if (failures >= 3 && events.running()) {
                std::ofstream marker(rollback, std::ios::trunc);
                marker << "Repeated Bluetooth takeover failures\n" << std::flush;
                if (!marker) {
                    if (physical_present(instance)) {
                        const auto oem_res = restore();
                        status_writer.publish(
                            oem_res == OemRestoreResult::reboot_required ? backend_status::Phase::rolled_back_reboot_required
                                                                         : backend_status::Phase::rolled_back,
                            "rollback-marker-write-failed", 0, failures);
                    }
                    throw std::runtime_error("Could not persist the Bluetooth rollback marker");
                }
                log << "Bluetooth takeover failed three times. Rolling back to OEM Bluetooth.\n" << std::flush;
                continue;
            }
            if (!virtual_reset_pending) {
                WaitForSingleObject(events.stop.get(), 1500);
            } else {
                WaitForSingleObject(events.stop.get(), 200);
            }
        }
        if (events.keep_adapter) {
            status_writer.publish(backend_status::Phase::stopped, "stopped-keep-adapter", 0, failures);
            log << "Stopped the radio service while keeping the WinUSB adapter bound\n" << std::flush;
        } else if (!events.shutting_down && physical_present(instance) && !_wcsicmp(driver_inf(instance).c_str(), L"winusb.inf")) {
            const auto oem_res = restore();
            status_writer.publish(
                oem_res == OemRestoreResult::reboot_required ? backend_status::Phase::rolled_back_reboot_required
                                                             : backend_status::Phase::stopped,
                oem_res == OemRestoreResult::reboot_required ? "stopped-oem-reboot-required" : "stopped-oem-restored",
                0, failures);
        } else {
            status_writer.publish(backend_status::Phase::stopped,
                                  events.shutting_down ? "system-shutdown" : "stopped", 0, failures);
        }
    }

    void fixture(HANDLE stop, const Path& usbip) {
        serve_radio(job_.get(), stop, directory_, usbip, {}, std::cout);
    }
private:
    void restart_usbip_controller(const Path& usbip, const ServiceEvents& events,
                                  unsigned power_before, std::ostream& log) {
        try {
            const auto instance = usbip_controller_instance();
            if (instance.empty()) throw std::runtime_error("Could not identify a single USB/IP virtual controller");
            wchar_t system[32768]{};
            const auto length = GetSystemDirectoryW(system, static_cast<UINT>(std::size(system)));
            if (!length || length >= std::size(system)) fail("Locate the Windows system directory");

            Child persistent(job_.get(), usbip, {L"list", L"--stashed"});
            if (persistent.finish(4000) != 0 || persistent.output().find_first_not_of(" \r\n\t") != std::string::npos)
                throw std::runtime_error("USB/IP persistent devices are configured or their status is unknown");
            Child imports(job_.get(), usbip, {L"port"});
            if (imports.finish(4000) != 0 || imports.output().find_first_not_of(" \r\n\t") != std::string::npos)
                throw std::runtime_error("USB/IP devices are still imported or their status is unknown");
            require_idle_wpods();
            if (!events.running() || events.suspended || events.power_changes != power_before) return;

            log << "Restarting the idle USB/IP virtual controller before retrying Bluetooth\n" << std::flush;
            Child restart(job_.get(), Path(system) / L"pnputil.exe", {L"/restart-device", instance});
            if (restart.finish(15000) != 0) throw std::runtime_error("Windows did not restart the USB/IP virtual controller");
            log << "USB/IP virtual controller restarted at boot uptime " << GetTickCount64() << " ms\n" << std::flush;
        } catch (const std::exception& e) {
            log << "USB/IP virtual controller recovery skipped or failed: " << e.what() << '\n' << std::flush;
        }
    }

    std::wstring reset_winusb(const std::wstring& instance, ServiceEvents& events,
                              unsigned power_before, std::ostream& log, bool startup_retry) {
        log << (startup_retry ? "Retrying startup after resetting the Bluetooth USB port\n"
                              : "Trying to activate WinUSB by resetting the Bluetooth USB port\n") << std::flush;
        try {
            require_idle_wpods();
            Child reset(job_.get(), directory_ / L"PodMotionRadioSetup.exe",
                        {startup_retry ? L"reset-startup-port" : L"reset-winusb-port", instance});
            if (reset.finish(15000) != 0) {
                log << "Bluetooth USB port reset did not complete: " << reset.output() << std::flush;
                if (startup_retry) return {};
            } else if (WaitForSingleObject(events.stop.get(), 1000) != WAIT_TIMEOUT) {
                return {};
            }

            const auto deadline = GetTickCount64() + 15000;
            while (events.running() && !events.suspended && events.power_changes == power_before) {
                auto path = radio_path(instance);
                if (!path.empty()) {
                    log << (startup_retry ? "WinUSB is ready after the startup port reset\n"
                                          : "WinUSB is ready without restarting Windows\n") << std::flush;
                    return path;
                }
                if (GetTickCount64() >= deadline || WaitForSingleObject(events.stop.get(), 250) != WAIT_TIMEOUT) break;
            }
        } catch (const std::exception& e) {
            log << "WinUSB online activation failed: " << e.what() << '\n' << std::flush;
        }
        return {};
    }

    bool command(std::initializer_list<std::wstring> args) {
        Child setup(job_.get(), directory_ / L"PodMotionRadioSetup.exe", args);
        const auto code = setup.finish(50000);
        if (code != 0 && code != ERROR_SUCCESS_REBOOT_REQUIRED)
            throw std::runtime_error("Bluetooth driver setup failed: " + setup.output());
        return code == ERROR_SUCCESS_REBOOT_REQUIRED;
    }

    const Handle job_;
    const Path directory_;
};

class Service {
public:
    void run(bool try_online_activation) {
        status_ = RegisterServiceCtrlHandlerExW(podmotion_radio_service, handler, this);
        if (!status_) return;
        report(SERVICE_START_PENDING);
        DWORD result = NO_ERROR;
        try {
            if (!events_.stop.get() || !events_.refresh.get()) fail("Create service events");
            const auto dir = program_directory();
            const auto file = dir / L"radio-service.log";
            std::error_code ec;
            if (std::filesystem::exists(file, ec) && std::filesystem::file_size(file, ec) > 256 * 1024) {
                const auto prev = dir / L"radio-service.prev.log";
                MoveFileExW(file.c_str(), prev.c_str(), MOVEFILE_REPLACE_EXISTING);
            }
            std::ofstream raw_log(file, std::ios::app);
            if (!raw_log) throw std::runtime_error("Cannot open the radio service log");
            TimestampedLogBuf ts_buf(raw_log.rdbuf());
            std::ostream log(&ts_buf);
            log << "PodMotionRadioService v0.3.9 starting (online_activation="
                << (try_online_activation ? 1 : 0) << ")\n" << std::flush;
            report(SERVICE_RUNNING);
            try { RadioManager{}.run(events_, log, try_online_activation); }
            catch (const std::exception& e) { log << e.what() << '\n' << std::flush; result = ERROR_GEN_FAILURE; }
        } catch (const std::exception&) { result = ERROR_GEN_FAILURE; }
        report(SERVICE_STOPPED, result);
    }
private:
    static constexpr DWORD control_stop_keep_adapter = 128;

    static DWORD WINAPI handler(DWORD control, DWORD event, void*, void* context) {
        auto& service = *static_cast<Service*>(context);
        if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_PRESHUTDOWN ||
            control == control_stop_keep_adapter) {
            if (control == control_stop_keep_adapter) service.events_.keep_adapter = true;
            service.events_.shutting_down = control == SERVICE_CONTROL_PRESHUTDOWN;
            service.report(SERVICE_STOP_PENDING);
            SetEvent(service.events_.stop.get());
        }
        if (control == SERVICE_CONTROL_POWEREVENT &&
            (event == PBT_APMSUSPEND || event == PBT_APMRESUMEAUTOMATIC || event == PBT_APMRESUMESUSPEND)) {
            const bool suspending = event == PBT_APMSUSPEND;
            const bool was_suspended = service.events_.suspended.exchange(suspending);
            // A user-present notification can follow RESUMEAUTOMATIC for the same wake.
            if (suspending || was_suspended || event == PBT_APMRESUMEAUTOMATIC) {
                ++service.events_.power_changes;
                SetEvent(service.events_.refresh.get());
            }
        }
        return NO_ERROR;
    }

    void report(DWORD state, DWORD error = NO_ERROR) const {
        const bool pending = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING;
        SERVICE_STATUS status{SERVICE_WIN32_OWN_PROCESS, state,
            state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_PRESHUTDOWN | SERVICE_ACCEPT_POWEREVENT : 0u,
            error, 0, pending ? 1u : 0u, pending ? 80000u : 0u};
        SetServiceStatus(status_, &status);
    }

    ServiceEvents events_;
    SERVICE_STATUS_HANDLE status_ = nullptr;
};

void WINAPI service_main(DWORD argc, wchar_t** argv) {
    static Service service;
    service.run(argc == 2 && std::wstring_view(argv[1]) == L"activate-winusb-online");
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    try {
        if (argc == 3 && std::wstring_view(argv[1]) == L"fixture") {
            const Handle stop(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            if (!stop.get()) fail("Create fixture event");
            RadioManager{}.fixture(stop.get(), std::filesystem::absolute(argv[2]));
            return 0;
        }
        wchar_t name[] = L"PodMotionRadio";
        SERVICE_TABLE_ENTRYW table[]{{name, service_main}, {nullptr, nullptr}};
        if (!StartServiceCtrlDispatcherW(table)) fail("Start the PodMotion radio service dispatcher");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
