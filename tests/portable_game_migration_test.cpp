// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/steam_integration/portable_game_migration.hpp"
#include "library/model.h"
#include "platform/managed_directory.h"
#include "platform/managed_file_lock.h"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <unistd.h>

namespace fs = std::filesystem;
using ww::steam_integration::MigratePortableGames;
using namespace playden::platform;

namespace {
std::string Read(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  assert(file);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
}

int main() {
  char fixture[] = "/tmp/winbrew-game-import-XXXXXX";
  assert(mkdtemp(fixture));
  const fs::path root(fixture);
  const auto data = root / "data";
  const auto legacy = data / "wine11/wine11-games";
  const auto base = root / "PPSA77382";
  const auto portable = base / "userdata/app-state";
  const auto local = portable / "wine11-steam/data/wine11/wine11-games";
  const auto stage = local.parent_path() / ".winbrew-games-import";
  const auto game = playden::ToKey(playden::GameId::Steam(100));
  const auto partial = playden::ToKey(playden::GameId::Steam(200));
  const auto registry = game + "\tconsole\t131072\n" + partial + "\tconsole\t0\tpaused\n";
  const std::string large(512 * 1024 + 7, 'g');
  fs::create_directories(legacy / game / "content");
  fs::create_directories(legacy / partial);
  fs::create_directories(portable);
  fs::permissions(legacy.parent_path(), fs::perms::owner_all | fs::perms::group_read |
      fs::perms::group_exec | fs::perms::others_read | fs::perms::others_exec);
  fs::permissions(legacy, fs::perms::owner_all);
  fs::permissions(portable, fs::perms::owner_all);
  std::ofstream(legacy / "wine11-install.lock");
  fs::permissions(legacy / "wine11-install.lock", fs::perms::owner_read | fs::perms::owner_write);
  std::ofstream(legacy / ".playden-games") << registry;
  std::ofstream(legacy / game / "content" / "game.bin", std::ios::binary) << large;
  fs::permissions(legacy / game / "content" / "game.bin", fs::perms::owner_all);
  std::ofstream(legacy / game / ".playden-install.json") << "fixture record";
  std::ofstream(legacy / partial / ".playden-download") << "paused download";
  const int data_fd = open(data.c_str(), O_RDONLY | O_DIRECTORY);
  const int portable_fd = open(portable.c_str(), O_RDONLY | O_DIRECTORY);
  assert(data_fd >= 0 && portable_fd >= 0);
  std::atomic<bool> stop{false};
  const auto migrate = [&] {
    return MigratePortableGames(portable.c_str(), portable_fd, data_fd, stop, data.c_str());
  };
  assert(!MigratePortableGames(portable.c_str(), portable_fd, portable_fd, stop, data.c_str()));
  {
    auto source = ManagedDirectory::Open(legacy, DirectoryPolicy::kPrivate);
    assert(source);
    auto busy = ManagedFileLock::Acquire(*source, "wine11-install.lock", LockMode::kPublisher);
    assert(busy && !migrate());
    assert(!fs::exists(local / game));
  }
  stop.store(true);
  assert(!migrate());
  stop.store(false);
  fs::create_symlink(legacy / ".playden-games", legacy / partial / "wrong-link");
  assert(!migrate());
  assert(!fs::exists(local / game) && !fs::exists(local / ".playden-games"));
  fs::remove(legacy / partial / "wrong-link");
  assert(fs::exists(stage / partial));
  std::ofstream(stage / partial / ".winbrew-import-partial") << "interrupted scratch";
  assert(migrate());
  assert(!fs::exists(stage));
  assert(Read(local / ".playden-games") == registry);
  assert(Read(local / game / "content" / "game.bin") == large);
  assert(fs::status(local / game / "content" / "game.bin").permissions() == fs::perms::owner_all);
  assert(Read(local / partial / ".playden-download") == "paused download");
  assert(Read(legacy / game / "content" / "game.bin") == large);
  assert(Read(legacy / ".playden-games") == registry);

  const auto moved = root / "moved";
  fs::rename(base, moved);
  const auto moved_state = moved / "userdata/app-state";
  fs::remove(moved_state / "wine11-steam/data/wine11/wine11-games" / game / "content" / "game.bin");
  assert(MigratePortableGames(moved_state.c_str(), portable_fd, -1, stop, data.c_str()));
  assert(!fs::exists(moved_state / "wine11-steam/data/wine11/wine11-games" / game / "content" / "game.bin"));
  assert(close(portable_fd) == 0 && close(data_fd) == 0);
  fs::remove_all(root);
  std::puts("PASS: portable game import, retained legacy data, interrupted copy recovery and move");
}
