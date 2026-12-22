"""Offline release and installer regressions. Run with python3 -m unittest discover -s tests."""
from __future__ import annotations

import ast
import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from installer import ensure_fastboot as fastboot
from installer import generate_payload as payload
from scripts import verify_release_package as release

ROOT = Path(__file__).resolve().parents[1]


class FastbootPaths(unittest.TestCase):
    def setUp(self):
        home = tempfile.TemporaryDirectory()
        self.addCleanup(home.cleanup)
        self.home = Path(home.name).resolve()
        self.cache = self.home / "platform-tools" / f"r{fastboot.PLATFORM_TOOLS_VERSION}"
        self.cache.mkdir(parents=True)
        self.outside = self.home / "other" / "fastboot"
        self.outside.parent.mkdir()
        self.outside.write_bytes(b"unpinned executable")
        self.link = self.cache / "fastboot"
        self.link.symlink_to(self.outside)
        env = patch.dict(os.environ, HOME=str(self.home), USERPROFILE=str(self.home), PATH=str(self.cache))
        env.start()
        self.addCleanup(env.stop)
        os.environ.pop("WINSHENG_FASTBOOT", None)

    def resolve(self, **kwargs):
        return fastboot.ensure_fastboot(work_dir=self.home, os_key="linux", can_auto_download=False,
                                        runner=self.fail, **kwargs)

    def test_tilde_override_cannot_escape_pin(self):
        with self.assertRaisesRegex(RuntimeError, "pinned integrity"):
            self.resolve(explicit_fastboot="~/" + self.link.relative_to(self.home).as_posix())

    @patch.object(fastboot, "_cache_lock", side_effect=PermissionError("lock denied"))
    def test_real_path_search_outward_symlink(self, lock):
        self.assertEqual(fastboot.iter_system_fastboot("linux"), [self.link])
        with self.assertRaisesRegex(RuntimeError, "rejected managed path"):
            self.resolve()
        lock.assert_called_once()

    @patch.object(fastboot, "_cache_lock", side_effect=PermissionError("lock denied"))
    def test_path_inward_symlink(self, lock):
        self.link.unlink()
        self.link.write_bytes(b"unpinned executable")
        self.outside.unlink()
        self.outside.symlink_to(self.link)
        os.environ["PATH"] = str(self.outside.parent)
        with self.assertRaisesRegex(RuntimeError, "rejected managed path"):
            self.resolve()
        lock.assert_called_once()


