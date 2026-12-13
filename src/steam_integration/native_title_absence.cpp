// SPDX-License-Identifier: GPL-3.0-or-later
#include "native_title_absence.hpp"
#include "platform/ps5/console_services.h"
#include "platform/ps5/title_database.h"
#include "platform/ps5/title_registry.h"
#include "platform/ps5/title_allow_list.h"
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
namespace ww::steam_integration {
namespace {
TitleObservation Path(const std::string& parent, const std::string& title, bool directory = false) {
  TitleObservation result = TitleObservation::unknown;
  const bool ok = playden::ps5::WithRoot([&] {
    struct stat st{};
    if (lstat(parent.c_str(), &st) || !S_ISDIR(st.st_mode)) return false;
    errno = 0;
    if (lstat((parent + "/" + title).c_str(), &st) == 0)
      result = !directory || S_ISDIR(st.st_mode) ? TitleObservation::present : TitleObservation::unknown;
    else if (errno == ENOENT) result = TitleObservation::absent;
    return result != TitleObservation::unknown;
  });
  return ok ? result : TitleObservation::unknown;
}
TitleObservation ManualTitle(const std::string& title, const std::string& source_root) {
  const char* path = "/data/shadowmount/manual.status";
  TitleObservation state = TitleObservation::unknown;
  const bool ok = playden::ps5::WithRoot([&] {
    struct stat parent{}, first{}, last{};
    if (lstat("/data/shadowmount", &parent) || !S_ISDIR(parent.st_mode) || parent.st_uid != 0) return false;
    const int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    if (fstat(fd, &first) || !S_ISREG(first.st_mode) || first.st_uid != 0 ||
        first.st_size < 1 || first.st_size > 1024 * 1024) { close(fd); return false; }
    std::string records(static_cast<std::size_t>(first.st_size), '\0');
    std::size_t offset = 0;
    while (offset < records.size()) {
      const auto count = read(fd, records.data() + offset, records.size() - offset);
      if (count < 0 && errno == EINTR) continue;
      if (count <= 0) break;
      offset += static_cast<std::size_t>(count);
    }
    const bool closed = close(fd) == 0;
    if (!closed || offset != records.size() || lstat(path, &last) ||
        first.st_dev != last.st_dev || first.st_ino != last.st_ino || first.st_size != last.st_size) return false;
    state = ObserveManualTitle(records, title, source_root);
    return true;
  });
  return ok ? state : TitleObservation::unknown;
}
}
TitleObservation ObserveNativeHomeTitle(const std::string& title, const std::string& source_root) {
  if (!IsVaporTitleId(title)) return TitleObservation::unknown;
  const auto state = playden::ps5::ReadNativeTitleDatabase(title);
  if (state.inventory == playden::runtime::TitleAvailability::kUnknown) return TitleObservation::unknown;
  if (state.inventory == playden::runtime::TitleAvailability::kFree)
    return ObserveHomeTitle(ObserveHomeTitle(TitleObservation::absent, Path("/user/app", title)), ManualTitle(title, source_root));
  // A conflicting row or a title on a different volume cannot arm removal.
  if (!state.identity || state.identity->metadata_path != "/user/app/" + title + "/sce_sys")
    return TitleObservation::unknown;
  return ObserveHomeTitle(ObserveHomeTitle(TitleObservation::present, Path("/user/app", title, true)), ManualTitle(title, source_root));
}
TitleObservation VerifyNativeTitleAbsent(playden::homebrew::RuntimeHost& host, const std::string& title,
                                         const std::string& source_root) {
  TitleAbsenceInputs inputs;
  inputs.runtime_record = [&host](const std::string& id) {
    const auto state = host.Shared();
    if (!state || state->status != playden::homebrew::RuntimeHostStatus::kReady || !state->installs_known)
      return TitleObservation::unknown;
    for (const auto& item : state->installs) if (item.title_id == id) return TitleObservation::present;
    return TitleObservation::absent;
  };
  inputs.database = [](const std::string& id) {
    const auto state = playden::ps5::ReadNativeTitleDatabase(id).inventory;
    return state == playden::runtime::TitleAvailability::kFree ? TitleObservation::absent :
           state == playden::runtime::TitleAvailability::kOccupied ? TitleObservation::present : TitleObservation::unknown;
  };
  inputs.shadowmount = [&source_root](const std::string& id) {
#if defined(PLAYDEN_RUNTIME_PORTABLE_NAMESPACE)
    playden::ps5::TitleRegistry registry(playden::ps5::ShadowMountPost, source_root,
                                         playden::ps5::IsPortableTitleSourceRoot(source_root));
#else
    if (source_root != "/data/homebrew") return TitleObservation::unknown;
    playden::ps5::TitleRegistry registry(playden::ps5::ShadowMountPost);
#endif
    const auto state = registry.Query(id).state;
    return state == playden::ps5::RegistrationState::kAbsent ? TitleObservation::absent :
           state == playden::ps5::RegistrationState::kUnavailable ? TitleObservation::unknown : TitleObservation::present;
  };
  inputs.homebrew_source = [&source_root](const std::string& id) { return Path(source_root, id); };
  inputs.native_install = [](const std::string& id) { return Path("/user/app", id); };
  return VerifyTitleAbsent(title, inputs);
}
}
