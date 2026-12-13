// SPDX-License-Identifier: GPL-3.0-or-later
#include "portable_game_migration.hpp"
#include "native_paths.hpp"
#include "platform/storage.h"
#include "library/model.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <filesystem>
#include <memory>
#include <unistd.h>

namespace ww::steam_integration {
namespace {
namespace fs = std::filesystem;
using playden::platform::DirectoryPolicy;
using playden::platform::LockMode;
using playden::platform::ManagedDirectory;
using playden::platform::ManagedFileLock;

constexpr char kGames[] = "wine11-games";
constexpr char kLock[] = "wine11-install.lock";
constexpr char kStage[] = ".winbrew-games-import";
constexpr char kReceipt[] = ".winbrew-games-imported-v1";
constexpr char kPending[] = ".winbrew-import-partial";
const playden::Bytes kDone{'1', '\n'};

bool Stable(const struct stat& before, const struct stat& after) {
  return before.st_dev == after.st_dev && before.st_ino == after.st_ino &&
      before.st_uid == after.st_uid && before.st_mode == after.st_mode &&
      before.st_size == after.st_size && before.st_nlink == after.st_nlink &&
      before.st_mtim.tv_sec == after.st_mtim.tv_sec && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec &&
      before.st_ctim.tv_sec == after.st_ctim.tv_sec && before.st_ctim.tv_nsec == after.st_ctim.tv_nsec;
}

std::optional<std::vector<std::string>> Entries(const ManagedDirectory& directory) {
  if (!directory.Validate()) return {};
  std::vector<std::string> names;
  std::error_code error;
  for (fs::directory_iterator it(directory.path(), error), end; !error && it != end; it.increment(error))
    names.push_back(it->path().filename().string());
  if (error || !directory.Validate()) return {};
  std::sort(names.begin(), names.end());
  return names;
}

bool ReadExact(int fd, char* buffer, std::size_t count) {
  while (count) {
    const auto amount = read(fd, buffer, count);
    if (amount < 0 && errno == EINTR) continue;
    if (amount <= 0) return false;
    buffer += amount;
    count -= static_cast<std::size_t>(amount);
  }
  return true;
}

bool WriteExact(int fd, const char* buffer, std::size_t count) {
  while (count) {
    const auto amount = write(fd, buffer, count);
    if (amount < 0 && errno == EINTR) continue;
    if (amount <= 0) return false;
    buffer += amount;
    count -= static_cast<std::size_t>(amount);
  }
  return true;
}

bool RemovePartial(const ManagedDirectory& target) {
  struct stat partial{};
  if (!target.InspectChild(kPending, &partial)) return errno == ENOENT;
  return S_ISREG(partial.st_mode) && partial.st_nlink == 1 && !(partial.st_mode & 07000) &&
      target.RemoveRegularFile(kPending) && target.Sync();
}

struct Buffers {
  std::array<char, 128 * 1024> source, target;
};

bool CopyFile(const ManagedDirectory& source, const ManagedDirectory& stage, const std::string& name,
              const struct stat& expected, Buffers& buffers, const std::atomic<bool>& stop) {
  const int input = source.OpenRegularFile(name, true);
  if (input < 0) return false;
  const mode_t mode = expected.st_mode & 0777;
  int output = stage.OpenRegularFile(name, true, mode);
  const bool existing = output >= 0;
  if (!existing && errno == ENOENT) {
    output = stage.CreateExclusiveFile(kPending, 0600);
  }
  struct stat before{}, after{}, named{}, destination{};
  bool ok = output >= 0 && fstat(input, &before) == 0 && Stable(expected, before) &&
      fstat(output, &destination) == 0 && destination.st_nlink == 1 &&
      (!existing || destination.st_size == before.st_size);
  for (off_t left = before.st_size; ok && left > 0;) {
    if (stop.load(std::memory_order_relaxed)) { ok = false; break; }
    const auto count = static_cast<std::size_t>(std::min<off_t>(left, buffers.source.size()));
    ok = ReadExact(input, buffers.source.data(), count) &&
        (existing ? ReadExact(output, buffers.target.data(), count) &&
                        std::equal(buffers.source.data(), buffers.source.data() + count, buffers.target.data())
                  : WriteExact(output, buffers.source.data(), count));
    left -= count;
  }
  ok = ok && fstat(input, &after) == 0 && source.InspectChild(name, &named) &&
      Stable(before, after) && Stable(after, named) && source.Validate();
  if (close(input) != 0) ok = false;
  if (output < 0) return false;
  ok = ok && (existing ? fstat(output, &after) == 0 && Stable(destination, after)
                       : fchmod(output, mode) == 0 && fsync(output) == 0);
  if (close(output) != 0) ok = false;
  if (!ok || existing) return ok;
  return stage.RenameChild(kPending, stage, name, false) && stage.Sync();
}

bool RootEntry(const std::string& name, mode_t mode) {
  if (S_ISREG(mode))
    return name == ".playden-games" || name == ".playden-downloads-dismissed" ||
           name == ".playden-default-volume";
  const auto game = playden::ParseKey(name);
  return S_ISDIR(mode) && game && game->store == playden::Store::kSteam && playden::ToKey(*game) == name;
}

bool CopyTree(const ManagedDirectory& source, const ManagedDirectory& stage, dev_t source_device,
              Buffers& buffers, const std::atomic<bool>& stop, unsigned depth = 0) {
  struct stat before{}, after{};
  if (depth > 64 || stop.load(std::memory_order_relaxed) || fstat(source.fd(), &before) != 0) return false;
  const auto names = Entries(source);
  if (!names || std::binary_search(names->begin(), names->end(), kPending) ||
      !RemovePartial(stage)) return false;
  const auto staged = Entries(stage);
  if (!staged) return false;
  for (const auto& name : *staged) {
    if (depth == 0 && name == kReceipt) continue;
    if (!std::binary_search(names->begin(), names->end(), name)) return false;
  }
  for (const auto& name : *names) {
    if (stop.load(std::memory_order_relaxed)) return false;
    if (depth == 0 && name == kLock) continue;
    if (depth == 0 && (name == ".vapor-retired" || name == ".vapor-title-trash")) {
      auto cleanup = source.OpenChild(name, DirectoryPolicy::kPrivate);
      auto pending = cleanup ? Entries(*cleanup) : std::nullopt;
      if (!pending || !pending->empty()) return false;
      continue;
    }
    struct stat info{};
    if (!source.InspectChild(name, &info) || info.st_dev != source_device || info.st_uid != geteuid() ||
        (info.st_mode & 07000) || (depth == 0 && !RootEntry(name, info.st_mode))) return false;
    if (S_ISDIR(info.st_mode)) {
      auto from = source.OpenChild(name, DirectoryPolicy::kApprovedTree);
      auto to = stage.OpenChild(name, DirectoryPolicy::kApprovedTree, true, info.st_mode & 0777);
      struct stat opened{}, copied{};
      if (!from || !to || fstat(from->fd(), &opened) || !Stable(info, opened) ||
          fstat(to->fd(), &copied) || copied.st_uid != geteuid() || (copied.st_mode & 07777) != (info.st_mode & 0777) ||
          !CopyTree(*from, *to, source_device, buffers, stop, depth + 1)) return false;
    } else if (info.st_nlink != 1 || info.st_size < 0 ||
               !CopyFile(source, stage, name, info, buffers, stop)) return false;
  }
  return fstat(source.fd(), &after) == 0 && Stable(before, after) && source.Validate() && stage.Sync();
}

bool RecordCompletion(const ManagedDirectory& directory) {
  playden::Storage storage(directory.path().string());
  const auto result = storage.ReadDurable(kReceipt, kDone.size());
  if (result.ok()) return result.value() == kDone;
  return result.error() == playden::StorageError::kNotFound &&
      storage.WriteDurableExclusive(kReceipt, kDone).ok();
}
}  // namespace

bool MigratePortableGames(const char* portable_root, int portable_anchor, int data_anchor,
                          const std::atomic<bool>& stop, const char* data_path) {
  if (stop.load(std::memory_order_relaxed)) return false;
  auto paths = PrepareNativePaths(portable_root, portable_anchor, kPortableStorage);
  if (!paths) return false;
  const auto& target = paths->games;
  playden::Storage storage(target.path().string());
  const auto done = storage.ReadDurable(kReceipt, kDone.size());
  if (done.ok()) return done.value() == kDone;
  if (done.error() != playden::StorageError::kNotFound || !data_path || data_anchor < 0) return false;

  auto data = ManagedDirectory::Open(data_path, DirectoryPolicy::kApprovedTree);
  struct stat held{}, named{}, before{};
  if (!data || data->path().filename() != "data" || fstat(data_anchor, &held) ||
      fstat(data->fd(), &named) || held.st_ino != named.st_ino || held.st_dev != named.st_dev ||
      !data->Validate()) return false;
  auto wine = data->OpenChild("wine11", DirectoryPolicy::kApprovedTree);
  if (!wine) return errno == ENOENT && data->Validate() && RecordCompletion(target);
  const auto expected_owner = data->path() == "/data" ? uid_t{0} : held.st_uid;
  if (fstat(wine->fd(), &named) || named.st_uid != expected_owner || (named.st_mode & 07777) != 0755) return false;
  auto legacy = wine->OpenChild(kGames, DirectoryPolicy::kPrivate);
  if (!legacy) return errno == ENOENT && wine->Validate() && RecordCompletion(target);
  if (legacy->path() == target.path() || fstat(legacy->fd(), &before) || before.st_uid != geteuid() ||
      (before.st_mode & 07777) != 0700) return false;
  const auto legacy_lease = ManagedFileLock::Acquire(*legacy, kLock, LockMode::kReader);
  if (!legacy_lease) return false;
  const auto local_lease = ManagedFileLock::Acquire(target, kLock, LockMode::kPublisher);
  if (!local_lease) return false;
  const auto empty = Entries(target);
  if (!empty || *empty != std::vector<std::string>{kLock}) return false;

  // Open the staging namespace with the approved-tree policy so payload
  // directories can retain their modes beneath a private 0700 top level.
  auto parent = ManagedDirectory::Open(target.path().parent_path(), DirectoryPolicy::kApprovedTree);
  if (!parent || !parent->InspectChild(kGames, &held) || fstat(target.fd(), &named) || !Stable(held, named))
    return false;
  auto stage = parent->OpenChild(kStage, DirectoryPolicy::kApprovedTree, true, 0700);
  if (!stage || fstat(stage->fd(), &named) || named.st_uid != geteuid() || (named.st_mode & 07777) != 0700) return false;
  auto source = ManagedDirectory::Open(legacy->path(), DirectoryPolicy::kApprovedTree);
  if (!source || fstat(source->fd(), &named) || !Stable(before, named)) return false;
  auto buffers = std::make_unique<Buffers>();
  if (!CopyTree(*source, *stage, before.st_dev, *buffers, stop) ||
      stop.load(std::memory_order_relaxed) || !legacy_lease->Validate(*legacy, kLock) ||
      !local_lease->Validate(target, kLock) || !paths->state_lease.Validate(paths->state, "wine11-state.lock") ||
      !RecordCompletion(*stage)) return false;
  // Exclusive app-state lease prevents another WinBrew from opening the
  // temporary empty mount point between removal and publication. A restart
  // recreates the empty mount point if power was lost before rename.
  return target.RemoveRegularFile(kLock) && parent->RemoveEmptyDirectory(kGames) &&
      parent->RenameChild(kStage, *parent, kGames, false) && parent->Sync();
}
}  // namespace ww::steam_integration
