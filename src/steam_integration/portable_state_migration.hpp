// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace ww::steam_integration {
// Runs before either portable desktop or Steam workers can write. Both paths
// must match directory descriptors held by the current WinBrew startup.
bool MigratePortableAppState(const char* legacy_root, int legacy_anchor,
                             const char* portable_root, int portable_anchor);
}  // namespace ww::steam_integration

