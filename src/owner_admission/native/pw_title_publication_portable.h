/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef WINE11_PW_TITLE_PUBLICATION_PORTABLE_H
#define WINE11_PW_TITLE_PUBLICATION_PORTABLE_H

#include "pw_title_publication_native.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Admit a portable Vapor title against the already-open /app0 directory.
 * Resolve its relocated physical namespace before publishing launch paths.
 * platform->host_root is the optional host-test prefix, never a launch path.
 * As with open(), callers initialize and own the output lease. */
int pw_title_publication_open_portable(
    const PwTitlePublicationDescriptor *before, const PwTitlePublicationPlatform *platform,
    int mounted_title, PwTitleLaunch *resolved, PwTitlePublicationLease *lease,
    char *error, size_t error_size);

/* Resolve the personal profile beside an admitted portable title. Call only
 * after open_portable succeeds and while mounted_title still refers to it. */
int pw_title_publication_personal_profile(const PwTitlePublicationPlatform *platform,
    int mounted_title, const char *title_id, char *profile, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif
