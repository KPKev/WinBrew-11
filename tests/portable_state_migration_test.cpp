// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/steam_integration/native_paths.hpp"
#include "../src/steam_integration/portable_state_migration.hpp"
#include "steam/session_store.h"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace ww::steam_integration;

int main() {
  char root[] = "/tmp/winbrew-state-migration-XXXXXX";
  assert(mkdtemp(root));
  const auto old = fs::path(root)/"old";
  const auto portable = fs::path(root)/"PPSA77382/userdata/app-state";
  fs::create_directories(old);
  fs::create_directories(portable);
  fs::permissions(portable, fs::perms::owner_all);
  std::ofstream(old/"desktop-settings.ini") << "original";
  std::ofstream(old/"old-trace.log") << "keep";
  std::ofstream(old/"desktop-settings.ini.icons") << "icons";
  constexpr auto legacy_desktop_mode = fs::perms::owner_read | fs::perms::owner_write |
      fs::perms::group_read | fs::perms::group_write |
      fs::perms::others_read | fs::perms::others_write;
  constexpr auto private_mode = fs::perms::owner_read | fs::perms::owner_write;
  fs::permissions(old/"desktop-settings.ini", legacy_desktop_mode);
  fs::permissions(old/"desktop-settings.ini.icons", legacy_desktop_mode);
  const int old_fd = open(old.c_str(), O_RDONLY | O_DIRECTORY);
  const int portable_fd = open(portable.c_str(), O_RDONLY | O_DIRECTORY);
  assert(old_fd >= 0 && portable_fd >= 0);
  const auto migrate = [&] {
    return MigratePortableAppState(old.c_str(), old_fd, portable.c_str(), portable_fd);
  };
  {
    auto legacy = PrepareNativePaths(old.c_str(), old_fd);
    assert(legacy);
    playden::Storage storage(legacy->state.path().string());
    playden::StoredSession fixture{};
    fixture.steam_id = 76561198000000000ULL;
    fixture.account_name = "fixture-user";
    fixture.refresh_token = "local-test-refresh";
    fixture.access_token = "local-test-access";
    assert(playden::SessionStore(storage).Save(fixture).ok());
    assert(!migrate()); // Another writer still owns the legacy state.
    assert(!fs::exists(portable/"desktop-settings.ini"));
  }

  assert(!MigratePortableAppState(old.c_str(), portable_fd, portable.c_str(), portable_fd));
  fs::create_symlink(old/"old-trace.log", old/"recent-websites.txt");
  assert(!migrate()); // No link traversal. A partial import is retryable.
  assert(!fs::exists(portable/".winbrew-state-migrated-v1"));
  fs::remove(old/"recent-websites.txt");
  const auto legacy_session = old/"wine11-steam/session.v1";
  fs::permissions(legacy_session, legacy_desktop_mode);
  assert(!migrate());
  assert(!fs::exists(portable/".winbrew-state-migrated-v1"));
  fs::permissions(legacy_session, private_mode);
  std::ofstream(portable/"desktop-settings.ini") << "new portable edit";
  assert(migrate());
  std::ifstream settings(portable/"desktop-settings.ini");
  std::string line;
  assert(std::getline(settings,line) && line == "new portable edit");
  assert(fs::exists(portable/"desktop-settings.ini.icons"));
  assert((fs::status(portable/"desktop-settings.ini.icons").permissions() & fs::perms::all) == private_mode);
  assert((fs::status(old/"desktop-settings.ini.icons").permissions() & fs::perms::all) == legacy_desktop_mode);
  assert(fs::exists(old/"old-trace.log") && !fs::exists(portable/"old-trace.log"));
  const auto state = portable/"wine11-steam";
  playden::Storage destination(state.string());
  playden::SessionStore session(destination);
  auto loaded = session.Load();
  assert(loaded.ok() && loaded.value() && loaded.value()->account_name == "fixture-user");
  assert((fs::status(state/"session.v1").permissions() & fs::perms::all) ==
         (fs::perms::owner_read | fs::perms::owner_write));
  assert(session.Clear().ok());
  assert(migrate());
  assert(!fs::exists(state/"session.v1"));
  assert(fs::exists(old/"wine11-steam/session.v1"));

  const auto moved = fs::path(root)/"moved";
  fs::rename(portable.parent_path().parent_path(), moved);
  const auto moved_state = moved/"userdata/app-state";
  assert(MigratePortableAppState(nullptr, -1, moved_state.c_str(), portable_fd));
  assert(!fs::exists(moved_state/"wine11-steam/session.v1"));
  assert(close(old_fd) == 0 && close(portable_fd) == 0);
  fs::remove_all(root);
  std::puts("PASS: anchored state import, exclusive legacy lease, no overwrite, retry, move, and no session resurrection");
}

