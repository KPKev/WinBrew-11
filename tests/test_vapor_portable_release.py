"""A portable update must bind one app archive to its bundled kit and review."""

import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest
import zipfile


TOOL = Path(__file__).resolve().parents[1] / "tools/prepare-vapor-portable-release.py"
spec = importlib.util.spec_from_file_location("portable_release", TOOL)
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)
SOURCE = "7be4f0725155d6601e41ff060b9d15b289bd1ac1"


def sha(body):
    return hashlib.sha256(body).hexdigest()


def entry(archive, name, body, mode=0o644):
    info = zipfile.ZipInfo(name)
    info.create_system = 3
    info.external_attr = (0o100000 | mode) << 16
    archive.writestr(info, body)


class PortableReleaseTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.archive = self.root / "WinBrew-11-v1.19.0.zip"

    def make_archive(self, *, extra=None, title="PPSA77382", kit_bytes=b"kit bytes", kit_hash=None):
        kit_manifest = {
            "kit_id": "playden-kit",
            "runtime": {"artifact_revision": "sample-kit-0.42"},
            "files": [{
                "path": "runtime/wine.bin", "size": len(kit_bytes),
                "sha256": kit_hash or sha(kit_bytes), "mode": "0755",
            }],
        }
        with zipfile.ZipFile(self.archive, "w") as archive:
            entry(archive, "PPSA77382/eboot.bin", b"synthetic executable", 0o755)
            entry(archive, "PPSA77382/sce_sys/param.json",
                  json.dumps({"titleId": title, "contentVersion": "01.019.000"}).encode())
            entry(archive, "PPSA77382/playden-version", b"1.19.0\n")
            entry(archive, "PPSA77382/runtime/base-kit/runtime/wine.bin", kit_bytes, 0o755)
            entry(archive, "PPSA77382/runtime/base-kit/manifest.json", json.dumps(kit_manifest).encode())
            for name, body in extra or []:
                entry(archive, name, body)

    def prepare(self, output="candidate", qualification=None):
        return release.prepare(self.archive, self.root / output, "1.19.0", "1.18.0",
                               "0.13.0", SOURCE, qualification)

    def test_one_folder_candidate_is_not_installable(self):
        self.make_archive()
        self.assertFalse(self.prepare())
        manifest = json.loads((self.root / "candidate/vapor-portable-update.json").read_text())
        self.assertEqual(manifest["app"]["asset"], manifest["kit"]["asset"])
        self.assertEqual(manifest["kit"]["prefix"], "PPSA77382/runtime/base-kit/")
        self.assertEqual(manifest["vapor_backend"]["qualification"], "candidate-not-console-tested")
        self.assertEqual(manifest["kit"]["manifest_sha256"],
                         release.inspect_archive(self.archive)["kit_manifest_sha256"])
        hashes = json.loads((self.root / "candidate/package-hashes.json").read_text())
        self.assertEqual(hashes[self.archive.name]["sha256"], release.digest(self.archive))

    def test_only_exact_reviewed_bytes_can_be_qualified(self):
        self.make_archive()
        inspected = release.inspect_archive(self.archive)
        receipt = {
            "schema": 1, "archive_sha256": release.digest(self.archive),
            "eboot_sha256": inspected["eboot_sha256"],
            "kit_manifest_sha256": inspected["kit_manifest_sha256"],
            "app_version": "1.19.0", "backend_version": "0.13.0",
            "source_revision": SOURCE, "firmware": "13.60",
            "startup_verified": True, "update_flow_verified": True,
        }
        path = self.root / "receipt.json"
        path.write_text(json.dumps(receipt))
        self.assertTrue(self.prepare("reviewed", path))
        manifest = json.loads((self.root / "reviewed/vapor-portable-update.json").read_text())
        self.assertEqual(manifest["vapor_backend"]["qualification"], "ps5-13.60-reviewed")
        receipt["archive_sha256"] = "0" * 64
        path.write_text(json.dumps(receipt))
        with self.assertRaisesRegex(ValueError, "exact archive"):
            self.prepare("mismatched", path)
        self.assertFalse((self.root / "mismatched").exists())

    def test_refuses_user_state_and_wrong_kit(self):
        for name, extras, title, kit_hash in (
            ("state", [("PPSA77382/userdata/steam/session", b"private")], "PPSA77382", None),
            ("outside", [("another-folder/file", b"other")], "PPSA77382", None),
            ("title", [], "FAKE78000", None),
            ("kit", [], "PPSA77382", "0" * 64),
        ):
            with self.subTest(name=name):
                self.make_archive(extra=extras, title=title, kit_hash=kit_hash)
                with self.assertRaises(ValueError):
                    self.prepare(name)
                self.assertFalse((self.root / name).exists())

    def test_refuses_nonregular_zip_members(self):
        self.make_archive()
        link = zipfile.ZipInfo("PPSA77382/runtime/shortcut")
        link.create_system = 3
        link.external_attr = 0o120777 << 16
        with zipfile.ZipFile(self.archive, "a") as archive:
            archive.writestr(link, "outside")
        with self.assertRaisesRegex(ValueError, "nonregular"):
            self.prepare("link")
        self.assertFalse((self.root / "link").exists())


if __name__ == "__main__":
    unittest.main()
