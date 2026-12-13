// SPDX-License-Identifier: GPL-3.0-or-later
#include "portable_state_migration.hpp"
#include "native_paths.hpp"
#include "platform/storage.h"
#include <array>
#include <cerrno>
#include <cstdint>
#include <sys/stat.h>
#include <unistd.h>

namespace ww::steam_integration {
namespace {
using playden::Bytes;
using playden::Storage;
using playden::StorageError;
using playden::platform::DirectoryPolicy;
using playden::platform::LockMode;
using playden::platform::ManagedDirectory;
using playden::platform::ManagedFileLock;

constexpr auto kReceipt = ".winbrew-state-migrated-v1";
constexpr auto kStateLock = "wine11-state.lock";
constexpr std::size_t kMaxSmallFile = 64 * 1024;
const Bytes kCompleted{'1', '\n'};
enum class CopyPolicy { kManagedSettings, kLegacyDesktop, kSession };

std::optional<ManagedDirectory> Anchored(const char* path, int descriptor, DirectoryPolicy policy) {
  if (!path || descriptor < 0) return {};
  auto directory = ManagedDirectory::Open(path, policy);
  struct stat held{}, named{};
  if (!directory || fstat(descriptor, &held) || fstat(directory->fd(), &named) ||
      !S_ISDIR(held.st_mode) || held.st_dev != named.st_dev || held.st_ino != named.st_ino ||
      !directory->Validate()) return {};
  return directory;
}

bool CopyMissing(const ManagedDirectory& source, const ManagedDirectory& target, const char* name,
                 CopyPolicy policy) {
  Storage destination(target.path().string());
  const bool private_file = policy == CopyPolicy::kSession;
  const auto mode = private_file ? std::optional<mode_t>(0600) : std::nullopt;
  const int existing = target.OpenRegularFile(name, true, mode);
  if (existing >= 0) {
    struct stat st{};
    const bool valid = fstat(existing, &st) == 0 && st.st_nlink == 1 &&
        (st.st_mode & 07777) == 0600 && st.st_size >= (private_file ? 1 : 0) &&
        static_cast<std::uint64_t>(st.st_size) <= kMaxSmallFile && fsync(existing) == 0;
    const bool closed = close(existing) == 0;
    // Preserve newer files and any already published copy.
    return valid && closed && target.Sync();
  }
  if (errno != ENOENT || !target.Validate()) return false;
  const int fd = source.OpenRegularFile(name, true, mode);
  if (fd < 0) return errno == ENOENT && source.Validate();
  struct stat before{}, after{}, named{};
  bool ok = fstat(fd, &before) == 0 && before.st_nlink == 1 && before.st_size >= (private_file ? 1 : 0) &&
      static_cast<std::uint64_t>(before.st_size) <= kMaxSmallFile;
  const auto source_mode = before.st_mode & 07777;
  // Older builds wrote these desktop settings as 0666. Only the fixed
  // desktop list may use that mode, and publication still creates 0600 files.
  ok = ok && (source_mode == 0600 || (!private_file && source_mode == 0644) ||
      (policy == CopyPolicy::kLegacyDesktop && source_mode == 0666));
  struct Buffer {
    Bytes bytes;
    ~Buffer() {
      // The saved Steam session is opaque to migration and is never logged.
      volatile std::uint8_t* data = bytes.data();
      for (std::size_t i = 0; i < bytes.size(); ++i) data[i] = 0;
    }
  } contents;
  if (ok) contents.bytes.resize(static_cast<std::size_t>(before.st_size));
  std::size_t done = 0;
  while (ok && done < contents.bytes.size()) {
    const auto read_bytes = read(fd, contents.bytes.data() + done, contents.bytes.size() - done);
    if (read_bytes < 0 && errno == EINTR) continue;
    if (read_bytes <= 0) { ok = false; break; }
    done += static_cast<std::size_t>(read_bytes);
  }
  ok = ok && fstat(fd, &after) == 0 && source.InspectChild(name, &named) &&
      before.st_dev == after.st_dev && before.st_ino == after.st_ino && before.st_size == after.st_size &&
      before.st_mtim.tv_sec == after.st_mtim.tv_sec && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec &&
      before.st_ctim.tv_sec == after.st_ctim.tv_sec && before.st_ctim.tv_nsec == after.st_ctim.tv_nsec &&
      after.st_dev == named.st_dev && after.st_ino == named.st_ino && source.Validate();
  const bool closed = close(fd) == 0;
  if (!ok || !closed || !target.Validate()) return false;
  return destination.WriteDurableExclusive(name, contents.bytes).ok();
}
}  // namespace

bool MigratePortableAppState(const char* legacy_root, int legacy_anchor,
                             const char* portable_root, int portable_anchor) {
  auto destination = Anchored(portable_root, portable_anchor, DirectoryPolicy::kPrivate);
  if (!destination) return false;
  auto paths = PrepareNativeAccountPaths(portable_root, portable_anchor);
  if (!paths) return false;
  Storage storage(destination->path().string());
  const auto complete = storage.ReadDurable(kReceipt, kCompleted.size());
  if (complete.ok()) return complete.value() == kCompleted;
  if (complete.error() != StorageError::kNotFound) return false;

  auto legacy = Anchored(legacy_root, legacy_anchor, DirectoryPolicy::kApprovedTree);
  if (!legacy || legacy->path() == destination->path()) return false;
  auto steam = legacy->OpenChild("wine11-steam", DirectoryPolicy::kPrivate);
  if (!steam && errno != ENOENT) return false;
  std::optional<ManagedFileLock> legacy_lease;
  if (steam) {
    legacy_lease = ManagedFileLock::Acquire(*steam, kStateLock, LockMode::kReader);
    if (!legacy_lease) return false;
  }
  constexpr std::array<const char*, 5> desktop{
      "desktop-settings.ini", "desktop-settings.ini.username", "desktop-settings.ini.icons",
      "vapor-shortcuts.txt", "recent-websites.txt"};
  for (const auto* name : desktop) {
    if (!CopyMissing(*legacy, *destination, name, CopyPolicy::kLegacyDesktop)) return false;
  }
  if (steam && (!CopyMissing(*steam, paths->state, "controller-layouts.v1", CopyPolicy::kManagedSettings) ||
                !CopyMissing(*steam, paths->state, "session.v1", CopyPolicy::kSession) ||
                !legacy_lease->Validate(*steam, kStateLock))) return false;

  return legacy->Validate() && destination->Validate() &&
      paths->state_lease.Validate(paths->state, kStateLock) &&
      storage.WriteDurableExclusive(kReceipt, kCompleted).ok();
}
}  // namespace ww::steam_integration

