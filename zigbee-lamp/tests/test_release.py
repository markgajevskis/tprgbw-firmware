"""Check the staged firmware and distributable site without a signing key."""

import hashlib
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import release

SITE = release.ROOT / "build/site"
NUMBER = max(release.versions())
USB = SITE / "usb" / str(NUMBER)
VERSION = release.read_json(USB / "manifest.json")["version"]


class ReleaseTests(unittest.TestCase):
    def test_published_urls_survive_new_releases(self):
        expected = {"index.json"}
        for number in release.versions():
            if number < release.FIRST_PUBLIC_BUILD:
                continue
            record = release.read_json(release.RELEASES / str(number) / "release.json")
            path = SITE / "ota" / f"tprgbw-{release.release_name(record['version'])}.ota"
            expected.add(path.name)
            self.assertEqual(release.sha256(path.read_bytes()), record["ota_sha256"])
        self.assertEqual({p.name for p in (SITE / "ota").iterdir()}, expected)
        latest, = release.read_json(SITE / "ota/index.json")["firmwares"]
        self.assertEqual(latest["file_version"], NUMBER)
        notes = release.RELEASES / str(NUMBER) / "notes.txt"
        if notes.exists():
            self.assertEqual(latest["changelog"], notes.read_text(encoding="utf-8").strip())

    def test_public_name_keeps_signed_counter(self):
        record = release.read_json(release.RELEASES / str(NUMBER) / "release.json")
        self.assertEqual(record["version"], f"{VERSION}+{NUMBER}")
        self.assertRegex(VERSION, r"^\d+\.\d+\.\d+$")
        self.assertEqual(release.release_name("0.2.0-beta5+9"), "0.2.0-beta5+9")
        for invalid in ("0.1.0", "v0.1.0+11", "0.1.0+011", "../file+11"):
            with self.assertRaises(ValueError):
                release.release_name(invalid)

    def test_public_export_keeps_bench_builds_local(self):
        with tempfile.TemporaryDirectory() as tmp:
            site = Path(tmp)
            # A public checkout lacks the pre-release directories. Include one
            # in the version list to cover publishing from a developer's tree.
            with patch.object(release, "versions", return_value=[release.FIRST_PUBLIC_BUILD - 1, NUMBER]):
                current, test = release.export(site, "https://example.org/ota/index.json")
            self.assertIsNone(test)
            self.assertEqual(current["number"], NUMBER)
            self.assertEqual({p.name for p in (site / "usb").iterdir()}, {str(NUMBER)})
            self.assertEqual({p.name for p in (site / "ota").glob("*.ota")}, {f"tprgbw-{VERSION}.ota"})
            kit = f"tprgbw-{VERSION}.zip"
            self.assertEqual((site / kit).read_bytes(), (SITE / kit).read_bytes())

    def test_download_checksums(self):
        names = [f"tprgbw-{VERSION}.zip", f"ota/tprgbw-{VERSION}.ota"]
        expected = [f"{release.sha256((SITE / name).read_bytes())}  {name}" for name in names]
        self.assertEqual((SITE / "SHA256SUMS").read_text().splitlines(), expected)

    def test_manual_kit_matches_web_and_zha_files(self):
        with ZipFile(SITE / f"tprgbw-{VERSION}.zip") as kit:
            self.assertIsNone(kit.testzip())
            base = "zigbee_ota/tprgbw/"
            entry, = json.loads(kit.read(base + "index.json"))["firmwares"]
            self.assertNotIn("binary_url", entry)
            remote, = release.read_json(SITE / "ota/index.json")["firmwares"]
            self.assertEqual(entry["changelog"], remote["changelog"])
            image = kit.read(base + entry["path"])
            self.assertEqual(image, (SITE / "ota" / entry["path"]).read_bytes())
            self.assertEqual("sha3-256:" + hashlib.sha3_256(image).hexdigest(), entry["checksum"])
            expected = {"configuration.example.yaml", "OTA.md", "usb/flash_args",
                        base + "index.json", base + entry["path"], *release.NOTICES}
            args = kit.read("usb/flash_args").decode().splitlines()
            self.assertEqual(args[0], "--flash-mode keep --flash-freq keep --flash-size keep")
            offsets = {int(addr, 0): name for addr, name in (s.split() for s in args[1:])}
            self.assertEqual(offsets, {k: Path(v).name for k, v in release.FLASH.items()})
            for name in offsets.values():
                expected.add("usb/" + name)
                self.assertEqual(kit.read("usb/" + name), (USB / name).read_bytes())
            for rev in ("v0.2", "v0.3"):
                name = f"board-{rev}.bin"
                args_name = f"usb/flash_args-{rev}"
                expected.update({args_name, "usb/" + name})
                self.assertEqual(kit.read(args_name).decode().splitlines(),
                                 [*args, f"0x12000 {name}"])
                marker = f"TPRGBW-PCB-{rev}\n".encode()
                record = marker + bytes(b ^ 255 for b in marker)
                self.assertEqual(kit.read("usb/" + name), record)
                self.assertEqual((USB / name).read_bytes(), record)
            self.assertEqual(set(kit.namelist()), expected)

    def test_power_and_rollback_bypasses_rejected(self):
        for flag, value in (("TPRGBW_DISABLE_VOLTAGE_CHECK", True),
                            ("TPRGBW_DISABLE_LED_LIMITS", True),
                            ("TPRGBW_LAB_CALIBRATION", False),
                            ("BOOTLOADER_APP_ROLLBACK_ENABLE", False)):
            with self.subTest(flag), tempfile.TemporaryDirectory() as tmp:
                folder = Path(tmp)
                (folder / "config").mkdir()
                config = dict(release.REQUIRED_CONFIG)
                config[flag] = value
                release.write_json(folder / "config/sdkconfig.json", config)
                with self.assertRaisesRegex(ValueError, flag):
                    release.check_config(folder)

    def test_cannot_reuse_version(self):
        with tempfile.TemporaryDirectory() as tmp, patch.object(release, "check_config"):
            folder = Path(tmp)
            (folder / "zha").mkdir()
            release.write_json(folder / "project_description.json", {"project_version": VERSION})
            shutil.copyfile(SITE / "ota/index.json", folder / "zha/index.json")
            with self.assertRaisesRegex(ValueError, "cannot be reused"):
                release.stage(folder)

    def test_release_identity_matches_signed_app(self):
        with tempfile.TemporaryDirectory() as tmp:
            candidate = Path(tmp) / str(NUMBER)
            shutil.copytree(release.RELEASES / str(NUMBER), candidate)
            path = candidate / "release.json"
            meta = release.read_json(path)
            meta["build"]["elf_sha256"] = "0" * 64
            release.write_json(path, meta)
            with self.assertRaisesRegex(ValueError, "Build identity"):
                release.verified_release(candidate, NUMBER)

    def test_modified_app_fails_even_with_a_new_checksum(self):
        with tempfile.TemporaryDirectory() as tmp:
            candidate = Path(tmp) / str(NUMBER)
            shutil.copytree(release.RELEASES / str(NUMBER), candidate)
            path = candidate / release.APP
            data = bytearray(path.read_bytes())
            data[1024] ^= 1
            path.write_bytes(data)
            meta = release.read_json(candidate / "release.json")
            meta["sha256"][release.APP] = release.sha256(data)
            release.write_json(candidate / "release.json", meta)
            with self.assertRaisesRegex(ValueError, "signature check failed"):
                release.verified_release(candidate, NUMBER)


if __name__ == "__main__":
    unittest.main()
