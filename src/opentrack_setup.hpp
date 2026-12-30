// Copyright (c) 2026 BourbonJin and PodMotion contributors.
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <filesystem>

namespace opentrack {

enum class ProfileExportResult : std::uint8_t {
    failed = 0,
    saved_and_selected,
    saved_preserved_existing,
    saved_manual_select,
};

ProfileExportResult configure_profile_ex(const std::filesystem::path& app_dir,
                                         std::uint16_t port,
                                         const std::filesystem::path& docs_override = {},
                                         const wchar_t* reg_subkey_override = nullptr,
                                         bool simulate_reg_write_denied = false);

inline bool configure_profile(const std::filesystem::path& app_dir, std::uint16_t port) {
    return configure_profile_ex(app_dir, port) != ProfileExportResult::failed;
}

}  // namespace opentrack
