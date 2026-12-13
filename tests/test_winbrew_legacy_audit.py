import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location(
    "audit", Path(__file__).resolve().parents[1] / "tools/audit-winbrew-legacy.py")
audit = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audit)

ACTIVE = "/mnt/ext0/homebrew/PPSA77382"
EB_SHA = "e" * 64


def listing(*entries):
    return {"ok": True, "entries": list(entries)}


def item(name, kind="d", sha=None):
    return {"name": name, "type": kind, "sha256": sha}


class LegacyAudit(unittest.TestCase):
    def test_protects_moved_build_and_distinguishes_shared_data(self):
        snapshot = {"targets": {
            "/data/homebrew": listing(item("PPSA77381"), item("PPSA77382"), item("FAKE78003"),
                                      item("FAKE78101", "l"), item("PPSA99999")),
            "/data/homebrew/PPSA77382": listing(item("eboot.bin", "-", EB_SHA)),
            "/mnt/ext0/homebrew": listing(item("PPSA77382")),
            ACTIVE: listing(item("eboot.bin", "-", EB_SHA), item("userdata")),
            "/data/playden/games": listing(item("steam-220"), item("wine11-steam-730.kept")),
            "/data/WinBrew/Users": {"ok": False, "error": "unreadable"},
            "/data/wine11": listing(item("kits"), item("title-rule")),
        }}
        report = audit.inventory_report(snapshot, ACTIVE, EB_SHA)
        rows = {row["path"]: row for row in report["paths"]}
        self.assertEqual(rows[ACTIVE]["category"], "active install")
        self.assertEqual(rows["/data/homebrew/PPSA77382"]["category"], "portable package copy")
        self.assertEqual(rows["/data/homebrew/PPSA77381"]["category"], "possible old app or test source")
        self.assertEqual(rows["/data/homebrew/FAKE78003"]["category"], "unattributed game title")
        self.assertEqual(rows["/data/homebrew/FAKE78101"]["observation"], "linked or unknown type")
        self.assertEqual(rows["/data/wine11/wine11-games"]["observation"], "not listed")
        self.assertEqual(rows["/data/WinBrew/Users/Default"]["observation"], "unknown")
        self.assertEqual(rows["/data/playden/games/wine11-steam-730.kept"]["category"], "possible WinBrew game saves")
        self.assertNotIn("/data/playden/games/steam-220", rows)
        self.assertNotIn("/data/homebrew/PPSA99999", rows)
        self.assertIn("/data/WinBrew/Users", report["failed_listings"])
        self.assertIn("/mnt/ext1/homebrew", report["unlisted_roots"])

    def test_protects_designated_source_when_digest_is_unknown(self):
        report = audit.inventory_report({"targets": {ACTIVE: listing(item("eboot.bin", "-"))}}, ACTIVE, EB_SHA)
        self.assertEqual(report["paths"][0]["category"], "active install")
        self.assertIn("was not confirmed", report["paths"][0]["check"])

    def test_same_directory_present_and_missing_is_a_conflict(self):
        path = "/data/wine11/wine11-games"
        report = audit.inventory_report(
            {"targets": {"/data/wine11": listing(), path: listing(item("730"))}}, ACTIVE, EB_SHA)
        row = next(row for row in report["paths"] if row["path"] == path)
        self.assertEqual(row["observation"], "conflicting observations")

    def test_rejects_malformed_paths_and_ambiguous_listings(self):
        for snapshot in (
            {"targets": {"/data/homebrew/../WinBrew": listing()}},
            {"targets": {"/data/homebrew": listing(item("dup"), item("dup"))}},
            {"targets": {"/data/homebrew": listing(item("../playden"))}},
        ):
            with self.assertRaises(ValueError):
                audit.inventory_report(snapshot, ACTIVE, EB_SHA)
        with self.assertRaises(ValueError):
            audit.inventory_report({"targets": {}}, "/var/somewhere/PPSA77382", EB_SHA)

    def test_compares_save_copies_at_the_same_relative_paths(self):
        source = "/data/WinBrew/Users/Default"
        destination = ACTIVE + "/userdata/app-state/Users/Default"
        rows = {"targets": {
            source: listing(item("Documents"), item("unreadable"), item("linked", "l")),
            source + "/Documents": listing(item("same.blend", "-", EB_SHA),
                                            item("changed.blend", "-", EB_SHA),
                                            item("unknown.blend", "-"),
                                            item("only-old.blend", "-", EB_SHA)),
            destination: listing(item("Documents")),
            destination + "/Documents": listing(item("same.blend", "-", EB_SHA),
                                                 item("changed.blend", "-", "a" * 64),
                                                 item("unknown.blend", "-", EB_SHA),
                                                 item("another-copy.blend", "-", EB_SHA)),
        }}
        comparison, = audit.inventory_report(rows, ACTIVE, EB_SHA, [(source, destination)])["copy_evidence"]
        self.assertEqual(comparison["matching_files"], 1)
        unresolved = {item["path"]: item["reason"] for item in comparison["unresolved"]}
        self.assertEqual(unresolved["Documents/changed.blend"], "digests differ")
        self.assertEqual(unresolved["Documents/only-old.blend"], "destination regular file and digest not verified")
        self.assertEqual(unresolved["Documents/unknown.blend"], "source digest missing")
        self.assertEqual(unresolved["linked"], "linked or unknown source entry")
        self.assertEqual(unresolved["unreadable"], "source directory listing missing")

    def test_linked_destination_does_not_count_as_a_verified_copy(self):
        source = "/data/WinBrew/Users/Default"
        destination = "/backup/profile"
        rows = {"targets": {
            source: listing(item("Documents")),
            source + "/Documents": listing(item("scene.blend", "-", EB_SHA)),
            destination: listing(item("Documents", "l")),
            destination + "/Documents": listing(item("scene.blend", "-", EB_SHA)),
        }}
        comparison, = audit.inventory_report(rows, ACTIVE, EB_SHA, [(source, destination)])["copy_evidence"]
        self.assertEqual(comparison["matching_files"], 0)
        self.assertEqual(comparison["unresolved"], [
            {"path": "Documents/scene.blend", "reason": "destination directory not verified"},
        ])
        with self.assertRaises(ValueError):
            audit.inventory_report(rows, ACTIVE, EB_SHA, [(source, source + "/backup")])


if __name__ == "__main__":
    unittest.main()
