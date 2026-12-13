#!/usr/bin/env python3
"""Check a prebuilt one-folder WinBrew ZIP and write Vapor update metadata.

This tool neither builds nor copies the application. Without a reviewed receipt
for the exact archive, its manifest remains an un-installable candidate.
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import stat
import zipfile


ROOT = "PPSA77382/"
KIT = ROOT + "runtime/base-kit/"
KEPT = {"userdata", "logs", "playden-data", "dev", "games", "playden-hui-comparison"}
VERSION = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+$")
REVISION = re.compile(r"^[0-9a-f]{40}$")
ASSET = re.compile(r"^[A-Za-z0-9_-][A-Za-z0-9._-]*\.zip$")


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def version(text):
    if not VERSION.fullmatch(text):
        raise ValueError("Expected a stable major.minor.patch version")
    return tuple(map(int, text.split(".")))


def zip_name(name):
    if not name.startswith(ROOT) or "\\" in name or "\0" in name or len(name) > 4096 or name.endswith("//"):
        raise ValueError("Archive entry is outside the WinBrew folder")
    relative = name[len(ROOT):].rstrip("/")
    if not relative and name == ROOT:
        return ""
    if not relative or any(part in {"", ".", ".."} for part in relative.split("/")):
        raise ValueError("Archive has an unsafe entry name")
    if relative.split("/", 1)[0].casefold() in KEPT:
        raise ValueError("An update must not contain preserved user state")
    return relative


def inspect_archive(path):
    entries = {}
    seen = set()
    total = 0
    with zipfile.ZipFile(path) as archive:
        for info in archive.infolist():
            relative = zip_name(info.filename)
            if not relative:
                if info.is_dir():
                    continue
                raise ValueError("Archive root must be a directory")
            folded = relative.casefold()
            if folded in seen:
                raise ValueError("Duplicate archive entry")
            seen.add(folded)
            total += info.file_size
            if total > 32 * (1 << 30) or len(seen) > 50000:
                raise ValueError("Archive exceeds the update limits")
            mode = info.external_attr >> 16 if info.create_system == 3 else 0
            kind = stat.S_IFMT(mode)
            if mode & 0o7000:
                raise ValueError("Archive contains a privileged file mode")
            if info.is_dir():
                if kind not in (0, stat.S_IFDIR):
                    raise ValueError("Archive directory has a different file type")
                continue
            if kind not in (0, stat.S_IFREG):
                raise ValueError("Archive contains a nonregular file")
            h = hashlib.sha256()
            with archive.open(info) as stream:
                for chunk in iter(lambda: stream.read(1 << 20), b""):
                    h.update(chunk)
            entries[relative] = (info.file_size, h.hexdigest(), mode & 0o777)
        for required in ("eboot.bin", "sce_sys/param.json", "runtime/base-kit/manifest.json"):
            if required not in entries:
                raise ValueError("Portable archive is missing " + required)
        if entries["sce_sys/param.json"][0] > 64 << 10 or entries["runtime/base-kit/manifest.json"][0] > 8 << 20:
            raise ValueError("Portable archive metadata is too large")
        if not entries["eboot.bin"][2] & 0o111:
            raise ValueError("WinBrew executable has no executable mode")
        param = json.loads(archive.read(ROOT + "sce_sys/param.json"))
        kit = json.loads(archive.read(KIT + "manifest.json"))
        full = archive.read(ROOT + "playden-version").decode().strip() if "playden-version" in entries else None
    if not isinstance(param, dict) or param.get("titleId") != ROOT.rstrip("/"):
        raise ValueError("Wrong WinBrew title")
    if not isinstance(kit, dict) or kit.get("kit_id") != "playden-kit" or not isinstance(kit.get("runtime"), dict):
        raise ValueError("Wrong Playden kit")
    revision = kit["runtime"].get("artifact_revision")
    if not isinstance(revision, str) or not revision or "/" in revision or "\\" in revision:
        raise ValueError("Playden kit has no safe revision")
    expected = {}
    files = kit.get("files")
    if not isinstance(files, list):
        raise ValueError("Playden kit has an invalid file list")
    for item in files:
        if not isinstance(item, dict):
            raise ValueError("Playden kit has an invalid file record")
        name = item.get("path")
        if not isinstance(name, str):
            raise ValueError("Playden kit has an invalid file list")
        relative = zip_name(KIT + name)
        if not relative.startswith("runtime/base-kit/") or relative == "runtime/base-kit/manifest.json":
            raise ValueError("Playden kit has an unsafe file path")
        if relative in expected:
            raise ValueError("Duplicate Playden kit file")
        try:
            size = item["size"]
            checksum = item["sha256"]
            file_mode = int(item["mode"], 8)
        except (KeyError, TypeError, ValueError) as exc:
            raise ValueError("Playden kit has an invalid file record") from exc
        if type(size) is not int or size < 0 or not isinstance(checksum, str) or not re.fullmatch(r"[0-9a-f]{64}", checksum) or file_mode & ~0o777:
            raise ValueError("Playden kit has an invalid file record")
        expected[relative] = (size, checksum, file_mode)
    actual = {name: data for name, data in entries.items()
              if name.startswith("runtime/base-kit/") and name != "runtime/base-kit/manifest.json"}
    if not expected or actual != expected:
        raise ValueError("Bundled Playden kit differs from its manifest")
    return {
        "content_version": param.get("contentVersion"),
        "full_version": full,
        "kit_revision": revision,
        "kit_manifest_sha256": entries["runtime/base-kit/manifest.json"][1],
        "eboot_sha256": entries["eboot.bin"][1],
    }


def prepare(archive, output, app_version, min_from, backend_version, source_revision, qualification=None):
    if not ASSET.fullmatch(archive.name):
        raise ValueError("Archive name is not a safe release asset")
    app_tuple = version(app_version)
    if version(min_from) > app_tuple:
        raise ValueError("Minimum source version exceeds the update version")
    version(backend_version)
    if not REVISION.fullmatch(source_revision):
        raise ValueError("Playden source revision must be a full commit hash")
    inspected = inspect_archive(archive)
    if not isinstance(inspected["content_version"], str) or version(inspected["content_version"]) != app_tuple:
        raise ValueError("Archive title version differs from the release")
    if inspected["full_version"] is not None and inspected["full_version"] != app_version:
        raise ValueError("Archive full version differs from the release")
    archive_sha = digest(archive)
    qualified = False
    if qualification:
        receipt = json.loads(qualification.read_text())
        required = {
            "schema": 1, "archive_sha256": archive_sha,
            "eboot_sha256": inspected["eboot_sha256"],
            "kit_manifest_sha256": inspected["kit_manifest_sha256"],
            "app_version": app_version, "backend_version": backend_version,
            "source_revision": source_revision, "firmware": "13.60",
            "startup_verified": True, "update_flow_verified": True,
        }
        if any(receipt.get(key) != value for key, value in required.items()):
            raise ValueError("Qualification does not cover these exact archive and backend bytes")
        if type(receipt.get("startup_verified")) is not bool or type(receipt.get("update_flow_verified")) is not bool:
            raise ValueError("Qualification needs explicit review results")
        qualified = True
    manifest = {
        "format": 1,
        "app": {"version": app_version, "title_id": "PPSA77382", "min_from": min_from,
                "asset": archive.name, "prefix": ROOT},
        "kit": {"kit_id": "playden-kit", "revision": inspected["kit_revision"],
                "manifest_sha256": inspected["kit_manifest_sha256"],
                "asset": archive.name, "prefix": KIT},
        "notes": "WinBrew and its Playden runtime update together inside the WinBrew folder.",
        "vapor_backend": {"schema": 1, "frontend_abi": 1, "source_revision": source_revision,
                          "upstream_version": backend_version,
                          "runtime_revision": inspected["kit_revision"],
                          "package_kind": "portable-winbrew",
                          "qualification": "ps5-13.60-reviewed" if qualified else "candidate-not-console-tested"},
    }
    output.mkdir(parents=True, exist_ok=False)
    manifest_path = output / "vapor-portable-update.json"
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    hashes = {archive.name: {"sha256": archive_sha, "bytes": archive.stat().st_size},
              manifest_path.name: {"sha256": digest(manifest_path), "bytes": manifest_path.stat().st_size}}
    (output / "package-hashes.json").write_text(json.dumps(hashes, indent=2) + "\n", encoding="utf-8")
    return qualified


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--version", required=True)
    parser.add_argument("--min-from", required=True)
    parser.add_argument("--backend-version", required=True)
    parser.add_argument("--source-revision", required=True)
    parser.add_argument("--qualification", type=Path)
    args = parser.parse_args()
    try:
        qualified = prepare(args.archive, args.output, args.version, args.min_from,
                            args.backend_version, args.source_revision, args.qualification)
    except (ValueError, OSError, UnicodeError, zipfile.BadZipFile) as exc:
        parser.exit(1, f"Portable release refused: {exc}\n")
    print("Qualified portable release metadata" if qualified else "Non-installable portable candidate metadata",
          args.output)


if __name__ == "__main__":
    main()
