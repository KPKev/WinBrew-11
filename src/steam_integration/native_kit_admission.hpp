// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "homebrew/runtime_host.hpp"
#include <filesystem>
#include <functional>
#include <optional>
namespace ww::steam_integration {
// Reads the installed Playden kit and verifies its actual files before use.
// It does not modify, update, or replace that kit.
// Returns the legacy root only when no bundled kit exists. A partial or unsafe
// bundle fails admission so an old external kit cannot mask a broken package.
std::optional<std::filesystem::path> ResolveInstalledKitRoot(const std::filesystem::path& runtime_dir);
std::function<std::optional<playden::homebrew::RuntimeKit>(std::string*)>
    InstalledKitAdmission(std::filesystem::path runtime_dir = {}, bool portable_storage = false);
}
