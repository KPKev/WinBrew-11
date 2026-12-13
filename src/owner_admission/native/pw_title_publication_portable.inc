/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "pw_title_publication_portable.h"
#include "pw_title_publication_native.inc"

static int find_portable_namespace(int mounted_title, const PwTitlePublicationPlatform *platform,
                                   const char *title, char *root, size_t capacity)
{
    static const char *const locations[] = {
        "/data/homebrew", "/mnt/ext0/homebrew", "/mnt/ext1/homebrew",
        "/mnt/usb0/homebrew", "/mnt/usb1/homebrew", "/mnt/usb2/homebrew", "/mnt/usb3/homebrew",
        "/mnt/usb4/homebrew", "/mnt/usb5/homebrew", "/mnt/usb6/homebrew", "/mnt/usb7/homebrew",
    };
    static const char state[] = "PPSA77382/userdata/app-state/wine11-steam";
    struct stat mounted, current;
    char match[PW_TITLE_PUBLICATION_NATIVE_PATH] = {0};
    if (!platform || fstat(mounted_title, &mounted) || !S_ISDIR(mounted.st_mode)) return 0;
    for (size_t i = 0; i < sizeof(locations) / sizeof(locations[0]); ++i) {
        char base[PW_TITLE_PUBLICATION_NATIVE_PATH], physical[PW_TITLE_PUBLICATION_NATIVE_PATH];
        char source[PW_TITLE_PUBLICATION_NATIVE_PATH];
        const int count = snprintf(base, sizeof(base), "%s/%s", locations[i], state);
        struct stat observed, private_root;
        if (count < 0 || (size_t)count >= sizeof(base) ||
            mapped_path(platform, base, physical, sizeof(physical)) ||
            !no_symlink_ancestors(physical) || lstat(physical, &private_root) ||
            !S_ISDIR(private_root.st_mode) || (private_root.st_mode & 07777) != 0700 ||
            private_root.st_uid != (uid_t)platform->owner_uid) continue;
        const int n = snprintf(source, sizeof(source), "%s/data/homebrew/%s", physical, title);
        if (n < 0 || (size_t)n >= sizeof(source) || !no_symlink_ancestors(source) ||
            lstat(source, &observed) || !S_ISDIR(observed.st_mode) ||
            observed.st_dev != mounted.st_dev || observed.st_ino != mounted.st_ino ||
            observed.st_uid != private_root.st_uid) continue;
        if (match[0]) return 0;
        memcpy(match, physical, strlen(physical) + 1);
    }
    const size_t size = strlen(match) + 1;
    if (size == 1 || size > capacity || fstat(mounted_title, &current) ||
        !same_identity(identity(&mounted), identity(&current))) return 0;
    memcpy(root, match, size);
    return 1;
}

static int portable_dos_path(const PwTitlePublicationPlatform *platform, const char *prefix,
                             char *dos, size_t capacity)
{
    char logical[PW_TITLE_PUBLICATION_NATIVE_PATH], physical[PW_TITLE_PUBLICATION_NATIVE_PATH];
    if (pw_wine_launch_host_dir(prefix, dos, logical, sizeof(logical)) ||
        mapped_path(platform, logical, physical, sizeof(physical))) return 0;
    const size_t length = strlen(physical);
    if (length + 3 > capacity) return 0;
    dos[0] = 'Z'; dos[1] = ':';
    for (size_t i = 0; i <= length; ++i) dos[i + 2] = physical[i] == '/' ? '\\' : physical[i];
    return 1;
}

