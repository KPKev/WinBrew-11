/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include "../src/owner_admission/native/pw_title_publication_portable.inc"

#define main upstream_publication_main
#include "../src/owner_admission/tests/test_pw_title_publication_native.inc"
#undef main

static void portable_launch_contract(void)
{
    static const char title_name[] = "FAKE78001";
    static const char install[] = "/data/homebrew/PPSA77382";
    static const char moved_install[] = "/mnt/ext0/homebrew/PPSA77382";
    static const char state[] = "/userdata/app-state/wine11-steam";
    Fixture f; int calls = 0; fixture_init(&f, &calls);
    strcpy(f.game_root, "/data/wine11/wine11-games/220");
    directory(&f, f.game_root, 0755);
    replace_once(f.descriptor, sizeof(f.descriptor), "\"schema_version\":1", "\"schema_version\":2");
    replace_once(f.descriptor, sizeof(f.descriptor), "}\n",
                 ",\"game_root\":\"/data/wine11/wine11-games/220\"}\n");
    replace_once(f.profile, sizeof(f.profile), "Z:\\data\\homebrew\\FAKE78001\\games\\220",
                 "Z:\\data\\wine11\\wine11-games\\220");
    replace_once(f.profile, sizeof(f.profile), "Z:\\data\\homebrew\\FAKE78001\\games\\220",
                 "Z:\\data\\wine11\\wine11-games\\220");
    fixture_refresh(&f);
    CHECK(pw_title_publication_descriptor_parse((const uint8_t *)f.descriptor, strlen(f.descriptor),
                                                 title_name, &f.before, NULL, 0) == PW_OK);
    char original[1200], moved[1200], pending[1200], output[1200], nspace[1200], mount[1200];
    path(pending, sizeof(pending), &f, "/pending");
    path(original, sizeof(original), &f, "/data");
    CHECK(rename(original, pending) == 0);
    CHECK(snprintf(nspace, sizeof(nspace), "%s%s", install, state) > 0);
    directory(&f, nspace, 0700);
    CHECK(snprintf(output, sizeof(output), "%s%s/data", f.root, nspace) > 0);
    CHECK(rename(pending, output) == 0);
    CHECK(snprintf(mount, sizeof(mount), "%s%s/data/homebrew/%s", f.root, nspace, title_name) > 0);
    int anchor = open(mount, O_RDONLY | O_DIRECTORY);
    int wrong_anchor = open(f.root, O_RDONLY | O_DIRECTORY);
    CHECK(anchor >= 0 && wrong_anchor >= 0);

    PwTitlePublicationLease lease; pw_title_publication_lease_init(&lease);
    PwTitleLaunch resolved;
    CHECK(pw_title_publication_open_portable(&f.before, &f.platform, wrong_anchor, &resolved, &lease, NULL, 0) != 0);
    CHECK(lease.lock_fd == -1 && calls == 0);
    CHECK(pw_title_publication_open_portable(&f.before, &f.platform, anchor, &resolved, &lease, NULL, 0) == 0);
    CHECK(strstr(resolved.data_root, "/PPSA77382/userdata/app-state/wine11-steam/data/playden/games/install-220"));
    CHECK(strstr(resolved.game_root, "/PPSA77382/userdata/app-state/wine11-steam/data/wine11/wine11-games/220"));
    CHECK(strstr(lease.profile.app.executable, "\\wine11-games\\220\\hl2.exe"));
    char personal[1200] = "unchanged";
    CHECK(!pw_title_publication_personal_profile(&f.platform, anchor, title_name, personal, sizeof(personal)));
    CHECK(strcmp(personal, "unchanged") == 0);
    directory(&f, "/data/homebrew/PPSA77382/userdata/app-state/Users/Default/Documents", 0700);
    directory(&f, "/data/homebrew/PPSA77382/userdata/app-state/Users/Default/Desktop", 0700);
    static const char marker[] = "WINBREW_USER_PROFILE_V2\nuserdata/app-state/Users/Default\n";
    write_file(&f, "/data/homebrew/PPSA77382/userdata/app-state/Users/Default/.winbrew-profile-v2",
               marker, sizeof(marker) - 1, 0600);
    CHECK(pw_title_publication_personal_profile(&f.platform, anchor, title_name, personal, sizeof(personal)));
    CHECK(strstr(personal, "/data/homebrew/PPSA77382/userdata/app-state/Users/Default"));
    pw_title_publication_close(&lease);

    directory(&f, "/mnt/ext0/homebrew", 0755);
    path(original, sizeof(original), &f, install);
    path(moved, sizeof(moved), &f, moved_install);
    CHECK(rename(original, moved) == 0);
    CHECK(symlink(moved, original) == 0);
    CHECK(pw_title_publication_open_portable(&f.before, &f.platform, anchor, &resolved, &lease, NULL, 0) == 0);
    CHECK(strstr(resolved.data_root, "/mnt/ext0/homebrew/PPSA77382/userdata/app-state/wine11-steam/"));
    CHECK(strstr(lease.profile.app.working_directory, "\\mnt\\ext0\\homebrew\\PPSA77382\\"));
    CHECK(pw_title_publication_personal_profile(&f.platform, anchor, title_name, personal, sizeof(personal)));
    CHECK(strstr(personal, "/mnt/ext0/homebrew/PPSA77382/userdata/app-state/Users/Default"));
    pw_title_publication_close(&lease);

    CHECK(rename(moved, pending) == 0 && symlink(pending, moved) == 0);
    CHECK(pw_title_publication_open_portable(&f.before, &f.platform, anchor, &resolved, &lease, NULL, 0) != 0);
    CHECK(!pw_title_publication_personal_profile(&f.platform, anchor, title_name, personal, sizeof(personal)));
    CHECK(lease.lock_fd == -1 && calls == 2);
    CHECK(close(anchor) == 0 && close(wrong_anchor) == 0);
    fixture_destroy(&f);
}

int main(void)
{
    portable_launch_contract();
    puts("PASS: portable publication admission and relocated launch paths");
    return 0;
}
