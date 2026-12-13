// SPDX-License-Identifier: GPL-3.0-or-later
#include "native_kit_admission.hpp"
#include "runtime/kit_admission.h"
#include "runtime/kit_trust.h"
#include <utility>
namespace ww::steam_integration {
namespace {
constexpr auto kPortableKitManifest = "dacbee27a76b813fec8668d915c1b8782add23220538662c9bb1f2a565325370";
}
std::optional<std::filesystem::path> ResolveInstalledKitRoot(const std::filesystem::path& runtime_dir) {
  namespace fs = std::filesystem;
  if (runtime_dir.empty()) return playden::runtime::kDevelopmentKitRoot;
  if (!runtime_dir.is_absolute() || runtime_dir.lexically_normal() != runtime_dir) return {};
  const auto bundled = runtime_dir / "base-kit";
  std::error_code error;
  const auto status = fs::symlink_status(bundled, error);
  if (error == std::errc::no_such_file_or_directory || status.type() == fs::file_type::not_found)
    return playden::runtime::kDevelopmentKitRoot;
  if (error || !fs::is_directory(status)) return {};
  return bundled;
}
std::function<std::optional<playden::homebrew::RuntimeKit>(std::string*)>
InstalledKitAdmission(std::filesystem::path runtime_dir, bool portable_storage) {
  return [runtime_dir = std::move(runtime_dir), portable_storage](std::string* reason) -> std::optional<playden::homebrew::RuntimeKit> {
    namespace rt = playden::runtime;
    const auto root = ResolveInstalledKitRoot(runtime_dir);
    if (!root || (portable_storage && *root != runtime_dir / "base-kit")) {
      if (reason) *reason = portable_storage ? "The bundled portable runtime kit is required."
                                             : "The packaged game runtime directory is invalid.";
      return std::nullopt;
    }
    auto policy = rt::DevelopmentKitAdmission();
    if (portable_storage) policy.expected_manifest_sha256 = kPortableKitManifest;
    const auto result = rt::VerifyInstalledKit(*root, policy);
    if (result.status != rt::KitManifestStatus::kVerified || !result.view) {
      if (reason) *reason = "The installed game runtime kit is missing or could not be verified.";
      return std::nullopt;
    }
    if ((result.manifest_sha256 == kPortableKitManifest) != portable_storage) {
      if (reason) *reason = "The game runtime kit does not match WinBrew's storage layout.";
      return std::nullopt;
    }
    std::string revision;
    if (const auto wrapper = result.sources.find("wrapper"); wrapper != result.sources.end())
      if (const auto value = wrapper->second.find("revision"); value != wrapper->second.end()) revision = value->second;
    if (reason) reason->clear();
    return playden::homebrew::RuntimeKit{*result.view, result.capabilities, result.manifest_sha256,
                                         policy.expected_manifest_sha256, revision, result.source_dirty};
  };
}
}
