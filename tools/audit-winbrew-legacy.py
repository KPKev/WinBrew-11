#!/usr/bin/env python3
"""Report old WinBrew storage from a saved directory inventory.

This tool reads a local JSON snapshot only. Its report describes observed paths
and the checks needed to attribute them. It does not produce deletion commands.
"""
from pathlib import Path, PurePosixPath
import argparse
import json
import re


PUBLICATION_ROOTS = (
    "/data/homebrew",
    *(f"/mnt/ext{n}/homebrew" for n in range(2)),
    *(f"/mnt/usb{n}/homebrew" for n in range(8)),
)
APP_IDS = {"PPSA77380", "PPSA77381", "PPSA77382", "PPSA77383"}
DATA_ROOTS = {
    "/data/WinBrew/Users/Default": "personal documents, settings and recycle bin",
    "/data/wine11/wine11-games": "downloads, partial payloads and removal records",
    "/data/playden/games": "shared game catalog and Wine bottles",
    "/data/wine11/kits/playden-kit": "dedicated legacy Vapor runtime",
    "/data/wine11/self-update/PPSA77382": "legacy update staging and rollback",
    "/data/wine11/title-rule": "title rules still used by portable game launchers",
}
SAND_BOXES = tuple(f"/mnt/sandbox/{title}_000/download0" for title in sorted(APP_IDS))
APP_LOGS = {"wine11.log", "vapor-startup.log"}


def checked_path(path):
    if (not isinstance(path, str) or not path.startswith("/") or path.startswith("//")
            or "\\" in path or any(ord(ch) < 32 or ord(ch) == 127 for ch in path)
            or ".." in PurePosixPath(path).parts or PurePosixPath(path).as_posix() != path):
        raise ValueError("Inventory contains a noncanonical absolute path")
    return path


def observations(snapshot):
    rows = {}
    unknown = {}
    for directory, listing in snapshot["targets"].items():
        directory = checked_path(directory)
        if listing.get("error") or listing.get("ok") is False or not isinstance(listing.get("entries"), list):
            unknown[directory] = True
            continue
        children = {}
        for item in listing["entries"]:
            name = item.get("name")
            if (not isinstance(name, str) or not name or name in (".", "..") or "/" in name
                    or name in children or any(ord(ch) < 32 or ord(ch) == 127 for ch in name) or "\\" in name):
                raise ValueError("Invalid or duplicate basename in inventory")
            kind = item.get("type")
            pin = item.get("sha256")
            if pin is not None and (not isinstance(pin, str) or re.fullmatch(r"[a-f0-9]{64}", pin) is None):
                raise ValueError("Malformed file digest in inventory")
            children[name] = (kind, pin)
        rows[directory] = children
    return rows, unknown


def inspection_state(rows, path):
    parent, leaf = path.rsplit("/", 1)
    if parent not in rows:
        return "listed" if path in rows else "unknown"
    if leaf not in rows[parent]:
        return "conflicting observations" if path in rows else "not listed"
    mode, _ = rows[parent][leaf]
    if mode not in ("d", "-"):
        return "linked or unknown type"
    return "listed"


def copy_evidence(rows, source, destination):
    source = checked_path(source)
    destination = checked_path(destination)
    if (source == "/" or destination == "/" or source == destination or
            source.startswith(destination + "/") or destination.startswith(source + "/")):
        raise ValueError("Copy comparison requires two separate directories")

    verified = 0
    unresolved = []

    def report(path, reason):
        unresolved.append({"path": path, "reason": reason})

    def check_file(relative, digest):
        nonlocal verified
        if digest is None:
            report(relative, "source digest missing")
            return
        directory = destination
        *folders, name = relative.split("/")
        for folder in folders:
            if rows.get(directory, {}).get(folder, (None, None))[0] != "d":
                report(relative, "destination directory not verified")
                return
            directory += "/" + folder
        kind, actual = rows.get(directory, {}).get(name, (None, None))
        if kind != "-" or actual is None:
            report(relative, "destination regular file and digest not verified")
        elif actual != digest:
            report(relative, "digests differ")
        else:
            verified += 1

    for directory in (source, destination):
        parent, leaf = directory.rsplit("/", 1)
        if parent in rows and rows[parent].get(leaf, (None, None))[0] != "d":
            report(directory, "root is not a confirmed directory")
    if not unresolved:
        remaining = [""]
        if destination not in rows:
            report(".", "destination root listing missing")
        while remaining:
            relative = remaining.pop()
            current = source + "/" + relative if relative else source
            if current not in rows:
                report(relative or ".", "source directory listing missing")
                continue
            for name, (kind, digest) in sorted(rows[current].items()):
                child = relative + "/" + name if relative else name
                if kind == "d":
                    remaining.append(child)
                elif kind == "-":
                    check_file(child, digest)
                else:
                    report(child, "linked or unknown source entry")

    return {"source": source, "destination": destination, "matching_files": verified,
            "unresolved": unresolved}


