// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/steam_integration/native_kit_admission.hpp"
#include "runtime/kit_admission.h"
#include "runtime/kit_trust.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
namespace {
bool verified = false;
std::string manifest = "actual";
std::filesystem::path checked;
}
namespace playden::runtime {
KitAdmissionConfig DevelopmentKitAdmission() { KitAdmissionConfig config; config.expected_manifest_sha256 = "expected"; return config; }
KitManifestResult VerifyInstalledKit(const std::filesystem::path& path, const KitAdmissionConfig&) {
  checked = path; KitManifestResult result;
  if (verified) {
    result.status = KitManifestStatus::kVerified; result.view = VerifiedKitView{};
    result.manifest_sha256 = manifest; result.sources["wrapper"]["revision"] = "revision";
  }
  return result;
}
}
int main() {
  auto admit = ww::steam_integration::InstalledKitAdmission(); std::string reason;
  assert(!admit(&reason) && !reason.empty());
  assert(checked == playden::runtime::kDevelopmentKitRoot);
  verified = true; auto kit = admit(&reason);
  assert(kit && reason.empty() && kit->manifest_sha256 == "actual" && kit->expected_manifest_sha256 == "expected");
  assert(kit->prospero_win_revision == "revision");
  namespace fs = std::filesystem;
  char directory[] = "/tmp/winbrew-kit-layout.XXXXXX";
  assert(mkdtemp(directory));
  const auto runtime = fs::path(directory) / "runtime";
  fs::create_directory(runtime);
  auto relocated = ww::steam_integration::InstalledKitAdmission(runtime);
  assert(relocated(&reason) && checked == playden::runtime::kDevelopmentKitRoot);
  auto portable = ww::steam_integration::InstalledKitAdmission(runtime, true);
  assert(!portable(&reason) && !reason.empty() && checked == playden::runtime::kDevelopmentKitRoot);
  fs::create_directory(runtime / "base-kit");
  assert(relocated(&reason) && checked == runtime / "base-kit");
  assert(!portable(&reason) && !reason.empty());
  manifest = "dacbee27a76b813fec8668d915c1b8782add23220538662c9bb1f2a565325370";
  assert(portable(&reason) && reason.empty() && checked == runtime / "base-kit");
  assert(!relocated(&reason) && !reason.empty());
  verified = false;
  assert(!relocated(&reason) && checked == runtime / "base-kit");
  fs::remove(runtime / "base-kit");
  fs::create_directory_symlink(runtime, runtime / "base-kit");
  assert(!relocated(&reason) && !reason.empty());
  fs::remove_all(directory);
  std::puts("PASS: installed kit admission requires Playden's real verification result");
}
