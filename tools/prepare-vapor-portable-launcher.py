#!/usr/bin/env python3
"""Prepare the portable Vapor launcher on the pinned Playden 0.28 shell source."""
import argparse
import hashlib
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
INPUTS = {
    "wine64_main.c": "1a054a3a935bbddf987a94bd37dc1a2cdff95506466317bdd580a33f3800e74b",
    "pw_title_publication_native.c": "9604163328f21991fbe8db29d704f08dd19f2608b1a9605cc77d2def5fef0855",
    "pw_title_publication_native.h": "6faff647dc780314745591f8614f71c66cc50cdac9364eddd55fe2c75dd7bcc4",
}


def replace(text, before, after):
    if text.count(before) != 1:
        raise ValueError(f"Unexpected launcher source around {before[:90]}")
    return text.replace(before, after)


def prepare(source, output, blender=False):
    files = {}
    for name, sha in INPUTS.items():
        content = (source / "native" / name).read_bytes()
        if hashlib.sha256(content).hexdigest() != sha:
            raise ValueError(f"Launcher source {name} differs from the pinned input")
        files[name] = content.decode("utf-8")
    recipe = ROOT / "src/owner_admission/native"
    extension = (recipe / "pw_title_publication_portable.inc").read_text()
    # Use the 0.28 reader in its own translation unit so that its schema,
    # digest and game-root verification are the ones used by Vapor's kit.
    portable = extension[extension.index("static int find_portable_namespace"):]
    publication = files["pw_title_publication_native.c"] + "\n" + portable
    main = files["wine64_main.c"]
    main = replace(main, '#include "pw_title_publication_native.h"',
                   '#include "pw_title_publication_portable.h"')
    main = replace(main, "static PwTitlePublicationDescriptor title_descriptor;",
                   "static PwTitlePublicationDescriptor title_descriptor;\nstatic int portable_title_mount = -1;")
    main = replace(main, "    title_launch = title_descriptor.launch;\n    return 1;",
                   """    portable_title_mount = open("/app0", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (portable_title_mount < 0) {
        snprintf(error, error_size, "cannot anchor the mounted game title");
        return -1;
    }
    title_launch = title_descriptor.launch;
    return 1;""")
    start = main.index("/* Admission found no drive with this USB game")
    end = main.index("/* Complete the one-shot helper exchange", start)
    main = main[:start] + main[end:]
    main = replace(main, '''    if (status != 0) return -1;
    if (per_game_mode) {
        /* Open the session report as soon as the private library is reachable,
         * before publication admission, so a refused start leaves its reason
         * (buffered earlier records are flushed into it as well). */
        if (snprintf(per_game_library_root, sizeof(per_game_library_root), "%s/library",
                     title_launch.data_root) >= (int)sizeof(per_game_library_root))
            return -1;
        diagnostics_opened = pw_diagnostics_open(per_game_library_root, PW_BUILD_ID,
                                                 title_launch.default_profile_id, 0) == 0;''',
        '''    if (status != 0) {
        if (portable_title_mount >= 0) close(portable_title_mount);
        portable_title_mount = -1;
        return -1;
    }
    if (per_game_mode) {''')
    main = replace(main, """        if (previous_mask < 0) return -1;
        const PwTitlePublicationPlatform platform = {""",
        """        if (previous_mask < 0) {
            close(portable_title_mount);
            portable_title_mount = -1;
            return -1;
        }
        const PwTitlePublicationPlatform platform = {""")
    start = main.index("        status = pw_title_publication_open(&title_descriptor, &platform,")
    end = main.index("        library_root = per_game_library_root;", start)
    main = main[:start] + '''        status = pw_title_publication_open_portable(&title_descriptor, &platform, portable_title_mount,
                &title_launch, &title_publication, session_error, sizeof(session_error));
        close(portable_title_mount);
        portable_title_mount = -1;
        if (status != PW_OK) {
            PS5LOG_LOG("PW_WINE64 portable publication refused reason=%s", session_error);
            return -1;
        }
        if (snprintf(per_game_library_root, sizeof(per_game_library_root), "%s/library",
                     title_launch.data_root) >= (int)sizeof(per_game_library_root))
            return -1;
        diagnostics_opened = pw_diagnostics_open(per_game_library_root, PW_BUILD_ID,
                                                 title_launch.default_profile_id, 0) == 0;
''' + main[end:]
    blender_sources = {}
    if blender:
        blender_dir = ROOT / "runtime-patches/blender/launcher"
        blender_sources = {
            name: (blender_dir / name).read_text()
            for name in ("pw_blender_compat.c", "pw_blender_compat.h", "pw_blender_startup.h")
        }
        blender_sources["pw_blender_compat.inc"] = blender_sources.pop("pw_blender_compat.c")
        main = replace(main, '#include "pw_title_publication_portable.h"',
                       '#include "pw_title_publication_portable.h"\n#include "pw_blender_compat.inc"')
        main = replace(main, "static int portable_title_mount = -1;",
                       "static int portable_title_mount = -1;\nstatic char blender_profile[PW_TITLE_PUBLICATION_NATIVE_PATH];")
        main = replace(main, """                &title_launch, &title_publication, session_error, sizeof(session_error));
        close(portable_title_mount);""",
                       """                &title_launch, &title_publication, session_error, sizeof(session_error));
        if (status == PW_OK && title_launch.app_id == 365670 &&
            !pw_title_publication_personal_profile(&platform, portable_title_mount, title_launch.title_id,
                                                   blender_profile, sizeof(blender_profile))) {
            pw_title_publication_close(&title_publication);
            snprintf(session_error, sizeof(session_error), "portable Blender profile is inaccessible");
            status = PW_TITLE_PUBLICATION_ADMISSION_INVALID;
        }
        close(portable_title_mount);""")
        main = replace(main, '        else if (words) PS5LOG_LOG("PW_WINE64 arguments words=%d line=%s", words, arguments);',
                       '''        else if (words) PS5LOG_LOG("PW_WINE64 arguments words=%d line=%s", words, arguments);
        if (per_game_mode && pw_blender_target(title_launch.app_id, launch.executable)) {
            if (!blender_profile[0] || words < 0) return -1;
            static char startup[sizeof(pw_blender_startup) + sizeof(blender_profile) + 64];
            /* The publication guard derives this path solely from supported
             * mount names and the fixed WinBrew profile suffix. */
            const int startup_size = snprintf(startup, sizeof(startup),
                "WINBREW_PORTABLE_PROFILE='%s';%s", blender_profile, pw_blender_startup);
            if (startup_size < 0 || (size_t)startup_size >= sizeof(startup)) return -1;
            const size_t capacity = PW_WINE_START_MAX_ARGS + 1;
            const int backend_args = pw_blender_default_backend(wine_argv, config.argc, capacity);
            if (backend_args < 0) return -1;
            const int inline_args = pw_blender_inline_editors_expression(wine_argv, backend_args, capacity, startup);
            if (inline_args < 0) return -1;
            config.argc = inline_args;
        }''')
    if output.exists():
        raise FileExistsError("Choose a new launcher overlay output directory")
    native = output / "native"
    native.mkdir(parents=True)
    files = {"wine64_main.c": main, "pw_title_publication_native.c": publication,
             "pw_title_publication_portable.h": (recipe / "pw_title_publication_portable.h").read_text(),
             **blender_sources}
    for name, text in files.items():
        (native / name).write_text(text, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--source", required=True, type=Path)
    cli.add_argument("--output", required=True, type=Path)
    cli.add_argument("--blender", action="store_true")
    args = cli.parse_args()
    prepare(args.source.resolve(), args.output.resolve(), args.blender)