def inventory_report(snapshot, active_root, candidate_eboot, copies=()):
    active_root = checked_path(active_root)
    if active_root not in {root + "/PPSA77382" for root in PUBLICATION_ROOTS}:
        raise ValueError("The active source must be the confirmed portable WinBrew install folder")
    if not isinstance(candidate_eboot, str) or re.fullmatch(r"[a-f0-9]{64}", candidate_eboot) is None:
        raise ValueError("The accepted executable digest must be a SHA-256 string")
    rows, unknown = observations(snapshot)
    report = []

    def add(path, category, checks):
        report.append({
            "path": path,
            "observation": inspection_state(rows, path),
            "category": category,
            "check": checks,
        })

    active_image = rows.get(active_root, {}).get("eboot.bin")
    if active_image == ("-", candidate_eboot):
        add(active_root, "active install", "Preserve this portable source and its userdata.")
    else:
        add(active_root, "active install",
            "Preserve the designated source. Its accepted executable digest was not confirmed by this snapshot.")
    for root in PUBLICATION_ROOTS:
        for title in sorted(rows.get(root, {})):
            path = root + "/" + title
            if path == active_root:
                continue
            if title in APP_IDS:
                image = rows.get(path, {}).get("eboot.bin")
                if image == ("-", candidate_eboot):
                    add(path, "portable package copy", "Compare registration and userdata before attributing this copy.")
                else:
                    add(path, "possible old app or test source",
                        "Match the full package and registration to a known build. Account for userdata before removal.")
            elif re.fullmatch(r"FAKE78[0-9]{3}", title):
                add(path, "unattributed game title",
                    "Match the exact source and native registration to WinBrew's recorded app and bottle.")
    for root, description in DATA_ROOTS.items():
        add(root, description, "Account for saves, installed state and other applications that use this path.")
    for name in sorted(rows.get("/data/playden/games", {})):
        if re.fullmatch(r"wine11-steam-[1-9][0-9]{0,9}(?:\.kept)?", name):
            add("/data/playden/games/" + name, "possible WinBrew game saves",
                "Match the exact install record and account for local saves before removal.")
    for sandbox in SAND_BOXES:
        add(sandbox, "private title data", "Identify the title and account for documents, queue and saved sessions.")
        for name in sorted(APP_LOGS & rows.get(sandbox, {}).keys()):
            add(sandbox + "/" + name, "observed WinBrew log",
                "Verify it belongs to the retired build rather than a current session.")
    missing = sorted((set(PUBLICATION_ROOTS) | set(DATA_ROOTS) | set(SAND_BOXES)) - rows.keys())
    return {"paths": report, "unlisted_roots": missing, "failed_listings": sorted(unknown),
            "copy_evidence": [copy_evidence(rows, *pair) for pair in copies]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("--active-root", required=True)
    parser.add_argument("--candidate-eboot", required=True)
    parser.add_argument("--compare-copy", nargs=2, action="append", default=[],
                        metavar=("SOURCE", "DESTINATION"),
                        help="Compare recorded relative paths and digests in a selected legacy tree and its copy")
    args = parser.parse_args()
    print(json.dumps(inventory_report(json.loads(args.snapshot.read_bytes()), args.active_root,
                                      args.candidate_eboot, args.compare_copy), indent=2))


if __name__ == "__main__":
    main()
