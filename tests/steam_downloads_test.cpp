// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/steam_integration/downloads.hpp"
#include "../src/steam_integration/backend_api.hpp"
#if WW_PLAYDEN_BACKEND_011
#include "../src/steam_integration/guarded_runner.hpp"
#include "../src/steam_integration/native_paths.hpp"
#include "../src/steam_integration/portable_game_migration.hpp"
#include <fcntl.h>
#include <fstream>
#include <unistd.h>
#endif
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>
using namespace std::chrono_literals;
struct Runner : playden::installs::InstallRunner {
  std::atomic<int> started{0}, removed{0}; std::atomic<bool> finish{false};
  Result Install(const playden::GameId&, const std::string&,
#if WW_PLAYDEN_BACKEND_011
                 const playden::installs::InstallOptions&,
#endif
                 const std::atomic<bool>& cancel,
                 const std::function<void(std::uint64_t,std::uint64_t,std::uint64_t)>& progress,
                 const std::function<void(playden::installs::InstallStep)>& step) override {
    ++started; step(playden::installs::InstallStep::kDownloading); progress(30, 100, 30);
    while (!cancel && !finish) std::this_thread::sleep_for(2ms);
    if (cancel) return {false,true,"",0,false,""};
    return {true,false,"",100,false,""};
  }
  std::string Remove(const std::string&) override { ++removed; return {}; }
};
template<class F> void wait(F predicate) {
  for (int i=0; i<2000 && !predicate(); ++i) std::this_thread::sleep_for(2ms);
  assert(predicate());
}
#if WW_PLAYDEN_BACKEND_011
struct PortableRunner : playden::installs::InstallRunner {
  Result Install(const playden::GameId& id, const std::string& folder, const playden::installs::InstallOptions&,
                 const std::atomic<bool>&,
                 const std::function<void(std::uint64_t,std::uint64_t,std::uint64_t)>&,
                 const std::function<void(playden::installs::InstallStep)>&) override {
    assert(id == playden::GameId::Steam(440));
    std::filesystem::create_directories(folder);
    std::ofstream(std::filesystem::path(folder) / "fixture.exe") << "fixture";
    std::ofstream(std::filesystem::path(folder) / ".playden-install.json")
        << R"({"version":1,"app_id":440,"install_bytes":7})";
    return {true, false, "", 7, false, ""};
  }
  std::string Remove(const std::string&) override { return "unexpected removal"; }
};

void portable_download_move(const std::filesystem::path& scratch) {
  using namespace ww::steam_integration;
  using playden::platform::LockMode;
  using playden::platform::ManagedFileLock;
  namespace fs = std::filesystem;
  const auto bundle = scratch / "PPSA77382";
  const auto moved = scratch / "external/PPSA77382";
  const fs::path app_state = "userdata/app-state";
  const fs::path games = "wine11-steam/data/wine11/wine11-games";
  fs::create_directories(bundle / app_state);
  fs::permissions(bundle / app_state, fs::perms::owner_all);
  fs::create_directories(moved.parent_path());
  const int anchor = open((bundle / app_state).c_str(), O_RDONLY | O_DIRECTORY);
  assert(anchor >= 0);
  const auto verify = [&](const fs::path& location, bool install) {
    auto paths = PrepareNativePaths((location / app_state).c_str(), anchor, kPortableStorage);
    assert(paths && paths->games.path() == location / app_state / games);
    auto lease = ManagedFileLock::Acquire(paths->games, "wine11-install.lock", LockMode::kPublisher);
    assert(lease);
    PortableRunner runner;
    GuardedInstallRunner guarded(paths->games, *lease, runner);
    playden::installs::InstallService service(guarded, paths->games.path().string());
    DownloadCoordinator coordinator(service);
    if (install) assert(coordinator.Install(440));
    wait([&] {
      const auto snapshot = coordinator.Snapshot();
      return snapshot.installed.size() == 1 && snapshot.installed[0].available &&
          fs::path(snapshot.installed[0].root) == location / app_state / games / "440";
    });
    assert(fs::is_regular_file(location / app_state / games / "440/fixture.exe"));
    assert(fs::is_regular_file(location / app_state / games / ".playden-games"));
    wait([&] { return coordinator.SafeToExit(); });
  };
  verify(bundle, true);
  const auto data = scratch / "data";
  fs::create_directories(data / "wine11");
  fs::permissions(data / "wine11", fs::perms::owner_all | fs::perms::group_read |
      fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec);
  const auto legacy = data / "wine11/wine11-games";
  fs::rename(bundle / app_state / games, legacy);
  const int data_anchor = open(data.c_str(), O_RDONLY | O_DIRECTORY);
  assert(data_anchor >= 0);
  const std::atomic<bool> stop{false};
  assert(MigratePortableGames((bundle / app_state).c_str(), anchor, data_anchor, stop, data.c_str()));
  assert(close(data_anchor) == 0);
  assert(fs::is_regular_file(legacy / "440/fixture.exe"));
  verify(bundle, false);
  fs::rename(bundle, moved);
  assert(!fs::exists(bundle));
  verify(moved, false);
  assert(close(anchor) == 0);
  std::puts("PASS: guarded Vapor install reopens after legacy migration and a portable folder move");
}
#endif

int main() {
  char path[] = "/tmp/wine11-download-test-XXXXXX"; assert(mkdtemp(path));
  {
    Runner runner; playden::installs::InstallService service(runner, path);
    ww::steam_integration::DownloadCoordinator coordinator(service);
    assert(!coordinator.Install(0)); assert(coordinator.Install(440));
    wait([&]{ auto s=coordinator.Snapshot(); return !s.jobs.empty() && s.jobs[0].done_bytes==30; });
    playden::installs::InstallSnapshot presentation;
    std::uint64_t generation = 0;
    assert(coordinator.SnapshotIfChanged(presentation, generation));
    assert(generation && !presentation.jobs.empty() && presentation.jobs[0].done_bytes == 30);
    // A render-frame poll never deep-copies the same publication again.
    bool unchanged_observed = false;
    for (int i=0; i<50; ++i) {
      const auto previous = generation;
      presentation.default_volume_id = "unchanged-sentinel";
      if (!coordinator.SnapshotIfChanged(presentation, generation)) {
        assert(generation == previous && presentation.default_volume_id == "unchanged-sentinel");
        unchanged_observed = true;
      }
    }
    assert(unchanged_observed);
    assert(!coordinator.SafeToExit());
    assert(runner.started==1);
    assert(coordinator.Pause(440));
    wait([&]{ auto s=coordinator.Snapshot(); return !s.jobs.empty() && s.jobs[0].state==playden::installs::InstallJobState::kPaused; });
    wait([&]{ return coordinator.SafeToExit(); });
    assert(coordinator.SnapshotIfChanged(presentation, generation));
    assert(!presentation.jobs.empty() && presentation.jobs[0].state == playden::installs::InstallJobState::kPaused);
    assert(coordinator.Resume(440));
    wait([&]{ return runner.started >= 2; });
    assert(coordinator.Cancel(440));
    wait([&]{ return runner.removed > 0; });
    wait([&]{ return coordinator.Snapshot().jobs.empty(); });
    assert(runner.removed==1);
  }
#if WW_PLAYDEN_BACKEND_011
  portable_download_move(path);
#endif
  std::filesystem::remove_all(path);
  std::puts("PASS: Playden download worker queue, progress, pause, resume and explicit cancel");
}
