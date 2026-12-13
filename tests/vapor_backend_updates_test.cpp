// SPDX-License-Identifier: GPL-3.0-or-later
// Reuse the upstream archive/server fixtures and run its transaction regressions.
#define main upstream_self_update_main
#include "self_update_service_test.cpp"
#undef main
#include "../src/steam_integration/backend_updates.hpp"
#include <condition_variable>
#include <cstring>
#include "update/app_swap.h"
#if defined(PLAYDEN_BUNDLED_APP_UPDATE) && defined(WW_TEST_VAPOR_SHELL)
#include "../src/shell.hpp"
#include "../src/steam_integration/runtime.hpp"
#endif
using namespace ww::steam_integration;
using ww::BackendUpdatePhase;
namespace {
const std::string VaporLatest = "https://api.github.com/repos/KPKev/WinBrew-11/releases/latest";
const std::string UpstreamLatest = "https://api.github.com/repos/leolobato/playden-ps5/releases/latest";
const std::string Downloads = "https://github.com/KPKev/WinBrew-11/releases/download/v0.18.1/";
std::string Manifest() {
  return R"({"format":1,"app":{"version":"0.18.1","title_id":"PPSA77382","min_from":"0.18.0","asset":"vapor.zip","prefix":"PPSA77382/"},"kit":{"kit_id":"playden-kit","revision":"0.28","manifest_sha256":")" + kKitSha +
      R"(","asset":"kit.zip","prefix":"playden-kit-0.28/playden-kit/"},"notes":"Backend update","vapor_backend":{"schema":1,"frontend_abi":1,"source_revision":"7d30aaa7dc3011561eae728badc133a6bcc7f73b","upstream_version":"0.11.0","runtime_revision":"0.28","package_kind":"complete-winbrew","qualification":"ps5-13.60-reviewed"}})";
}
void WaitFor(BackendUpdates& updates, BackendUpdatePhase phase) {
  for (int i = 0; i < 2000; ++i) {
    if (updates.Snapshot().phase == phase) return;
    usleep(5000);
  }
  std::fprintf(stderr, "Unexpected update state %d: %s\n", int(updates.Snapshot().phase), updates.Snapshot().message.c_str());
  CHECK(false);
}

#if defined(PLAYDEN_BUNDLED_APP_UPDATE) && defined(WW_TEST_VAPOR_SHELL)
enum class UpdateButton { install = 4002, restart = 4003, restore = 4004 };