class ReleaseGate(unittest.TestCase):
    def test_reachability(self):
        cases = [
            ("if True:\n    sys.exit(0)\nmain()", False),
            ("if 1:\n    x = os._exit(0)\nmain()", False),
            ("if 'yes':\n    raise SystemExit\nelse:\n    main()", False),
            ("if False:\n    main()", False),
            ("x = sys.exit(0)\nmain()", False),
            ("x: int = quit()\nmain()", False),
            ("f(sys.exit(0), main())", False),
            ("try:\n    pass\nexcept Exception:\n    pass\nelse:\n    sys.exit(0)\nmain()", False),
            ("try:\n    x = 1\nexcept:\n    raise\nelse:\n    if True:\n        exit()\nmain()", False),
            ("try:\n    sys.exit(0)\nexcept:\n    raise\nelse:\n    main()", False),
            ("if True:\n    main()", True),
            ("if False:\n    exit()\nelse:\n    main()", True),
            ("x = sys.exit(main())", True),
            ("raise SystemExit(main())", True),
            ("try:\n    pass\nexcept:\n    raise\nelse:\n    main()", True),
            ("try:\n    raise ValueError\nfinally:\n    main()", True),
        ]
        for source, expected in cases:
            with self.subTest(source=source):
                self.assertEqual(release._stmt_list_calls_main(ast.parse(source).body), expected)

    def test_param_here_strings(self):
        for quote in ("'", '"'):
            for close in ("\n)", ")", ", $other = 'a')"):
                for newline in ("\n", "\r\n"):
                    src = (f"[CmdletBinding()]\nparam($x = @{quote}\n"
                           f"{quote} ) ] # <# fake command\n({quote} (((\n{quote}@{close}\n")
                    src = src.replace("\n", newline)
                    with self.subTest(quote=quote, close=close, newline=newline):
                        self.assertFalse(release._has_executable_non_py_lines("x.ps1", src + "# comment"))
                        self.assertTrue(release._has_executable_non_py_lines("x.ps1", src + "Write-Host ok"))

    def test_trailing_dot_inf(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "sample.inf"
            for deco in ("", ".arm64"):
                sample = (f"[Version]\nCatalogFile{'.NTARM64' if deco else ''}=ok.cat\n"
                          f"[SourceDisksNames{deco}]\n1=Disk,,,dir\n[SourceDisksFiles{deco}]\nok.sys=1\n")
                path.write_text(sample)
                _, cats, files, errors = release.parse_inf_requirements(path)
                self.assertFalse(errors)
                self.assertEqual(len(cats), 1)
                self.assertEqual(files, [(deco.lstrip("."), "dir", "ok.sys")])
                for name in ("CatalogFile", "SourceDisksNames", "SourceDisksFiles"):
                    with self.subTest(name=name, deco=deco):
                        key = name + (".NTARM64" if deco and name == "CatalogFile" else deco)
                        path.write_text(sample.replace(key, key + "."))
                        _, cats, files, errors = release.parse_inf_requirements(path)
                        self.assertTrue(any("invalid decoration" in e for e in errors))
                        self.assertFalse(cats if name == "CatalogFile" else files)


class WinPE(unittest.TestCase):
    def test_command_paths(self):
        for mode, esp in (("single", 27), ("dual", 30)):
            args = mode, esp, esp + 1, esp + 2
            for cmd in (payload.generate_pe_install_cmd(*args, 1), payload.generate_pe_update_drivers_cmd(*args)):
                with self.subTest(mode=mode, title=cmd.splitlines()[2]):
                    self.assertNotIn("\n", cmd.replace("\r\n", ""))
                    cmd = cmd.replace("\r\n", "\n")
                    early = cmd[:cmd.index("diskpart /s")]
                    for role, part in (("esp", esp), ("stage", esp + 1), ("win", esp + 2)):
                        self.assertIn(f"--verify-part %UFS_DISK%:{part}:{mode}-{role}", early)
                        self.assertIn(f"--find-vol %UFS_DISK%:{part} ", early)
                    for name, part in (("ESP", esp), ("STAGE", esp + 1), ("WIN", esp + 2)):
                        self.assertEqual(cmd.count(f"echo assign letter=!{name}_LTR!"), 1)
                        self.assertIn(f"echo select partition {part}\n      echo assign letter=!{name}_LTR!", cmd)
                    self.assertNotIn('set "LOG=%SRC%', early)
                    self.assertIn("--fix-disk %UFS_DISK%", cmd)
                    self.assertNotRegex(cmd, r"WinShengGptFix\.exe\s*>>")
                    self.assertNotRegex(cmd, r"for /f .*--find-vol")
                    checks = cmd.split("--find-vol ")[1:]
                    for check in checks:
                        lines = [line.strip() for line in check.splitlines()]
                        self.assertIn(r"> X:\find_vol.txt", lines[0])
                        self.assertEqual(lines[1], 'set "VOL_RC=!ERRORLEVEL!"')
                        self.assertEqual(lines[2], 'if not "!VOL_RC!"=="0" if not "!VOL_RC!"=="2" goto :preflight_abort')
                        self.assertIn('if "!VOL_RC!"=="2" (', check)
                        self.assertIn('if not "!VOL_BYTES!"=="0" goto :preflight_abort', check)
                        self.assertIn('if not "!VOL_BYTES!"=="4" goto :preflight_abort', check)
                    for label in ("preflight_abort", "no_src", "no_win"):
                        if label == "no_win" and "\n:no_win\n" not in cmd:
                            continue
                        body = cmd.split("\n:" + label + "\n")[1].split("goto :eof")[0]
                        self.assertNotRegex(body, r"%LOG%|%SRC%|diskpart|GptFix|>>")
                    if ":verify_single_boot_out\n" in cmd:
                        self.assertNotIn("findstr", cmd.lower())
                        self.assertIn('if not "!SB_SIZE!"=="!SB_WANT!" exit /b 1', cmd)
                        self.assertIn('if not "!SB_LINE!"=="!SB_EXPECT!" exit /b 1', cmd)

    @unittest.skipUnless(os.name == "nt", "requires cmd.exe")
    def test_single_boot_cmd_output(self):
        script = payload.generate_pe_update_drivers_cmd("single", 27, 28, 29)
        helper = script.split("\r\n:verify_single_boot_out\r\n")[1].split("exit /b 0\r\n")[0]
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "check.cmd").write_bytes((
                '@echo off\r\ncall :check "input file.txt" %1\r\nexit /b %errorlevel%\r\n'
                ':check\r\n' + helper + 'exit /b 0\r\n').encode('ascii'))
            for disk in (0, 15):
                ok = f"SINGLE_BOOT_OK={disk}\r\n".encode('ascii')
                for data in (ok, b'', ok[:-2], ok + b'\r\n', ok.lower(), ok.replace(b'=', b':')):
                    (root / 'input file.txt').write_bytes(data)
                    result = subprocess.run(['cmd.exe', '/d', '/c', 'check.cmd', str(disk)], cwd=root)
                    self.assertEqual(result.returncode, int(data != ok), data)

    def test_binary_contract_and_batch_encoding(self):
        tokens = (b"--verify-part", b"--verify-vol", b"--verify-single-boot",
                  b"SINGLE_BOOT_OK=", b"VERIFY_VOL_OK=", b"--find-vol", b"--fix-disk",
                  b"--install-filter")
        release_tokens = tokens[:-1]
        bat = (ROOT / "installer/install.bat").read_bytes()
        self.assertNotRegex(bat, rb"(?<!\r)\n|\r(?!\n)")
        host = bat.decode("ascii").split("#===WINSHENG_HOST_HELPER_PY===\r\n")[1]
        compile(host, "install.bat", "exec")
        for src in (bat, Path(payload.__file__).read_bytes()):
            self.assertIn(repr(tokens).replace("'", '"').encode(), src)
        self.assertIn(repr(release_tokens).replace("'", '"').encode(), Path(release.__file__).read_bytes())
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "WinShengGptFix.exe"
            for missing in tokens:
                exe.write_bytes(b"\0".join(t for t in tokens if t != missing))
                with self.assertRaises(RuntimeError):
                    payload._verify_gptfix_binary(exe)
        payload._verify_gptfix_binary(ROOT / "tools/WinShengGptFix.c")


