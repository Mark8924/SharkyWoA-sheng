"""Offline tests for release assembly, cryptographic gates and workflow wiring."""
from __future__ import annotations

import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zipfile
from unittest.mock import patch

from scripts import assemble_release as assembly
from scripts import build_all_drivers as build
from scripts import verify_release_package as verify
from scripts.release_signing import ROOT, Signer

try:
    import yaml
except ImportError:
    yaml = None


class Scratch(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)


class Catalog(Scratch):
    def setUp(self):
        super().setUp()
        self.signer = Signer(self.work / "cert", generate=True)
        self.package = self.work / "FpcFingerprint"
        self.package.mkdir()
        self.helper = self.package / "reload_driver.bat"
        self.helper.write_bytes(b"@echo off\r\n")
        (self.package / "WinShengFpc.inf").write_bytes(b"[Version]\r\n")
        self.cat = self.package / "WinShengFpc.cat"
        self.signer.catalog(self.package)
        self.assertIsNone(self.verify())

    def verify(self):
        return verify.verify_pkcs7_catalog(self.cat, self.signer.sha256)

    def test_modified_helper_and_membership(self):
        data = self.helper.read_bytes()
        self.helper.write_bytes(data + b"REM edited")
        self.assertRegex(self.verify(), "reload_driver.bat.*mismatch")
        self.helper.unlink()
        self.assertIn("stale", self.verify())
        self.helper.write_bytes(data)
        (self.package / "new.ps1").write_bytes(data)
        self.assertIn("missing catalog hashes", self.verify())
        self.signer.catalog(self.package)
        self.assertIsNone(self.verify())  # Equal hashes, distinct filenames.

    def test_signature_and_pin(self):
        self.assertIn("certificate", verify.verify_pkcs7_catalog(self.cat, "0" * 64))
        data = self.cat.read_bytes()
        self.cat.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
        self.assertIn("signature verification failed", self.verify())
        self.cat.write_bytes(data[:-1])
        self.assertIn("DER", self.verify())

    def test_each_subject_digest(self):
        original = self.cat.read_bytes()
        for algorithm in (hashlib.sha1, hashlib.sha256):
            digest = algorithm(self.helper.read_bytes()).digest()
            self.cat.write_bytes(original.replace(digest, digest[:-1] + bytes([digest[-1] ^ 1]), 1))
            self.assertRegex(self.verify(), "reload_driver.bat.*mismatch")


