// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime_host_fixture.h"
#include "platform/storage.h"
#include <filesystem>
#include <optional>
#include <string>

using namespace playden::homebrew;
using namespace playden::runtime;
using namespace playden::test::runtime_host;
namespace fs = std::filesystem;

int main(int argc, char** argv) {
  CHECK(argc == 2);
  g_runtime_dir = argv[1];
  Fixture fixture;
  const auto sandbox = fixture.root;
  const fs::path namespace_path = "PPSA77382/userdata/app-state/wine11-steam";
  const auto initial_install = sandbox / "initial/homebrew";
  const auto moved_install = sandbox / "moved/homebrew";
  fixture.root = initial_install / namespace_path;
  fs::create_directories(fixture.root / "data/homebrew");
  fs::permissions(fixture.root / "data/homebrew", fs::perms::owner_all);
  const fs::path game = "data/wine11/wine11-games/220";
  Write(fixture.root / game / "hl2.exe", "game payload", 0644);
  std::atomic<bool> registered{false};
  std::atomic<unsigned> published{0}, retired{0}, manual_removals{0};
  unsigned enrollment_attempts = 0;
  bool lose_manual_reply = false, old_row_hidden = false;
  std::string registered_source;
  const auto run = [&](bool prepare, bool stale = false, bool remove_install = false) {
    bool detached = false;
    auto config = fixture.Config();
    config.portable_namespace = true;
    config.native.database = [&](const std::string& title) {
      if (!registered.load()) return playden::ps5::TitleDatabaseObservation{TitleAvailability::kFree, {}};
      return playden::ps5::TitleDatabaseObservation{TitleAvailability::kOccupied,
          playden::ps5::InstalledTitleIdentity{title, "UP9000-FAKE78001_00-PROSPEROWIN00001", "/user/app/FAKE78001/sce_sys"}};
    };
    config.host_namespace_prefix = fixture.root;
    config.package_paths.host_data_root = fixture.root / "data";
    config.session_data_root = config.package_paths.host_data_root;
    config.package_operations.hash_file = HashArtifactFile;
    config.package_operations.hash_bytes = HashArtifactBytes;
    config.package_operations.free_space_unverifiable = true;
    config.package_operations.validate_bottle = [](const fs::path& bottle) {
      return fs::is_regular_file(bottle / "system.reg") && fs::is_regular_file(bottle / "user.reg");
    };
    config.uuid = []() { return std::optional<std::string>("00000000-0000-4000-8000-000000000001"); };
    const auto kit = SyntheticKit(fixture.root / "kit");
    config.admit_kit = [&](std::string*) { return std::optional<RuntimeKit>(kit); };
    const auto physical_title = (config.homebrew_root / "FAKE78001").string();
    config.registry_transport = [&](const std::string& route, const std::string& body) -> std::optional<std::string> {
      if (route == "/api/v1/manual/add") {
        CHECK(body.find(physical_title) != std::string::npos);
        ++published;
        registered_source = physical_title;
        registered = true;
        return R"({"status":0})";
      }
      if (route == "/api/v1/games/uninstall") {
        if (remove_install) {
          CHECK(body == R"({"title_id":"FAKE78001"})" && detached && registered);
          ++retired;
          return std::nullopt; // The request reached native registration, but the reply was lost.
        }
        CHECK(body == R"({"title_id":"FAKE78001"})" && registered_source != physical_title);
        ++retired;
        return R"({"status":0})"; // Native registration remains until a later refresh.
      }
      if (route == "/api/v1/manual/remove" && stale) {
        CHECK(body.find(registered_source) != std::string::npos);
        ++manual_removals;
        if (lose_manual_reply) {
          old_row_hidden = true;
          return std::nullopt;
        }
      }
      if (route == "/api/v1/manual/remove" && remove_install) {
        CHECK(body.find(physical_title) != std::string::npos);
        detached = true;
        ++manual_removals;
      }
      if (route != "/api/v1/games") return R"({"status":0})";
      if (detached) return R"({"status":0,"games":[]})";
      if (registered && old_row_hidden && registered_source != physical_title)
        return R"({"status":0,"games":[]})";
      if (!registered) {
        if (retired && registered_source != physical_title)
          return std::string(R"({"status":0,"games":[{"title_id":"FAKE78001","installed":false,"mounted":false,)")
               + R"("managed":false,"source_available":false,"source_type":"folder","path":")"
               + registered_source + R"(","runtime_path":")" + registered_source + "\"}]}";
        return R"({"status":0,"games":[]})";
      }
      return std::string(R"({"status":0,"games":[{"title_id":"FAKE78001","installed":true,"managed":true,)")
             + "\"source_available\":" + (registered_source == physical_title && (!remove_install || fs::exists(physical_title)) ? "true" : "false") +
             R"(,"source_type":"folder","path":")" + registered_source + "\"}]}";
    };
    config.unregister_title = [](const std::string&, const std::string&) -> TitleRemoverResult {
      CHECK(false); // The fixture's Home deletion already removed registration.
      return {};
    };
    config.remove_title_enrollment = [&](const std::string& title, std::string* error) {
      CHECK(title == "FAKE78001" && !registered && !fs::exists(physical_title));
      if (++enrollment_attempts == 1) {
        *error = "Fixture enrollment write failed.";
        return false;
      }
      return true;
    };
    config.launch_title = [](const std::string&, const std::vector<std::string>&) -> playden::ps5::TitleResult {
      CHECK(false); // The stale source must never reach native launch.
      return {};
    };
    RuntimeHost host(config);
    CHECK(host.Start() && WaitFor(host, Started).kit_available);
    if (stale) {
      if (lose_manual_reply) {
        host.Shutdown(); // Interrupt after the ambiguous manual source response.
        return;
      }
      const auto handled = host.Snapshot().plays_handled;
      host.Play(220);
      const auto result = WaitFor(host, [handled](const auto& s) { return s.plays_handled > handled; });
      CHECK(result.play_refusals.count(220) && !result.handoff_ready && published == 1);
      CHECK(fs::is_regular_file(fixture.root / game / "hl2.exe"));
      CHECK(fs::is_regular_file(fixture.root / "data/homebrew/FAKE78001/game-launch.json"));
      host.Shutdown();
      return;
    }
    if (prepare) {
      host.Prepare({220, "/data/wine11/wine11-games/220", "internal", "Outside fixture"});
      const auto rejected = WaitFor(host, [](const auto& s) { return s.refusals.count(220); });
      CHECK(rejected.installs.empty() && published == 0);
      host.Prepare({220, (fixture.root / game).string(), "internal", "Half-Life 2"});
    }
    const auto result = WaitFor(host, [](const auto& s) {
      return !s.preparing_app && ((!s.installs.empty() && s.installs[0].state == PreparationState::kReady) ||
          (s.refusals.count(220) && s.refusals.at(220) != "The game's portable download folder is unavailable."));
    });
    if (result.refusals.count(220)) std::fprintf(stderr, "%s\n", result.refusals.at(220).c_str());
    CHECK(result.installs.size() == 1 && result.installs.front().state == PreparationState::kReady);
    CHECK(result.installs.front().install_path == (fixture.root / game).string());
    CHECK(fs::path(result.installs.front().prefix_root) ==
        fixture.root / "data/playden/games/wine11-steam-220/library/prefixes/game");
    CHECK(fs::is_regular_file(result.installs.front().prefix_root + "/user.reg"));
    CHECK(Read(fs::path(physical_title) / "game-launch.json").find("/data/wine11/wine11-games/220") !=
        std::string::npos);
    CHECK(Read(config.state_root / "installs.json").find(fixture.root.string()) == std::string::npos);
    if (remove_install) {
      const auto unknown_source = config.homebrew_root / "unrelated-source";
      fs::create_directory(unknown_source);
      CHECK(host.PreparePortableRemoval());
      CHECK(!WaitFor(host, [](const auto& s) { return !s.portable_removal_pending; }).portable_removal_error.empty());
      CHECK(registered && manual_removals == 0 && retired == 0);
      fs::remove(unknown_source);
      CHECK(host.PreparePortableRemoval());
      auto pending = WaitFor(host, [](const auto& s) { return !s.portable_removal_pending; });
      if (manual_removals != 1 || retired != 1) std::fprintf(stderr, "Whole-app retirement: %s\n", pending.portable_removal_error.c_str());
      CHECK(!pending.portable_removal_ready && !pending.portable_removal_error.empty() && manual_removals == 1 && retired == 1);
      host.Shutdown();
      RuntimeHost restarted(config);
      CHECK(restarted.Start() && WaitFor(restarted, Started).kit_available);
      CHECK(restarted.PreparePortableRemoval());
      pending = WaitFor(restarted, [](const auto& s) { return !s.portable_removal_pending; });
      CHECK(!pending.portable_removal_ready && retired == 1);
      registered = false;
      CHECK(restarted.PreparePortableRemoval());
      const auto done = WaitFor(restarted, [](const auto& s) { return !s.portable_removal_pending; });
      CHECK(done.portable_removal_ready && done.portable_removal_error.empty() && done.installs.empty());
      CHECK(!fs::exists(physical_title) && fs::is_regular_file(fixture.root / game / "hl2.exe"));
      CHECK(fs::is_directory(fixture.root / "data/playden/games/wine11-steam-220.kept"));
      CHECK(!restarted.PreparePortableRemoval());
      restarted.Shutdown();
    } else if (!prepare) {
      registered = false;
      host.Remove(220, true);
      const auto failed = WaitFor(host, [](const auto& s) { return s.removals_handled == 1; });
      CHECK(failed.removal_failures.at(220) == "Fixture enrollment write failed.");
      CHECK(failed.installs.size() == 1 && failed.installs.front().state == PreparationState::kRemoving);
      const auto retired_titles = fixture.root / "data/wine11/wine11-games/.vapor-title-trash";
      CHECK(!fs::is_empty(retired_titles));
      const auto retired_title = fs::directory_iterator(retired_titles)->path();
      const auto held_title = fixture.root / "fixture-held-title";
      fs::rename(retired_title, held_title);
      Write(retired_title, "unexpected replacement", 0644);
      host.Remove(220, true);
      const auto blocked = WaitFor(host, [](const auto& s) { return s.removals_handled == 2; });
      CHECK(blocked.removal_failures.count(220) && blocked.installs.size() == 1);
      CHECK(Read(retired_title) == "unexpected replacement");
      fs::remove(retired_title);
      fs::rename(held_title, retired_title);
      host.Remove(220, true);
      const auto removed = WaitFor(host, [](const auto& s) { return s.removals_handled == 3; });
      if (removed.removal_failures.count(220)) std::fprintf(stderr, "%s\n", removed.removal_failures.at(220).c_str());
      CHECK(removed.installs.empty() && !removed.removal_failures.count(220));
      CHECK(!fs::exists(physical_title));
      CHECK(!fs::exists(config.state_root / "portable-source-FAKE78001.v1"));
      CHECK(!fs::exists(fixture.root / "data/playden/games/wine11-steam-220"));
      CHECK(fs::is_empty(retired_titles) && enrollment_attempts == 3);
      CHECK(fs::is_regular_file(fixture.root / game / "hl2.exe")); // The journal retires this separately.
    }
    host.Shutdown();
  };
  run(true);
  registered = false;
  run(false, true);
  CHECK(published == 1 && retired == 0); // Deleting a title from Home never queues a reinstall.
  registered = true;
  fs::create_directories(moved_install);
  fs::rename(initial_install / "PPSA77382", moved_install / "PPSA77382");
  fixture.root = moved_install / namespace_path;
  fs::create_directory(initial_install / "PPSA77382");
  run(false, true);
  CHECK(retired == 0 && published == 1); // Another copy at the old location blocks recovery.
  fs::remove(initial_install / "PPSA77382");
  lose_manual_reply = true;
  run(false, true);
  CHECK(manual_removals == 1 && retired == 0 && published == 1);
  lose_manual_reply = false;
  run(false, true);
  CHECK(manual_removals == 1 && retired == 1 && published == 1);
  run(false, true);
  CHECK(retired == 1 && published == 1); // An acknowledged request is never sent again.
  registered = false;
  run(false);
  CHECK(published == 2 && retired == 1);
  published = 0;
  retired = 0;
  manual_removals = 0;
  run(true);
  run(false, false, true);
  fixture.root = sandbox;
  std::puts("PASS: portable preparation, verified re-registration after a move, and Home deletion");
}
