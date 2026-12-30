// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cfg.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <winioctl.h>
#include <initguid.h>
#include <devpkey.h>
#include <devguid.h>
#include <usbioctl.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <iostream>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "adapter_quirks.hpp"

namespace {
[[noreturn]] void fail(const char* operation) {
    const auto code = GetLastError();
    throw std::system_error(static_cast<int>(code), std::system_category(), operation);
}

std::string to_utf8(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                        out.data(), size, nullptr, nullptr);
    for (char& ch : out) {
        if (ch == '|' || ch == '\r' || ch == '\n') ch = ' ';
    }
    return out;
}

std::wstring read_string_property(HDEVINFO set, SP_DEVINFO_DATA& device, const DEVPROPKEY& key) {
    DEVPROPTYPE type = 0;
    DWORD required = 0;
    if (!SetupDiGetDevicePropertyW(set, &device, &key, &type, nullptr, 0, &required, 0) &&
        GetLastError() == ERROR_INSUFFICIENT_BUFFER && type == DEVPROP_TYPE_STRING && required >= sizeof(wchar_t)) {
        std::wstring buf(required / sizeof(wchar_t), L'\0');
        if (SetupDiGetDevicePropertyW(set, &device, &key, &type,
                                      reinterpret_cast<BYTE*>(buf.data()), required, nullptr, 0)) {
            while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
            return buf;
        }
    }
    return {};
}

std::vector<std::wstring> read_string_list_property(HDEVINFO set, SP_DEVINFO_DATA& device, const DEVPROPKEY& key) {
    DEVPROPTYPE type = 0;
    DWORD required = 0;
    std::vector<wchar_t> buffer;
    if (!SetupDiGetDevicePropertyW(set, &device, &key, &type, nullptr, 0, &required, 0) &&
        GetLastError() == ERROR_INSUFFICIENT_BUFFER && type == DEVPROP_TYPE_STRING_LIST && required >= sizeof(wchar_t)) {
        buffer.resize(required / sizeof(wchar_t) + 1, L'\0');
        if (!SetupDiGetDevicePropertyW(set, &device, &key, &type,
                                       reinterpret_cast<BYTE*>(buffer.data()), required, nullptr, 0)) {
            buffer.clear();
        }
    }
    std::vector<std::wstring> out;
    for (std::size_t pos = 0; pos < buffer.size() && buffer[pos] != L'\0';) {
        std::wstring entry(buffer.data() + pos);
        pos += entry.size() + 1;
        out.push_back(std::move(entry));
    }
    return out;
}

class DeviceInfoSet {
public:
    DeviceInfoSet() : set_(SetupDiCreateDeviceInfoList(nullptr, nullptr)) {
        if (set_ == INVALID_HANDLE_VALUE) fail("Create device information set");
    }
    explicit DeviceInfoSet(HDEVINFO existing) : set_(existing) {
        if (set_ == INVALID_HANDLE_VALUE) fail("Enumerate present USB devices");
    }
    ~DeviceInfoSet() { SetupDiDestroyDeviceInfoList(set_); }
    DeviceInfoSet(const DeviceInfoSet&) = delete;
    DeviceInfoSet& operator=(const DeviceInfoSet&) = delete;
    HDEVINFO get() const { return set_; }
private:
    HDEVINFO set_;
};

class RegKeyHandle {
public:
    explicit RegKeyHandle(HKEY key) : key_(key) {}
    ~RegKeyHandle() { if (valid()) RegCloseKey(key_); }
    RegKeyHandle(const RegKeyHandle&) = delete;
    RegKeyHandle& operator=(const RegKeyHandle&) = delete;
    bool valid() const { return key_ != nullptr && key_ != INVALID_HANDLE_VALUE; }
    HKEY get() const { return key_; }
private:
    HKEY key_;
};

