// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>

namespace ww::steam_integration {
// Stages the legacy download registry and payload without modifying the
// original. Run on a startup worker before attaching the download service.
bool MigratePortableGames(const char* portable_root, int portable_anchor, int data_anchor,
                          const std::atomic<bool>& stop, const char* data_path = "/data");
}  // namespace ww::steam_integration