int pw_title_publication_personal_profile(const PwTitlePublicationPlatform *platform,
    int mounted_title, const char *title_id, char *profile, size_t capacity)
{
    static const char ending[] = "/wine11-steam";
    static const char expected[] = "WINBREW_USER_PROFILE_V2\nuserdata/app-state/Users/Default\n";
    const char *const folders[] = {"Documents", "Desktop"};
    const PwTitlePublicationPlatform physical = {
        .owner_uid = platform ? platform->owner_uid : 0
    };
    char root[PW_TITLE_PUBLICATION_NATIVE_PATH], verified[PW_TITLE_PUBLICATION_NATIVE_PATH];
    char personal[PW_TITLE_PUBLICATION_NATIVE_PATH], path[PW_TITLE_PUBLICATION_NATIVE_PATH];
    if (!profile || !capacity || !title_id_valid(title_id) ||
        !find_portable_namespace(mounted_title, platform, title_id, root, sizeof(root))) return 0;
    const size_t len = strlen(root), suffix = sizeof(ending) - 1;
    if (len <= suffix || strcmp(root + len - suffix, ending)) return 0;
    const int size = snprintf(personal, sizeof(personal), "%.*s/Users/Default", (int)(len - suffix), root);
    if (size < 0 || (size_t)size >= sizeof(personal) || (size_t)size >= capacity ||
        !checked_approved_directory(&physical, personal, 0, NULL) ||
        append_path(path, sizeof(path), personal, ".winbrew-profile-v2")) return 0;
    size_t marker_size = 0;
    uint8_t *marker = read_regular(&physical, path, sizeof(expected) - 1, READ_PRIVATE, &marker_size);
    const int valid = marker && marker_size == sizeof(expected) - 1 && !memcmp(marker, expected, marker_size);
    free(marker);
    if (!valid) return 0;
    for (size_t i = 0; i < sizeof(folders) / sizeof(folders[0]); ++i)
        if (append_path(path, sizeof(path), personal, folders[i]) ||
            !checked_approved_directory(&physical, path, 0, NULL)) return 0;
    if (!find_portable_namespace(mounted_title, platform, title_id, verified, sizeof(verified)) ||
        strcmp(root, verified)) return 0;
    memcpy(profile, personal, (size_t)size + 1);
    return 1;
}

int pw_title_publication_open_portable(const PwTitlePublicationDescriptor *before,
    const PwTitlePublicationPlatform *platform, int mounted_title, PwTitleLaunch *resolved,
    PwTitlePublicationLease *lease, char *error, size_t error_size)
{
    char root[PW_TITLE_PUBLICATION_NATIVE_PATH], rechecked[PW_TITLE_PUBLICATION_NATIVE_PATH];
    char game[96], prefix[PW_TITLE_PUBLICATION_NATIVE_PATH];
    PwTitlePublicationDescriptor canonical_title;
    PwTitlePublicationLease verified;
    if (!before || !platform || !resolved || !lease ||
        pw_title_publication_descriptor_parse(before->bytes, before->length, before->launch.title_id,
                                               &canonical_title, error, error_size) != PW_OK)
        return failure(error, error_size, "invalid portable publication");
    PwTitleLaunch launch = canonical_title.launch;
    const int n = snprintf(game, sizeof(game), "/data/wine11/wine11-games/%u", (unsigned)launch.app_id);
    if (strncmp(launch.title_id, "FAKE78", 6) || n < 0 || (size_t)n >= sizeof(game) ||
        strcmp(game, launch.game_root) ||
        !find_portable_namespace(mounted_title, platform, launch.title_id, root, sizeof(root)))
        return failure(error, error_size, "portable title source could not be verified");
    PwTitlePublicationPlatform mapped = *platform;
    mapped.host_root = root;
    pw_title_publication_lease_init(&verified);
    const int result = pw_title_publication_open(&canonical_title, &mapped, &verified, error, error_size);
    if (result != PW_OK) return result;
    if (append_path(prefix, sizeof(prefix), canonical_title.launch.data_root, "library/prefixes/game") ||
        mapped_path(&mapped, canonical_title.launch.data_root, launch.data_root, sizeof(launch.data_root)) ||
        mapped_path(&mapped, canonical_title.launch.game_root, launch.game_root, sizeof(launch.game_root)) ||
        !portable_dos_path(&mapped, prefix, verified.profile.app.executable, sizeof(verified.profile.app.executable)) ||
        !portable_dos_path(&mapped, prefix, verified.profile.app.working_directory, sizeof(verified.profile.app.working_directory)) ||
        !find_portable_namespace(mounted_title, platform, launch.title_id, rechecked, sizeof(rechecked)) ||
        strcmp(root, rechecked)) {
        pw_title_publication_close(&verified);
        return failure(error, error_size, "portable launch paths are unavailable");
    }
    *resolved = launch;
    *lease = verified;
    return PW_OK;
}