std::vector<wchar_t> read_reg_string_value(HKEY key, const wchar_t* value_name) {
    DWORD type = 0, bytes = 0;
    const auto status = RegQueryValueExW(key, value_name, nullptr, &type, nullptr, &bytes);
    if (status != ERROR_SUCCESS || (type != REG_MULTI_SZ && type != REG_SZ) || bytes < sizeof(wchar_t)) return {};
    std::vector<wchar_t> buffer((bytes + sizeof(wchar_t) - 1) / sizeof(wchar_t) + 2, L'\0');
    if (RegQueryValueExW(key, value_name, nullptr, &type, reinterpret_cast<BYTE*>(buffer.data()), &bytes) != ERROR_SUCCESS) {
        return {};
    }
    return buffer;
}

void ensure_winusb_interface_guid(HDEVINFO set, SP_DEVINFO_DATA& device) {
    // Inbox winusb.inf has an empty [WINUSB.NT.HW] section; composite (&MI_00) USB nodes
    // do not get GUID_DEVINTERFACE_USB_DEVICE from usbccgp.sys, so winusb.sys exposes no
    // device interface unless DeviceInterfaceGUIDs is registered under Device Parameters.
    const RegKeyHandle key(SetupDiCreateDevRegKeyW(set, &device, DICS_FLAG_GLOBAL, 0, DIREG_DEV, nullptr, nullptr));
    if (!key.valid()) fail("Open the Bluetooth device parameters key for WinUSB interface registration");
    auto existing = read_reg_string_value(key.get(), L"DeviceInterfaceGUIDs");
    if (existing.empty()) existing = read_reg_string_value(key.get(), L"DeviceInterfaceGUID");
    const auto updated = adapter::with_interface_guid(existing, adapter::podmotion_winusb_interface_guid);
    const auto status = RegSetValueExW(key.get(), L"DeviceInterfaceGUIDs", 0, REG_MULTI_SZ,
                                       reinterpret_cast<const BYTE*>(updated.data()),
                                       static_cast<DWORD>(updated.size() * sizeof(wchar_t)));
    if (status != ERROR_SUCCESS) {
        SetLastError(static_cast<DWORD>(status));
        fail("Write DeviceInterfaceGUIDs for WinUSB");
    }
}

void remove_winusb_interface_guid(HDEVINFO set, SP_DEVINFO_DATA& device) noexcept {
    const RegKeyHandle key(SetupDiOpenDevRegKey(set, &device, DICS_FLAG_GLOBAL, 0, DIREG_DEV,
                                                KEY_QUERY_VALUE | KEY_SET_VALUE));
    if (!key.valid()) return;
    const auto existing = read_reg_string_value(key.get(), L"DeviceInterfaceGUIDs");
    if (existing.empty()) return;
    const auto updated = adapter::without_interface_guid(existing, adapter::podmotion_winusb_interface_guid);
    if (updated.empty()) {
        RegDeleteValueW(key.get(), L"DeviceInterfaceGUIDs");
    } else {
        RegSetValueExW(key.get(), L"DeviceInterfaceGUIDs", 0, REG_MULTI_SZ,
                       reinterpret_cast<const BYTE*>(updated.data()),
                       static_cast<DWORD>(updated.size() * sizeof(wchar_t)));
    }
}