std::function<bool()> UseVaporUpdateButton(const std::string& root, const std::shared_ptr<BackendUpdates>& updates,
                                           UpdateButton button) {
  Runtime runtime(root + "/userdata/app-state", "", true);
  runtime.AttachBackendUpdates(updates);
  auto shell = std::make_unique<ww::Shell>();
  CHECK(shell->init("assets"));
  shell->steam = &runtime.ui();
  shell->activate(35);
  if (button == UpdateButton::restart) shell->tick();  // Staging opens the dialog.
  else shell->activate(4000);
  CHECK(shell->backend_updates_modal && shell->dialog);
  shell->activate(static_cast<int>(button));
  return std::move(shell->backend_update_action);
}
#endif
}
int main() {
  CHECK(upstream_self_update_main() == 0);
  const std::string manifest = Manifest();
  std::string error;
  CHECK(ValidateBackendManifest(manifest, &error));
  for (const auto& change : std::vector<std::pair<std::string, std::string>>{
      {"PPSA77382", "FAKE77031"}, {"\"frontend_abi\":1", "\"frontend_abi\":2"},
      {"ps5-13.60-reviewed", "untested"}, {"7d30aaa7dc3011561eae728badc133a6bcc7f73b", "HEAD"},
      {"\"runtime_revision\":\"0.28\"", "\"runtime_revision\":\"0.13\""}}) {
    auto bad = manifest; bad.replace(bad.find(change.first), change.first.size(), change.second);
    CHECK(!ValidateBackendManifest(bad, &error));
  }
  Fixture fixture;
  fixture.root = zip_fixture::TempFolder("vapor-backend-update");
  const std::string installed = fixture.root + "/homebrew/PPSA77382";
  Put(installed + "/eboot.bin", "old app");
  Put(installed + "/playden-version", "0.18.0\n");
  Put(installed + "/sce_sys/param.json", R"({"titleId":"PPSA77382","contentVersion":"00.018.000"})");
  CHECK(InstalledVaporVersion(installed) == playden::update::ParseVersion("0.18.0"));
  Put(installed + "/playden-version", "0.18.0-beta.2\n");
  CHECK(InstalledVaporVersion(installed) == playden::update::ParseVersion("0.18.0-beta.2"));
  Put(installed + "/playden-version", "99.0.0\n");
  CHECK(InstalledVaporVersion(installed) == playden::update::ParseVersion("0.18.0"));
  Put(installed + "/playden-version", "0.18.0\n");
  const std::string app = zip_fixture::Build({
      {"PPSA77382/eboot.bin", "new app", 0100755},
      {"PPSA77382/playden-version", "0.18.1\n"},
      {"PPSA77382/sce_sys/param.json", R"({"titleId":"PPSA77382","contentVersion":"00.018.001"})"}});
  const std::string kit = zip_fixture::Build({
      {"playden-kit-0.28/playden-kit/manifest.json", kKitSha},
      {"playden-kit-0.28/playden-kit/runtime/wine.bin", "wine"}});
  const auto asset = [](const std::string& name, const std::string& body) {
    return R"({"name":")" + name + R"(","size":)" + std::to_string(body.size()) +
        R"(,"digest":"sha256:)" + FakeSha(body) + R"(","browser_download_url":")" + Downloads + name + R"("})";
  };
  fixture.server.files = {{Downloads + BackendManifestAsset, manifest}, {Downloads + "vapor.zip", app}, {Downloads + "kit.zip", kit}};
  fixture.server.latest = R"({"tag_name":"v0.18.1","draft":false,"prerelease":false,"assets":[)" +
      asset(BackendManifestAsset, manifest) + "," + asset("vapor.zip", app) + "," + asset("kit.zip", kit) + "]}";
  auto config = fixture.Config({0, 18, 0});
  config.latest_release_url = VaporLatest;
  config.title_id = "PPSA77382"; config.installed_root = installed;
  config.releases_page = "https://github.com/KPKev/WinBrew-11/releases";
  std::mutex server_mutex;
  config.fetch = [&](const HttpRequest& request, const std::atomic<bool>&) {
    std::lock_guard lock(server_mutex);
    if (request.url == UpstreamLatest) {
      const std::string json = R"({"tag_name":"v0.11.0","draft":false,"prerelease":false,"assets":[]})";
      HttpResponse response; response.status_code = 200; response.body.assign(json.begin(), json.end()); return response;
    }
    auto mapped = request;
    if (mapped.url == VaporLatest) mapped.url = kLatest;
    return fixture.server(mapped);
  };
  {
    auto updates = std::make_shared<BackendUpdates>(config, "0.8.0");
    updates->Start();
    WaitFor(*updates, BackendUpdatePhase::available);
    CHECK(updates->Snapshot().latest_upstream == "0.11.0");
    CHECK(!updates->RestartAction(false));
    CHECK(updates->Install());
    WaitFor(*updates, BackendUpdatePhase::staged);
    CHECK(Read(installed + "/eboot.bin") == "old app"); // staging cannot replace the running app
    auto apply = updates->RestartAction(false); CHECK(apply && apply());
    CHECK(Read(installed + "/eboot.bin") == "new app");
    updates.reset();
  }
  {
    config.current = {0, 18, 1};
    auto updates = std::make_shared<BackendUpdates>(config, "0.11.0");
    updates->Start();
    WaitFor(*updates, BackendUpdatePhase::current);
    CHECK(updates->Snapshot().rollback_available);
    auto restore = updates->RestartAction(true); CHECK(restore && restore());
    CHECK(Read(installed + "/eboot.bin") == "old app");
  }
  {
    auto portable = std::make_shared<BackendUpdates>(config.fetch, "0.8.0");
    portable->Start();
    WaitFor(*portable, BackendUpdatePhase::upstream_available);
    CHECK(portable->Snapshot().latest_upstream == "0.11.0");
    CHECK(!portable->Install() && !portable->RestartAction(false) && !portable->RestartAction(true));
    CHECK(Read(installed + "/eboot.bin") == "old app");
  }
#ifdef PLAYDEN_BUNDLED_APP_UPDATE
  {
    auto root = fixture.root + "/portable/WinBrew";
    auto bind = [&] {
      config.bundled_app = true;
      config.installed_root = root;
      config.work_root = root + "/userdata/app-state/vapor-updates";
      config.kits_root = config.work_root + "/separate-kits";
      config.appmeta_root.clear();
      config.registered_app_root.clear();
      config.kit_id.clear();
      config.renamed_kit_ids.clear();
      config.as_root = [](const std::function<bool()>&) -> bool { std::abort(); };
    };
    bind();
    config.current = {0, 18, 0};
    Put(root + "/eboot.bin", "portable old");
    Put(root + "/sce_sys/param.json", R"({"titleId":"PPSA77382","contentVersion":"00.018.000"})");
    Put(root + "/runtime/base-kit/manifest.json", "old kit");
    Put(root + "/userdata/app-state/profile", "keep me");
    Put(root + "/userdata/app-state/library/game", "game contents");
    std::string contract = manifest;
    contract.replace(contract.find("complete-winbrew"), std::strlen("complete-winbrew"), "portable-winbrew");
    const std::string old_source = "7d30aaa7dc3011561eae728badc133a6bcc7f73b";
    contract.replace(contract.find(old_source), old_source.size(), "7be4f0725155d6601e41ff060b9d15b289bd1ac1");
    contract.replace(contract.find("0.11.0"), 6, "0.13.0");
    const std::string separate_kit = R"("asset":"kit.zip","prefix":"playden-kit-0.28/playden-kit/")";
    const auto kit_offset = contract.find(separate_kit);
    CHECK(kit_offset != std::string::npos);
    const std::string bundled_kit = R"("asset":"vapor.zip","prefix":"PPSA77382/runtime/base-kit/")";
    contract.replace(kit_offset, separate_kit.size(), bundled_kit);

    enum class Package { separate_asset, wrong_prefix, protected_path, wrong_kit, valid };
    const auto publish = [&](Package kind) {
      std::vector<zip_fixture::Entry> entries = {
          {"PPSA77382/eboot.bin", "portable new", 0100755},
          {"PPSA77382/sce_sys/param.json", R"({"titleId":"PPSA77382","contentVersion":"00.018.001"})"},
          {"PPSA77382/runtime/base-kit/manifest.json", kind == Package::wrong_kit ? "wrong" : kKitSha},
          {"PPSA77382/runtime/base-kit/runtime/wine.bin", "wine", 0100700}};
      if (kind == Package::protected_path) entries.push_back({"PPSA77382/userdata/app-state/profile", "wrong"});
      const auto package = zip_fixture::Build(entries);
      std::string published = contract;
      if (kind == Package::separate_asset)
        published.replace(kit_offset, bundled_kit.size(), R"("asset":"kit.zip","prefix":"PPSA77382/runtime/base-kit/")");
      if (kind == Package::wrong_prefix)
        published.replace(kit_offset, bundled_kit.size(), R"("asset":"vapor.zip","prefix":"PPSA77382/elsewhere/")");
      fixture.server.files = {{Downloads + PortableManifestAsset, published}, {Downloads + "vapor.zip", package}};
      fixture.server.latest = R"({"tag_name":"v0.18.1","draft":false,"prerelease":false,"assets":[)" +
          asset(PortableManifestAsset, published) + "," + asset("vapor.zip", package) + "]}";
    };
    for (auto kind : {Package::separate_asset, Package::wrong_prefix}) {
      publish(kind);
      auto updates = std::make_shared<BackendUpdates>(config, "0.13.0");
      updates->Start();
      WaitFor(*updates, BackendUpdatePhase::failed);
      CHECK(!updates->Install() && !updates->RestartAction(false));
      CHECK(!Exists(config.work_root + "/stage"));
      CHECK(Read(root + "/eboot.bin") == "portable old");
      CHECK(Read(root + "/userdata/app-state/library/game") == "game contents");
    }
    std::puts("PASS portable update rejects a separate archive or a different kit folder");
    for (auto kind : {Package::protected_path, Package::wrong_kit, Package::valid}) {
      publish(kind);
      auto updates = std::make_shared<BackendUpdates>(config, "0.13.0");
      updates->Start(); WaitFor(*updates, BackendUpdatePhase::available);
      CHECK(updates->Install());
      WaitFor(*updates, kind == Package::valid ? BackendUpdatePhase::staged : BackendUpdatePhase::failed);
      CHECK(Read(root + "/eboot.bin") == "portable old");
      CHECK(Read(root + "/userdata/app-state/profile") == "keep me");
    }
    {
      auto updates = std::make_shared<BackendUpdates>(config, "0.13.0");
      updates->Start(); WaitFor(*updates, BackendUpdatePhase::staged);
      Put(config.work_root + "/stage/0.18.1/runtime/base-kit/manifest.json", "damaged after staging");
      auto apply = updates->RestartAction(false); CHECK(apply && !apply());
      CHECK(Read(root + "/eboot.bin") == "portable old");
      CHECK(Read(root + "/runtime/base-kit/manifest.json") == "old kit");
    }
    {
      auto updates = std::make_shared<BackendUpdates>(config, "0.13.0");
      updates->Start(); WaitFor(*updates, BackendUpdatePhase::available);
#ifdef WW_TEST_VAPOR_SHELL
      CHECK(!UseVaporUpdateButton(root, updates, UpdateButton::install));
#else
      CHECK(updates->Install());
#endif
      WaitFor(*updates, BackendUpdatePhase::staged);
      CHECK(Read(root + "/eboot.bin") == "portable old");
    }
    const auto moved = fixture.root + "/moved";
    CHECK(rename(root.c_str(), moved.c_str()) == 0);
    root = moved; bind();
    {
      auto updates = std::make_shared<BackendUpdates>(config, "0.13.0");
      updates->Start(); WaitFor(*updates, BackendUpdatePhase::staged);
#ifdef WW_TEST_VAPOR_SHELL
      auto apply = UseVaporUpdateButton(root, updates, UpdateButton::restart);
#else
      auto apply = updates->RestartAction(false);
#endif
      CHECK(apply && apply());
      CHECK(Read(root + "/eboot.bin") == "portable new");
      struct stat permissions{};
      CHECK(stat((root + "/runtime/base-kit/runtime/wine.bin").c_str(), &permissions) == 0);
      CHECK((permissions.st_mode & 0777) == 0700);
      CHECK(Read(root + "/runtime/base-kit/manifest.json") == kKitSha);
    }
    config.current = {0, 18, 1};
    {
      auto updates = std::make_shared<BackendUpdates>(config, "0.13.0");
      updates->Start(); WaitFor(*updates, BackendUpdatePhase::current);
      CHECK(updates->Snapshot().rollback_available);
#ifdef WW_TEST_VAPOR_SHELL
      auto rollback = UseVaporUpdateButton(root, updates, UpdateButton::restore);
#else
      auto rollback = updates->RestartAction(true);
#endif
      CHECK(rollback && rollback());
      CHECK(Read(root + "/eboot.bin") == "portable old");
      CHECK(Read(root + "/runtime/base-kit/manifest.json") == "old kit");
      CHECK(Read(root + "/userdata/app-state/profile") == "keep me");
      CHECK(Read(root + "/userdata/app-state/library/game") == "game contents");
    }
    const auto interrupted = fixture.root + "/interrupted";
    Put(interrupted + "/installed/eboot.bin", "running");
    Put(interrupted + "/stage/eboot.bin", "replacement");
    Put(interrupted + "/backup/eboot.bin", "part");
    CHECK(playden::update::UndoSwap(interrupted + "/installed", interrupted + "/stage",
          interrupted + "/backup", {}, true));
    CHECK(Read(interrupted + "/installed/eboot.bin") == "running");
    CHECK(!Exists(interrupted + "/backup/eboot.bin"));
    std::puts("PASS interrupted executable backup keeps the running app");
#ifdef WW_TEST_VAPOR_SHELL
    std::puts("PASS loading, applying and restoring the update through the WinBrew UI");
#endif
    std::puts("PASS bundled Vapor update, private state protection, move while staged, apply and rollback");
  }
#endif
  RemoveTree(fixture.root);
  std::puts("Vapor backend update transactions passed");
}
