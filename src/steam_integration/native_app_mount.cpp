// SPDX-License-Identifier: GPL-3.0-or-later
#include "native_app_mount.hpp"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __PROSPERO__
#include "platform/random_id.h"
#include <sys/mount.h>
extern "C" int sceKernelDlsym(int, const char*, void**);
#endif
namespace ww::steam_integration {
namespace {
int OpenPhysicalPath(const char* name) {
  std::string_view path(name);
  if (path.size() < 2 || path.front() != '/' || path.back() == '/') return -1;
#ifdef __PROSPERO__
  char canonical[PATH_MAX]{};
  struct stat before{}, actual{};
  if (!::realpath(name, canonical) || path != canonical ||
      lstat(name, &before) != 0 || !S_ISDIR(before.st_mode)) return -1;
  const int fd = open(name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return -1;
  if (fstat(fd, &actual) == 0 && before.st_dev == actual.st_dev && before.st_ino == actual.st_ino &&
      ::realpath(name, canonical) && path == canonical &&
      lstat(name, &before) == 0 && S_ISDIR(before.st_mode) &&
      before.st_dev == actual.st_dev && before.st_ino == actual.st_ino) return fd;
  close(fd);
  return -1;
#else
  path.remove_prefix(1);
  int parent = open("/", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  while (parent >= 0) {
    const auto slash = path.find('/');
    const auto part = path.substr(0, slash);
    int child = -1;
    if (!part.empty() && part != "." && part != "..")
      child = openat(parent, std::string(part).c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(parent);
    if (slash == std::string_view::npos || child < 0) return child;
    parent = child;
    path.remove_prefix(slash + 1);
  }
  return -1;
#endif
}
bool MatchesMount(int fd, const struct stat& original) {
  struct stat candidate{};
  return fstat(fd, &candidate) == 0 && S_ISDIR(candidate.st_mode) &&
      candidate.st_dev == original.st_dev && candidate.st_ino == original.st_ino;
}

#ifdef __PROSPERO__
bool PathMatchesMount(const char* path, const struct stat& info) {
  const int fd = OpenPhysicalPath(path);
  if (fd < 0) return false;
  const bool matched = MatchesMount(fd, info);
  close(fd);
  return matched;
}

bool ReadNullfsSource(int fd, struct statfs& info) {
  using Query = int (*)(int, struct statfs*);
  static const Query query = [] {
    void* symbol = nullptr;
    if (sceKernelDlsym(0x2001, "_fstatfs", &symbol) != 0) return Query{};
    return reinterpret_cast<Query>(symbol);
  }();
  return query && query(fd, &info) == 0 &&
      std::memchr(info.f_fstypename, 0, sizeof(info.f_fstypename)) &&
      std::strcmp(info.f_fstypename, "nullfs") == 0 &&
      std::memchr(info.f_mntfromname, 0, sizeof(info.f_mntfromname));
}

// A nullfs layer supplies a new device number but keeps the lower inode.
// Follow only kernel-reported source paths and retain the inode check in
// case a recorded path now refers to a replacement directory.
bool MatchesBackingMount(int anchor, int candidate_fd, const struct stat& app) {
  struct stat candidate{};
  if (fstat(candidate_fd, &candidate) != 0 || candidate.st_ino != app.st_ino)
    return false;
  int current = dup(anchor);
  for (int layer = 0; current >= 0 && layer < 8; ++layer) {
    struct statfs info{};
    const bool has_source = ReadNullfsSource(current, info);
    close(current);
    current = has_source ? OpenPhysicalPath(info.f_mntfromname) : -1;
    struct stat lower{};
    if (current < 0) break;
    if (fstat(current, &lower) != 0 || lower.st_ino != app.st_ino) break;
    if (lower.st_dev == candidate.st_dev) {
      close(current);
      return true;
    }
  }
  if (current >= 0) close(current);
  return false;
}

// The console can omit the lower mount path. An exclusive file created
// through the physical handle must be readable through the live app view.
bool MatchesLiveAppView(int candidate_fd, const struct stat& app, const char* path,
                        const char* mounted_view) {
  struct stat physical{};
  if (!mounted_view || fstat(candidate_fd, &physical) != 0 ||
      !PathMatchesMount(path, physical) || !PathMatchesMount(mounted_view, app)) return false;
  const auto id = playden::RandomUuid();
  const auto token = playden::RandomUuid();
  if (!id || !token) return false;
  const std::string name = "/.winbrew-root-check-" + *id;
  const std::string source_probe = path + name;
  const int file = open(source_probe.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (file < 0) return false;
  struct stat created{};
  const bool created_known = fstat(file, &created) == 0;
  const bool written = write(file, token->data(), token->size()) == static_cast<ssize_t>(token->size());
  const bool closed = close(file) == 0;
  bool matched = false;
  if (created_known && written && closed && PathMatchesMount(mounted_view, app)) {
    const std::string view_probe = mounted_view + name;
    const int visible = open(view_probe.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (visible >= 0) {
      struct stat info{};
      char received[64]{};
      matched = fstat(visible, &info) == 0 && S_ISREG(info.st_mode) &&
          info.st_uid == geteuid() && info.st_size == static_cast<off_t>(token->size()) &&
          read(visible, received, sizeof(received)) == static_cast<ssize_t>(token->size()) &&
          std::memcmp(received, token->data(), token->size()) == 0;
      close(visible);
    }
  }
  struct stat current{};
  const bool removed = created_known && PathMatchesMount(path, physical) &&
      lstat(source_probe.c_str(), &current) == 0 && S_ISREG(current.st_mode) &&
      current.st_dev == created.st_dev && current.st_ino == created.st_ino &&
      unlink(source_probe.c_str()) == 0;
  return removed && matched && PathMatchesMount(path, physical) && PathMatchesMount(mounted_view, app);
}
#endif

bool MatchesAppSource([[maybe_unused]] int anchor, int candidate_fd, const struct stat& app,
                      [[maybe_unused]] const char* path, [[maybe_unused]] const char* mounted_view) {
  if (MatchesMount(candidate_fd, app)) return true;
#ifdef __PROSPERO__
  return MatchesBackingMount(anchor, candidate_fd, app) || MatchesLiveAppView(candidate_fd, app, path, mounted_view);
#else
  return false;
#endif
}
}  // namespace

bool ResolvePortableAppRoot(int anchor, const char* const* sources, std::size_t count,
                            char* output, std::size_t capacity, const char* mounted_view) {
  if (!output || !capacity) return false;
  output[0] = '\0';
  struct stat original{};
  if (anchor < 0 || !sources || fstat(anchor, &original) != 0 || !S_ISDIR(original.st_mode)) return false;
  const char* match = nullptr;
  for (std::size_t i = 0; i < count; ++i) {
    if (!sources[i]) continue;
    const int fd = OpenPhysicalPath(sources[i]);
    if (fd < 0) continue;
    const bool same = MatchesAppSource(anchor, fd, original, sources[i], mounted_view);
    close(fd);
    if (!same) continue;
    if (match) return false;
    match = sources[i];
  }
  if (!match) return false;
  const int fd = OpenPhysicalPath(match);
  if (fd < 0) return false;
  const bool still_mounted = MatchesAppSource(anchor, fd, original, match, mounted_view);
  close(fd);
  if (!still_mounted) return false;
  const int length = std::snprintf(output, capacity, "%s", match);
  if (length < 0 || static_cast<std::size_t>(length) >= capacity) { output[0] = '\0'; return false; }
  return true;
}
bool PreparePortableAppState(int anchor, const char* install_root, uid_t app_uid,
                             char* output, std::size_t capacity, const char* mounted_view) {
  if (!output || !capacity) return false;
  output[0] = '\0';
  struct stat app{};
  if (anchor < 0 || !install_root || fstat(anchor, &app) || !S_ISDIR(app.st_mode)) return false;
  const std::string path = std::string(install_root) + "/userdata/app-state";
  if (path.size() >= capacity) return false;

  const int root = OpenPhysicalPath(install_root);
  if (root < 0) return false;
  const uid_t creator = geteuid();
  struct stat physical{};
  const bool matched = fstat(root, &physical) == 0 &&
      MatchesAppSource(anchor, root, app, install_root, mounted_view);
#ifdef __PROSPERO__
  const std::string userdata_path = std::string(install_root) + "/userdata";
  const bool directory_ready = matched && PathMatchesMount(install_root, physical) &&
      (mkdir(userdata_path.c_str(), 0755) == 0 || errno == EEXIST);
  const int userdata = directory_ready ? OpenPhysicalPath(userdata_path.c_str()) : -1;
  if (userdata < 0) { close(root); return false; }
  struct stat parent{}, state{}, state_now{};
  const bool ready = fstat(userdata, &parent) == 0 && parent.st_dev == physical.st_dev &&
      parent.st_uid == creator && (parent.st_mode & 07777) == 0755 &&
      PathMatchesMount(userdata_path.c_str(), parent) &&
      (mkdir(path.c_str(), 0700) == 0 || errno == EEXIST) &&
      lstat(path.c_str(), &state) == 0 && S_ISDIR(state.st_mode) && state.st_dev == parent.st_dev &&
      (state.st_uid == creator || state.st_uid == app_uid) && (state.st_mode & 07777) == 0700 &&
      PathMatchesMount(userdata_path.c_str(), parent) &&
      lstat(path.c_str(), &state_now) == 0 && state_now.st_dev == state.st_dev &&
      state_now.st_ino == state.st_ino && state_now.st_mode == state.st_mode &&
      state_now.st_uid == state.st_uid &&
      fsync(userdata) == 0 && fsync(root) == 0;
#else
  const bool directory_ready = matched && (mkdirat(root, "userdata", 0755) == 0 || errno == EEXIST);
  const int userdata = directory_ready ? openat(root, "userdata", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC) : -1;
  if (userdata < 0) { close(root); return false; }
  struct stat parent{}, state{};
  const bool ready = fstat(userdata, &parent) == 0 && parent.st_dev == physical.st_dev &&
      parent.st_uid == creator && (parent.st_mode & 07777) == 0755 &&
      (mkdirat(userdata, "app-state", 0700) == 0 || errno == EEXIST) &&
      fstatat(userdata, "app-state", &state, AT_SYMLINK_NOFOLLOW) == 0 &&
      S_ISDIR(state.st_mode) && state.st_dev == parent.st_dev &&
      (state.st_uid == creator || state.st_uid == app_uid) && (state.st_mode & 07777) == 0700 &&
      fsync(userdata) == 0 && fsync(root) == 0;
#endif
  close(userdata);
  close(root);
  if (!ready) return false;
  const int reopened = OpenPhysicalPath(install_root);
  if (reopened < 0) return false;
  const bool still_mounted = MatchesMount(reopened, physical) &&
      MatchesAppSource(anchor, reopened, app, install_root, mounted_view);
  close(reopened);
  if (!still_mounted) return false;
  std::snprintf(output, capacity, "%s", path.c_str());
  return true;
}

bool ResolvePackagedCa(int anchor, const char* const* roots, std::size_t count,
                       char* output, std::size_t capacity) {
  if (!output || !capacity) return false;
  output[0] = '\0';
  struct stat original{};
  if (anchor < 0 || !roots || fstat(anchor, &original) != 0 || !S_ISDIR(original.st_mode)) return false;
  for (std::size_t i = 0; i < count; ++i) {
    if (!roots[i] || roots[i][0] != '/') continue;
    int fd = open(roots[i], O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (fd < 0) continue;
    const bool same = MatchesMount(fd, original);
    close(fd);
    if (!same) continue;
    int n = std::snprintf(output, capacity, "%s/assets/steam/cacert.pem", roots[i]);
    if (n < 0 || static_cast<std::size_t>(n) >= capacity) { output[0] = '\0'; return false; }
    return true;
  }
  return false;
}
}