bool install(HDEVINFO set, SP_DEVINFO_DATA& device, SP_DRVINFO_DATA_W* driver) {
    const auto library = LoadLibraryExW(L"newdev.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library) fail("Load the Windows device installation API");
    const auto symbol = GetProcAddress(library, "DiInstallDevice");
    using DiInstall = BOOL (WINAPI*)(HWND, HDEVINFO, SP_DEVINFO_DATA*, SP_DRVINFO_DATA_W*, DWORD, BOOL*);
    const auto invoke = std::bit_cast<DiInstall>(symbol);
    BOOL reboot = FALSE;
    const bool installed = invoke && invoke(nullptr, set, &device, driver, 0, &reboot);
    const auto error = installed ? ERROR_SUCCESS : GetLastError();
    FreeLibrary(library);
    if (!installed) {
        SetLastError(error);
        fail("Install the selected driver on the USB device instance");
    }
    if (reboot) std::cout << "The driver replacement requires a reboot\n";
    return reboot != FALSE;
}

bool matches_section(const std::wstring& inf_path, const wchar_t* model_section, const wchar_t* recorded_section) {
    if (_wcsicmp(model_section, recorded_section) == 0) return true;
    const auto length = std::wcslen(model_section);
    if (_wcsnicmp(model_section, recorded_section, length) || recorded_section[length] != L'.') return false;
    const auto inf = SetupOpenInfFileW(inf_path.c_str(), nullptr, INF_STYLE_WIN4, nullptr);
    if (inf == INVALID_HANDLE_VALUE) fail("Open the INF to resolve its platform-specific section");
    wchar_t decorated[LINE_LEN]{};
    const auto resolved = SetupDiGetActualSectionToInstallW(inf, model_section, decorated, std::size(decorated), nullptr, nullptr);
    SetupCloseInfFile(inf);
    return resolved && _wcsicmp(decorated, recorded_section) == 0;
}

bool is_virtual_usbip_descendant(DEVINST node) {
    auto current = node;
    while (CM_Get_Parent(&current, current, 0) == CR_SUCCESS) {
        wchar_t service[128]{};
        DEVPROPTYPE type = 0;
        ULONG size = sizeof(service);
        if (CM_Get_DevNode_PropertyW(current, &DEVPKEY_Device_Service, &type,
                                     reinterpret_cast<BYTE*>(service), &size, 0) == CR_SUCCESS &&
            type == DEVPROP_TYPE_STRING && _wcsicmp(service, L"usbip2_ude") == 0) {
            return true;
        }
    }
    return false;
}

bool check_bluetooth_candidate(HDEVINFO set, SP_DEVINFO_DATA& device, std::wstring_view instance) {
    std::wstring upper(instance);
    for (auto& ch : upper) ch = static_cast<wchar_t>(std::towupper(ch));

    GUID class_guid{};
    DEVPROPTYPE type = 0;
    const bool has_class = SetupDiGetDevicePropertyW(set, &device, &DEVPKEY_Device_ClassGuid, &type,
                                                     reinterpret_cast<BYTE*>(&class_guid), sizeof(class_guid),
                                                     nullptr, 0) && type == DEVPROP_TYPE_GUID;
    const bool bluetooth_class = has_class && IsEqualGUID(class_guid, GUID_DEVCLASS_BLUETOOTH);

    const auto compat_strings = read_string_list_property(set, device, DEVPKEY_Device_CompatibleIds);
    std::vector<std::wstring_view> compat_views;
    compat_views.reserve(compat_strings.size());
    for (const auto& s : compat_strings) compat_views.emplace_back(s);

    const bool virtual_parent = is_virtual_usbip_descendant(device.DevInst);
    return adapter::can_bind_winusb(upper, bluetooth_class, compat_views, virtual_parent);
}

void verify_bluetooth_target(HDEVINFO set, SP_DEVINFO_DATA& device, std::wstring_view instance) {
    if (!check_bluetooth_candidate(set, device, instance)) {
        throw std::runtime_error("Refusing to bind WinUSB to a non-Bluetooth or virtual USB device instance.");
    }
}

std::wstring usb_hub_path(DEVINST hub) {
    wchar_t id[MAX_DEVICE_ID_LEN]{};
    auto hub_interface = GUID_DEVINTERFACE_USB_HUB;
    ULONG length = 0;
    if (CM_Get_Device_IDW(hub, id, static_cast<ULONG>(std::size(id)), 0) != CR_SUCCESS ||
        CM_Get_Device_Interface_List_SizeW(&length, &hub_interface, id, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS ||
        length <= 1) return {};
    std::vector<wchar_t> paths(length);
    if (CM_Get_Device_Interface_ListW(&hub_interface, id, paths.data(), length, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
        return {};
    const std::wstring path(paths.data());
    if (path.size() + 2 != length) return {};
    return path;
}

bool composite_functions_are_bluetooth_only(DEVINST composite_parent, DEVINST target_radio,
                                            const adapter::Product& expected_product) {
    DEVINST child{};
    if (CM_Get_Child(&child, composite_parent, 0) != CR_SUCCESS) return false;
    bool saw_target = false;
    for (DEVINST cur = child;;) {
        if (cur == target_radio) saw_target = true;
        wchar_t child_id[MAX_DEVICE_ID_LEN]{};
        if (CM_Get_Device_IDW(cur, child_id, static_cast<ULONG>(std::size(child_id)), 0) != CR_SUCCESS)
            return false;
        if (adapter::usb_product(child_id) != expected_product) return false;
        if (cur != target_radio) {
            GUID cls{};
            DEVPROPTYPE type = 0;
            ULONG size = sizeof(cls);
            const bool is_bt_class = CM_Get_DevNode_PropertyW(cur, &DEVPKEY_Device_ClassGuid, &type,
                                                              reinterpret_cast<BYTE*>(&cls), &size, 0) == CR_SUCCESS &&
                                     type == DEVPROP_TYPE_GUID && IsEqualGUID(cls, GUID_DEVCLASS_BLUETOOTH);
            if (!is_bt_class) {
                ULONG compat_bytes = 0;
                DEVPROPTYPE compat_type = 0;
                CM_Get_DevNode_PropertyW(cur, &DEVPKEY_Device_CompatibleIds, &compat_type, nullptr, &compat_bytes, 0);
                if (compat_type != DEVPROP_TYPE_STRING_LIST || compat_bytes < sizeof(wchar_t)) return false;
                std::vector<wchar_t> compat(compat_bytes / sizeof(wchar_t) + 1, L'\0');
                if (CM_Get_DevNode_PropertyW(cur, &DEVPKEY_Device_CompatibleIds, &compat_type,
                                             reinterpret_cast<BYTE*>(compat.data()), &compat_bytes, 0) != CR_SUCCESS)
                    return false;
                bool allowed_aux = false;
                for (std::size_t pos = 0; pos < compat.size() && compat[pos] != L'\0';) {
                    const std::wstring_view cid(compat.data() + pos);
                    pos += cid.size() + 1;
                    // Allow Bluetooth wireless/SCO interfaces (Class_E0) and same-chip vendor diagnostic interfaces (Class_FF).
                    if (adapter::istarts_with_ascii(cid, L"USB\\Class_E0") ||
                        adapter::istarts_with_ascii(cid, L"USB\\Class_FF")) {
                        allowed_aux = true;
                        break;
                    }
                }
                if (!allowed_aux) return false;
            }
        }
        DEVINST next{};
        const auto cr = CM_Get_Sibling(&next, cur, 0);
        if (cr == CR_NO_SUCH_DEVNODE) break;
        if (cr != CR_SUCCESS) return false;
        cur = next;
    }
    return saw_target;
}

void reset_winusb_port(wchar_t* instance, bool startup_retry) {
    const auto product = adapter::usb_product(instance);
    DEVINST radio{};
    if (!product || CM_Locate_DevNodeW(&radio, instance, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        throw std::runtime_error("The physical Bluetooth controller is no longer present");
    const DeviceInfoSet devices;
    SP_DEVINFO_DATA device{};
    device.cbSize = sizeof(device);
    if (!SetupDiOpenDeviceInfoW(devices.get(), instance, nullptr, 0, &device)) fail("Open the Bluetooth controller");
    if (device.DevInst != radio) throw std::runtime_error("The Bluetooth controller changed before the USB port reset");
    verify_bluetooth_target(devices.get(), device, instance);
    ULONG status = 0, problem = 0;
    if (!adapter::iequals_ascii(read_string_property(devices.get(), device, DEVPKEY_Device_DriverInfPath), L"winusb.inf") ||
        CM_Get_DevNode_Status(&status, &problem, radio, 0) != CR_SUCCESS)
        throw std::runtime_error("Could not verify the Bluetooth controller's WinUSB state");
    const bool pending_restart = (status & DN_NEED_RESTART) || problem == CM_PROB_NEED_RESTART;
    if (startup_retry && (pending_restart || !(status & DN_STARTED) || problem))
        throw std::runtime_error("The Bluetooth controller is not running on WinUSB");
    if (!startup_retry && !pending_restart)
        throw std::runtime_error("Windows did not confirm a pending WinUSB restart on the Bluetooth controller");

    // Ensure composite (&MI_00) nodes bound by older builds also publish a WinUSB interface after port reset.
    ensure_winusb_interface_guid(devices.get(), device);

    auto port_device = radio;
    if (std::wstring_view(instance).substr(21).starts_with(L"&MI_")) {
        if (CM_Get_Parent(&port_device, radio, 0) != CR_SUCCESS ||
            !composite_functions_are_bluetooth_only(port_device, radio, *product))
            throw std::runtime_error("The Bluetooth USB port is shared with another function");
    }
    DEVINST hub{};
    ULONG port = 0, type = 0, size = sizeof(port);
    if (CM_Get_Parent(&hub, port_device, 0) != CR_SUCCESS ||
        CM_Get_DevNode_Registry_PropertyW(port_device, CM_DRP_ADDRESS, &type, &port, &size, 0) != CR_SUCCESS ||
        type != REG_DWORD || size != sizeof(port) || !port)
        throw std::runtime_error("Could not identify the Bluetooth controller's USB port");
    const auto path = usb_hub_path(hub);
    if (path.empty()) throw std::runtime_error("Could not identify the Bluetooth controller's physical USB hub");

    const auto handle = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) fail("Open the physical USB hub");
    alignas(USB_NODE_CONNECTION_INFORMATION_EX)
        std::byte storage[sizeof(USB_NODE_CONNECTION_INFORMATION_EX) + 32 * sizeof(USB_PIPE_INFO)]{};
    auto* connection = new (storage) USB_NODE_CONNECTION_INFORMATION_EX{};
    connection->ConnectionIndex = port;
    DWORD returned = 0;
    const bool queried = DeviceIoControl(handle, IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX, storage, sizeof(storage),
                                         storage, sizeof(storage), &returned, nullptr);
    if (!queried || returned < sizeof(*connection) || connection->ConnectionStatus != DeviceConnected ||
        connection->DeviceDescriptor.idVendor != product->vid || connection->DeviceDescriptor.idProduct != product->pid) {
        CloseHandle(handle);
        throw std::runtime_error("The USB port no longer reports the selected Bluetooth controller");
    }
    DEVINST present{};
    if (CM_Locate_DevNodeW(&present, instance, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS || present != radio) {
        CloseHandle(handle);
        throw std::runtime_error("The Bluetooth controller changed before the USB port reset");
    }
    USB_CYCLE_PORT_PARAMS cycle{port, 0};
    const bool reset = DeviceIoControl(handle, IOCTL_USB_HUB_CYCLE_PORT, &cycle, sizeof(cycle),
                                       &cycle, sizeof(cycle), &returned, nullptr);
    const auto error = reset ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    if (!reset) {
        SetLastError(error);
        fail("Reset the Bluetooth USB port");
    }
    if (cycle.StatusReturned != 0) throw std::runtime_error("The USB hub rejected the Bluetooth port reset");
}

int list_physical_adapters() {
    SetConsoleOutputCP(CP_UTF8);
    const DeviceInfoSet devices(SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT));

    struct Entry {
        std::wstring instance;
        std::string policy;
        std::wstring inf;
        std::wstring name;
        bool preferred = false;
    };
    std::vector<Entry> found;

    for (DWORD index = 0;; ++index) {
        SP_DEVINFO_DATA dev{};
        dev.cbSize = sizeof(dev);
        if (!SetupDiEnumDeviceInfo(devices.get(), index, &dev)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) break;
            continue;
        }
        wchar_t instance_buf[MAX_DEVICE_ID_LEN]{};
        if (!SetupDiGetDeviceInstanceIdW(devices.get(), &dev, instance_buf,
                                         static_cast<DWORD>(std::size(instance_buf)), nullptr)) {
            continue;
        }
        std::wstring upper(instance_buf);
        for (auto& ch : upper) ch = static_cast<wchar_t>(std::towupper(ch));
        if (!check_bluetooth_candidate(devices.get(), dev, upper)) continue;

        const auto product = adapter::usb_product(upper);
        if (!product) continue;
        const bool is_mtk = adapter::is_mediatek_bluetooth_instance(upper);
        const bool verified = is_mtk && *product == adapter::tested_mediatek;
        const auto compat_strings = read_string_list_property(devices.get(), dev, DEVPKEY_Device_CompatibleIds);
        std::vector<std::wstring_view> compat_views;
        for (const auto& s : compat_strings) compat_views.emplace_back(s);
        if (!is_mtk && !adapter::has_classic_hci_compatible_id(compat_views)) continue;

        std::wstring name = read_string_property(devices.get(), dev, DEVPKEY_Device_FriendlyName);
        if (name.empty()) name = read_string_property(devices.get(), dev, DEVPKEY_Device_DeviceDesc);
        if (name.empty()) name = L"USB Bluetooth Controller";
        std::wstring inf = read_string_property(devices.get(), dev, DEVPKEY_Device_DriverInfPath);
        if (inf.empty()) inf = L"unknown";

        found.push_back({
            std::move(upper),
            verified ? "mediatek" : "standard",
            std::move(inf),
            std::move(name),
            verified,
        });
    }

    std::stable_sort(found.begin(), found.end(), [](const Entry& a, const Entry& b) {
        return a.preferred > b.preferred;
    });

    for (const auto& e : found) {
        std::cout << to_utf8(e.instance) << '|' << e.policy << '|'
                  << to_utf8(e.inf) << '|' << to_utf8(e.name) << '\n';
    }
    return 0;
}

bool select_driver(bool change, const wchar_t* instance, const wchar_t* inf = nullptr, const wchar_t* section = nullptr) {
    const DeviceInfoSet devices;
    SP_DEVINFO_DATA device{};
    device.cbSize = sizeof(device);
    if (!SetupDiOpenDeviceInfoW(devices.get(), instance, nullptr, 0, &device)) fail("Open the specified USB device instance");
    if (!inf) {
        const bool reboot = install(devices.get(), device, nullptr);
        remove_winusb_interface_guid(devices.get(), device);
        return reboot;
    }
    const auto inf_path = std::filesystem::absolute(inf).wstring();
    const auto inf_name = std::filesystem::path(inf_path).filename().wstring();
    const bool targeting_winusb = _wcsicmp(inf_name.c_str(), L"winusb.inf") == 0 ||
                                  (section && _wcsicmp(section, L"WINUSB") == 0);
    if (!change || targeting_winusb) {
        verify_bluetooth_target(devices.get(), device, instance);
    }
    const bool inbox_bth = adapter::iequals_ascii(inf_name, L"bth.inf");
    const auto list_type = inbox_bth ? SPDIT_COMPATDRIVER : SPDIT_CLASSDRIVER;
    auto* list_device = inbox_bth ? &device : nullptr;

    SP_DEVINSTALL_PARAMS_W params{};
    params.cbSize = sizeof(params);
    if (!SetupDiGetDeviceInstallParamsW(devices.get(), list_device, &params)) fail("Read driver search options");
    if (inf_path.size() >= std::size(params.DriverPath)) throw std::runtime_error("Driver INF path is too long");
    std::copy(inf_path.begin(), inf_path.end(), params.DriverPath);
    params.DriverPath[inf_path.size()] = L'\0';
    params.Flags |= DI_ENUMSINGLEINF | DI_QUIETINSTALL;
    params.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS | DI_FLAGSEX_NO_CLASSLIST_NODE_MERGE;
    if (!SetupDiSetDeviceInstallParamsW(devices.get(), list_device, &params) ||
        !SetupDiBuildDriverInfoList(devices.get(), list_device, list_type)) fail("Read drivers from the specified INF");

    for (DWORD index = 0;; ++index) {
        SP_DRVINFO_DATA_W driver{};
        driver.cbSize = sizeof(driver);
        if (!SetupDiEnumDriverInfoW(devices.get(), list_device, list_type, index, &driver)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) break;
            fail("Enumerate the INF driver entries");
        }
        SP_DRVINFO_DETAIL_DATA_W details{};
        details.cbSize = sizeof(details);
        if (!SetupDiGetDriverInfoDetailW(devices.get(), list_device, &driver, &details, sizeof(details), nullptr) &&
            GetLastError() != ERROR_INSUFFICIENT_BUFFER) fail("Read the INF entry details");
        if (!matches_section(inf_path, details.SectionName, section)) continue;
        if (!SetupDiSetSelectedDriverW(devices.get(), list_device, &driver) ||
            (!inbox_bth && !SetupDiOpenDeviceInfoW(devices.get(), instance, nullptr, DIOD_INHERIT_CLASSDRVS, &device)))
            fail("Associate the chosen driver entry with the USB device instance");
        SP_DRVINFO_DATA_W selected{};
        selected.cbSize = sizeof(selected);
        if (!SetupDiGetSelectedDriverW(devices.get(), &device, &selected)) fail("Read the selected device driver");
        std::wcout << L"Selected " << details.InfFileName << L" section " << details.SectionName << L'\n' << std::flush;
        if (!change) return false;
        if (targeting_winusb) ensure_winusb_interface_guid(devices.get(), device);
        const bool reboot = install(devices.get(), device, &selected);
        if (!targeting_winusb) remove_winusb_interface_guid(devices.get(), device);
        return reboot;
    }
    throw std::runtime_error("The INF did not contain the requested driver section");
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    try {
        if (argc == 2 && std::wstring_view(argv[1]) == L"list-adapters") {
            return list_physical_adapters();
        }
        if (argc >= 3 && std::wstring_view(argv[2]).starts_with(L"USB\\")) {
            const std::wstring_view command(argv[1]);
            if (argc == 3 && command == L"adapter-policy") {
                const auto product = adapter::usb_product(argv[2]);
                if (!product) return 64;
                if (!adapter::is_mediatek_bluetooth_instance(argv[2])) std::cout << "standard\n";
                else if (*product == adapter::tested_mediatek) std::cout << "mediatek\n";
                else std::cout << "mediatek-experimental\n";
                return 0;
            }
            if (argc == 3 && command == L"restore") {
                return select_driver(true, argv[2]) ? ERROR_SUCCESS_REBOOT_REQUIRED : 0;
            }
            if (argc == 3 && (command == L"reset-winusb-port" || command == L"reset-startup-port")) {
                reset_winusb_port(argv[2], command == L"reset-startup-port");
                return 0;
            }
            if (argc == 5 && (command == L"inspect" || command == L"bind")) {
                return select_driver(command == L"bind", argv[2], argv[3], argv[4]) ? ERROR_SUCCESS_REBOOT_REQUIRED : 0;
            }
        }
        std::wcerr << L"PodMotionRadioSetup.exe list-adapters\n"
                   << L"PodMotionRadioSetup.exe inspect|bind USB_INSTANCE_ID INF_PATH INF_SECTION\n"
                   << L"PodMotionRadioSetup.exe restore|reset-winusb-port USB_INSTANCE_ID\n";
        return 64;
    } catch (const std::system_error& error) {
        std::cerr << error.what() << " (Win32 " << error.code().value() << ")\n";
        return 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
