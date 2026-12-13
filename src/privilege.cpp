// SPDX-License-Identifier: GPL-3.0-or-later
#include "privilege.hpp"
#include <atomic>
#include <mutex>
#include <utility>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ww::privilege {
namespace {
std::atomic<Raise> current{nullptr};
std::mutex directory_mutex;
std::string app_user_directory;
}
void install(Raise raise) { current.store(raise, std::memory_order_release); }
bool installed() { return current.load(std::memory_order_acquire) != nullptr; }
std::string set_app_user_directory(std::string directory) {
  const std::lock_guard lock(directory_mutex);
  return std::exchange(app_user_directory, std::move(directory));
}
bool uses_app_user(std::string_view path) {
  const std::lock_guard lock(directory_mutex);
  if (app_user_directory.empty() || !path.starts_with(app_user_directory)) return false;
  path.remove_prefix(app_user_directory.size());
  if (path.empty()) return true;
  if (path.front() != '/') return false;
  path.remove_prefix(1);
  for (;;) {
    const auto slash = path.find('/');
    const auto part = path.substr(0, slash);
    if (part.empty() || part == "." || part == ".." || part.find('\\') != std::string_view::npos) return false;
    if (slash == std::string_view::npos) return true;
    path.remove_prefix(slash + 1);
  }
}
bool owns_descriptor(int fd) {
#ifdef _WIN32
  (void)fd;
  return false;
#else
  struct stat st{};
  return fstat(fd, &st) == 0 && st.st_uid == geteuid();
#endif
}
int run_step(int (*step)(void *), void *context) {
  const Raise raise = current.load(std::memory_order_acquire);
  return raise ? raise(step, context) : step(context);
}
}  // namespace ww::privilege
