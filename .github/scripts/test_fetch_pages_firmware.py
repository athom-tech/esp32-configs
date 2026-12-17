"""Offline regression tests for firmware URLs used by deployed devices."""

import json
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

import fetch_pages_firmware as pages


class FirmwarePathsTest(unittest.TestCase):
    def setUp(self):
        temporary = TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.base = "athom-ld2412-sensor"
        self.variants = [self.base, self.base + "-scd40", self.base + "-sht40"]
        self.other = "athom-scd40-sensor"
        devices, builds = [], []
        self.assets = {}
        for target in [*self.variants, self.other]:
            name = target + ".manifest.json"
            stem = f"{target}-{self.base if target in self.variants else target}-esp32c6"
            ota, factory = stem + ".ota.bin", stem + ".factory.bin"
            build = {"ota": {"path": ota}, "parts": [{"path": factory}]}
            builds.append(build)
            devices.append({"manifest": "firmware/" + name})
            self.assets[name] = pages.json_bytes({"builds": [build]})
            self.assets[ota] = ota.encode()
            self.assets[factory] = factory.encode()
        self.assets["devices.json"] = pages.json_bytes({"devices": devices})
        self.assets[pages.GENERIC_MANIFEST] = pages.json_bytes({"builds": builds})

    def publish(self, version, *, latest):
        release = {
            "tag_name": "esphome-" + version,
            "assets": [
                {"name": name, "size": len(data), "state": "uploaded",
                 "browser_download_url": f"https://example.org/{version}/{name}"}
                for name, data in self.assets.items()
            ],
        }

        def download(asset, target):
            target.write_bytes(self.assets[asset["name"]])

        with TemporaryDirectory() as scratch, ThreadPoolExecutor() as pool, patch.object(pages, "download", download):
            files = pages.prepare_release(release, Path(scratch), pool, latest=latest)
            pages.write_release(files, self.root, pool)
        return files.size

    def test_variant_switching(self):
        size = self.publish("2.0", latest=True)
        size += self.publish("1.0", latest=False)
        self.assertEqual(size, sum(p.stat().st_size for p in self.root.rglob("*") if p.is_file()))
        for target in self.variants:
            with self.subTest(target=target):
                name = target + ".manifest.json"
                ota = f"{target}-{self.base}-esp32c6.ota.bin"
                build = json.loads((self.root / name).read_bytes())["builds"][0]
                self.assertEqual(build["ota"]["path"], ota)
                self.assertEqual((self.root / ota).read_bytes(), self.assets[ota])
                self.assertEqual((self.root / "2.0" / ota).read_bytes(), self.assets[ota])
                self.assertEqual((self.root / "2.0" / name).read_bytes(), self.assets[name])
                old = json.loads((self.root / "1.0" / name).read_bytes())["builds"][0]
                self.assertEqual(old["ota"]["path"], "https://example.org/1.0/" + ota)
                self.assertFalse((self.root / "1.0" / ota).exists())

    def test_only_variant_ota_files_are_copied(self):
        self.publish("2.0", latest=True)
        self.assertEqual(len(list(self.root.glob("*.bin"))), len(self.variants))
        for path in self.root.glob("*.manifest.json"):
            for reference, is_ota in pages.manifest_paths(json.loads(path.read_bytes())):
                if not is_ota or path.name in (pages.GENERIC_MANIFEST, self.other + ".manifest.json"):
                    self.assertTrue(reference["path"].startswith("2.0/"))
                self.assertTrue((self.root / reference["path"]).is_file())


if __name__ == "__main__":
    unittest.main()
