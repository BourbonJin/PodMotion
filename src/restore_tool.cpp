// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <aclapi.h>
#include <shlobj.h>

#include <filesystem>
#include <string>

namespace {
bool is_trusted_admin_path(const std::filesystem::path& path, bool expect_directory) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) return false;
    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return false;
    const bool is_dir = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (is_dir != expect_directory) return false;

    const DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT | (expect_directory ? FILE_FLAG_BACKUP_SEMANTICS : 0);
    const HANDLE handle = CreateFileW(path.c_str(), READ_CONTROL,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, flags, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;

    BY_HANDLE_FILE_INFORMATION info{};
    const bool info_ok = GetFileInformationByHandle(handle, &info) != FALSE &&
                         (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    const DWORD status = info_ok
        ? GetSecurityInfo(handle, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION,
                          &owner, nullptr, nullptr, nullptr, &sd)
        : ERROR_ACCESS_DENIED;
    CloseHandle(handle);
    if (status != ERROR_SUCCESS) return false;

    const bool trusted = owner && (IsWellKnownSid(owner, WinLocalSystemSid) ||
                                   IsWellKnownSid(owner, WinBuiltinAdministratorsSid));
    if (sd) LocalFree(sd);
    return trusted;
}
}  // namespace

int wmain() {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);

    const bool zh = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
    const wchar_t* title = zh ? L"PodMotion · 恢复原厂蓝牙驱动" : L"PodMotion Bluetooth Recovery";

    PWSTR program_files = nullptr;
    wchar_t system[MAX_PATH]{};
    const UINT length = GetSystemDirectoryW(system, MAX_PATH);
    if (!length || length >= MAX_PATH || FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &program_files))) {
        MessageBoxW(nullptr,
                    zh ? L"无法定位 Windows 系统目录或 Program Files 目录。"
                       : L"Could not locate Windows or Program Files.",
                    title, MB_ICONERROR);
        return 1;
    }
    const std::filesystem::path pf(program_files);
    CoTaskMemFree(program_files);

    std::filesystem::path root = pf / L"PodMotion Backend";
    std::filesystem::path script = root / L"Setup-PodMotionRadio.ps1";
    if (!is_trusted_admin_path(root, true) || !is_trusted_admin_path(script, false)) {
        const auto legacy_root = pf / L"AirPods DCS Backend";
        const auto legacy_script = legacy_root / L"Setup-AirPodsDcsRadio.ps1";
        if (is_trusted_admin_path(legacy_root, true) && is_trusted_admin_path(legacy_script, false)) {
            root = legacy_root;
            script = legacy_script;
        } else {
            MessageBoxW(nullptr,
                        zh ? L"未找到受系统保护的蓝牙驱动恢复脚本。若尚未安装过后台，物理蓝牙驱动并未被接管。"
                           : L"No trusted PodMotion recovery script was found.",
                        title, MB_ICONERROR);
            return 1;
        }
    }

    const wchar_t* confirm_msg = zh
        ? L"是否立即停止蓝牙传感器后台服务，并将蓝牙适配器恢复为系统原厂驱动？\n\n按 Alt+Y 确认，或按左方向键后按回车。"
        : L"Stop the PodMotion backend and restore the original OEM Bluetooth driver?\n\nPress Alt+Y or Left Arrow then Enter to confirm.";
    if (MessageBoxW(nullptr, confirm_msg, title, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
        return ERROR_CANCELLED;

    const HCURSOR prev_cursor = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    const auto powershell = std::filesystem::path(system) / L"WindowsPowerShell/v1.0/powershell.exe";
    auto command = L"\"" + powershell.wstring() + L"\" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"" +
                   script.wstring() + L"\" -Action EmergencyRestore";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    DWORD result = 1;
    if (CreateProcessW(powershell.c_str(), command.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW, nullptr, root.c_str(), &startup, &process)) {
        CloseHandle(process.hThread);
        if (WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0)
            GetExitCodeProcess(process.hProcess, &result);
        CloseHandle(process.hProcess);
    }
    SetCursor(prev_cursor);

    if (result == ERROR_SUCCESS_REBOOT_REQUIRED) {
        MessageBoxW(nullptr, zh ? L"请重启 Windows，再运行一次恢复工具以核验原厂蓝牙。驱动备份已保留。"
                                : L"Restart Windows, then run recovery again to verify Bluetooth. Driver backups are retained.",
                    title, MB_ICONWARNING);
        return static_cast<int>(result);
    }

    const wchar_t* ok_msg = zh
        ? L"原厂蓝牙驱动已成功恢复！请稍候数秒等待 Windows 重新连接蓝牙设备。"
        : L"The original Bluetooth driver is restored. Allow Windows time to reconnect devices.";
    const wchar_t* err_msg = zh
        ? L"自动恢复未完成。请查看 Program Files\\PodMotion Backend\\radio-service.log 日志或重启电脑后重试。"
        : L"Recovery did not complete. Check the PodMotion backend log or restart Windows and retry.";
    MessageBoxW(nullptr, result == 0 ? ok_msg : err_msg, title,
                result == 0 ? MB_ICONINFORMATION : MB_ICONERROR);
    return static_cast<int>(result);
}