class Packaging(Scratch):
    def base(self, extra=None):
        archive = self.work / "base.zip"
        files = {assembly.PRESENT: b"monitor", "compat/a": b"compat", "esp_files/b": b"esp",
                 "firmware/c": b"firmware", "drivers/QcomWcn7850Wifi/d": b"wifi",
                 "firmware/fpcsheng.elf": b"stale", "tools/WinShengGptFix.exe": b"old",
                 "drivers/FpcFingerprint/WinShengFpc.sys": b"old",
                 "drivers/FpcFingerprint/unlisted.ps1": b"unlisted",
                 "drivers/Adreno740/Adreno740.sys": b"old", "firmware/._meta": b"junk"}
        files.update({assembly.FPC + name: b"helper" for name in assembly.FPC_STATIC})
        files.update({name: b"uefi" for name in assembly.UEFI})
        files.update(extra or {})
        prefix = assembly.PREFIX + "/dist/"
        with zipfile.ZipFile(archive, "w") as z:
            sums = []
            for name, data in files.items():
                z.writestr(prefix + name, data)
                sums.append(f"{hashlib.sha256(data).hexdigest()}  {name}")
            z.writestr(prefix + "SHA256SUMS.txt", "\n".join(sums))
        return archive

    def test_static_allowlist_and_uefi(self):
        for use_base in (True, False):
            dst = self.work / str(use_base)
            assembly.seed(self.base(), dst, use_base)
            for name in assembly.UEFI:
                self.assertEqual((dst / name).exists(), use_base)
            self.assertEqual({p.name for p in (dst / assembly.FPC).iterdir()}, set(assembly.FPC_STATIC))
            self.assertFalse((dst / "drivers/Adreno740").exists())
            self.assertFalse((dst / "tools/WinShengGptFix.exe").exists())
            self.assertEqual([p.name for p in (dst / "firmware").iterdir()], ["c"])
        dst_adreno = self.work / "with_adreno"
        assembly.seed(self.base(), dst_adreno, False, include_adreno=True)
        self.assertEqual((dst_adreno / "drivers/Adreno740/Adreno740.sys").read_bytes(), b"old")

    def test_bad_zip_paths(self):
        for name in ("compat/../evil", "esp_files/x\\y", "firmware/C", "firmware/c:alt"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "Unsafe"):
                assembly.seed(self.base({name: b"extra"}), self.work / name.replace("/", "_"), True)

    def test_metadata_and_reproducible_archive(self):
        src = self.work / "src"
        src.mkdir()
        for name in (".DS_Store", "._hidden", "tool.pyc", "install.sh", "__pycache__/cache"):
            (src / name).parent.mkdir(exist_ok=True)
            (src / name).write_bytes(b"data")
        root = self.work / "release"
        assembly.copy_tree(src, root)
        self.assertEqual(list(root.iterdir()), [root / "install.sh"])
        first = self.work / "one.zip"
        second = self.work / "two.zip"
        assembly.write_archive(root, first)
        os.utime(root / "install.sh", (1000, 1000))
        assembly.write_archive(root, second)
        self.assertEqual(first.read_bytes(), second.read_bytes())
        with zipfile.ZipFile(first) as z:
            self.assertTrue(z.getinfo("release/install.sh").external_attr >> 16 & 0o111)

    def test_notes(self):
        notes = assembly.release_notes("更新", "Changes", "abc  file.zip")
        self.assertTrue(notes.startswith("> [!CAUTION]"))
        self.assertEqual([line for line in notes.splitlines() if line.startswith("#")],
                         ["### English", "### 中文", "### SHA-256"])
        self.assertIn("abc  file.zip", notes)

    def test_pinned_platform_download(self):
        spec = assembly.ensure_fastboot.OFFICIAL_ARCHIVES["windows"]
        with patch.object(assembly.ensure_fastboot, "download_verified_archive") as download, \
                patch.object(assembly.ensure_fastboot, "safe_extract_platform_tools") as extract:
            source = self.work / "platform-tools"
            source.mkdir()
            (source / "fastboot.exe").write_bytes(b"wrong")
            tools = self.work / "tools"
            tools.mkdir()
            with self.assertRaisesRegex(ValueError, "r37.0.4"):
                assembly.platform_tools(None, tools, self.work)
            self.assertEqual(download.call_args.args[2:], (spec["size"], spec["sha256"]))
            extract.assert_called_once_with(self.work / spec["filename"], self.work, "windows")

    def test_build_matrix(self):
        names = {"FpcFingerprint" if n == "WinShengFpc" else n for n, _, _ in build.DRIVERS}
        names.update(build.WDK_DRIVERS)
        self.assertEqual(names, set(verify.REQUIRED_DRIVERS) - {"Adreno740", verify.WIFI})
        self.assertEqual(len(names), 15)
        self.assertEqual(len(verify.NATIVE_TOOLS), 5)


@unittest.skipUnless(yaml, "Install PyYAML for workflow tests")
class Workflows(unittest.TestCase):
    def setUp(self):
        path = ROOT / ".github/workflows"
        self.adreno = yaml.safe_load((path / "adreno740-ci.yml").read_text())
        self.release = yaml.safe_load((path / "release-ci.yml").read_text())
        self.steps = self.release["jobs"]["assemble-and-release"]["steps"]

    def test_artifact_contracts(self):
        self.assertIn("workflow_call", self.adreno[True])
        uploaded = [s["with"]["name"] for flow in (self.adreno, self.release)
                    for job in flow["jobs"].values() for s in job.get("steps", [])
                    if s.get("uses", "").startswith("actions/upload-artifact@")]
        downloaded = [s["with"]["name"] for s in self.steps
                      if s.get("uses", "").startswith("actions/download-artifact@")]
        self.assertEqual(len([name for name in downloaded if "adreno740" in name]), 9)
        self.assertCountEqual(uploaded, downloaded + ["verified-installer"])
        self.assertEqual(set(self.release["jobs"]["assemble-and-release"]["needs"]),
                         set(self.release["jobs"]) - {"assemble-and-release"})

    def test_publication_fails_closed(self):
        body = next(s["run"] for s in self.steps if s.get("name") == "Sign, verify and package")
        for cert, key in (("", ""), ("abc", ""), ("", "abc")):
            result = subprocess.run(["bash", "-eo", "pipefail", "-c", body], capture_output=True,
                                    env={**os.environ, "PUBLISH": "true", "CERT_B64": cert, "KEY_B64": key})
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b"WINSHENG_SIGN", result.stdout + result.stderr)

    def test_pinned_recipes(self):
        with patch.object(sys, "path", [str(ROOT / ".github/scripts"), *sys.path]):
            import component_build
        for name, count in (("uefi", 6), ("iris", 2), ("winui3", 4)):
            _, _, steps = component_build.recipe(name)
            self.assertEqual(len(steps), count)
            if name != "winui3":
                for _, body in steps:
                    subprocess.run(["bash", "-n"], input=body, text=True, check=True)


if __name__ == "__main__":
    unittest.main()