class TabletScripts(unittest.TestCase):
    def test_package_flash_only(self):
        src = (ROOT / "scripts/Update-OnTablet.ps1").read_text()
        self.assertNotIn(r"C:\WinSheng\tools\WinShengUefiFlash.exe", src)
        self.assertEqual(re.findall(r"(?im)^\s*\$flashExe\s*= *(.+)", src),
                         ["Join-Path $srcTools 'WinShengUefiFlash.exe'"])
        self.assertIn("($UpdateUefi -or $SingleBoot) -and -not $hasFlashExe", src)
        self.assertIn("for ($d = 0; $d -le 15; $d++)", src)
        for name in ("dryOut", "flashOut"):
            self.assertRegex(src, rf"\${name} = & \$flashExe --auto .*@singleArgs")
        self.assertEqual(src.count("Test-Path -LiteralPath $flashExe -PathType Leaf"), 3)

    def test_pending_and_cancel(self):
        src = (ROOT / "scripts/WinShengInit.ps1").read_text()
        self.assertLess(src.index("function Write-Ckpt"), src.index("function Test-RunCanceled"))
        self.assertEqual(src.count("closeRc = RegCloseKey(hKey)"), 2)
        self.assertEqual(src.count("cb != (uint)payload.Length"), 2)
        self.assertIn("readBuf[i] != payload[i]", src)
        self.assertNotIn("Test-Path -LiteralPath $PendingFlag", src)
        self.assertIn("::CheckCancelFile($PendingFlag", src)
        self.assertEqual(len(re.findall(r"try \{\s+Remove-PendingFlagStrict\s+\} catch", src)), 2)


if __name__ == "__main__":
    unittest.main()
