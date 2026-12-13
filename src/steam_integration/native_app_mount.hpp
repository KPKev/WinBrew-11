// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <sys/types.h>
namespace ww::steam_integration {
// Resolves the physical, link-free source directory backing the active app
// mount. The caller supplies the trusted, fixed set of publication locations.
bool ResolvePortableAppRoot(int anchor, const char* const* sources, std::size_t count,
                            char* output, std::size_t capacity, const char* mounted_view = nullptr);
// Provision a bounded writable area before dropping privileges. The returned
// directory must be opened after switching to app_uid.
bool PreparePortableAppState(int anchor, const char* install_root, uid_t app_uid,
                             char* output, std::size_t capacity, const char* mounted_view = nullptr);
// The anchor must be opened on the immutable /app0 mount before root changes.
// Finds the same mount afterward and builds the packaged CA path.
bool ResolvePackagedCa(int anchor, const char* const* roots, std::size_t count,
                       char* output, std::size_t capacity);
}
