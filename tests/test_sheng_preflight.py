"""Offline sheng Fastboot regressions for both host installers."""
from __future__ import annotations

import hashlib
import io
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import Mock, patch

from installer import restore_android as restore

gpt = restore.gen_dual_gpt
MiB = 1024**2
GiB = 1024**3

# Reconstructed from sheng OS3.0.306.0.WNXCNXM gpt_main0..5.bin and
# rawprogram0..5.xml. Use the reported xbl_sc_logs after provisioning,
# representative userdata, and five synthetic, distinct last_parti sizes.
FIXTURE = (Path(__file__).parent / "fixtures/sheng_getvar_all.txt").read_text(encoding="ascii")
PART_LINES = [line for line in FIXTURE.splitlines() if "partition-size:" in line]
REGIONAL = """cust opcust mi_ext exaid minidump logdump persistbak pvmfw_a pvmfw_b
vm-bootsys_a vm-bootsys_b vendor_kernel_boot_a vendor_kernel_boot_b vbmeta_vendor_a
vbmeta_vendor_b cache reserve carrier""".split()


def stock_sizes(userdata=224 * GiB):
    sizes = {name: (end - start + 1) * gpt.LBS
             for name, _, _, start, end, _ in gpt.OFFICIAL_PARTS_1_28}
    sizes["userdata"] = userdata
    return sizes


class ShengFastboot:
    def __init__(self, sizes):
        self.sizes = sizes
        self.restored = None

    def getvar_all(self):
        # Replace only LUN 0 as the device moves between stock and Dual-Boot.
        lines = [f"(bootloader) partition-size:{k}: {v:#x}" for k, v in self.sizes.items()]
        return "\r\n".join(lines + PART_LINES[29:])

    def run(self, args, timeout_s):
        if args == ["devices"]:
            return 0, "S\tfastboot\n", ""
        if args[:3] == ["-s", "S", "getvar"]:
            var = args[3]
            if var == "all":
                return 0, "", self.getvar_all()
            values = {"is-userspace": "no", "product": "sheng", "unlocked": "yes", "current-slot": "a"}
            values.update({f"partition-size:{k}": hex(v) for k, v in self.sizes.items()})
            if var in values:
                return 0, "", f"{var}: {values[var]}\n"
            return 1, "", f"getvar:{var} FAILED (remote: 'GetVar Variable Not found')\n"
        if args[:4] == ["-s", "S", "flash", "partition:0"]:
            self.restored = gpt.validate_backup_stock_gpt(Path(args[4]).read_bytes())
        elif args == ["-s", "S", "reboot", "bootloader"] and self.restored:
            self.sizes = stock_sizes(self.restored)
        else:
            raise AssertionError(f"Unexpected Fastboot operation {args}")
        return 0, "", "OKAY\n"


class ShengPreflight(unittest.TestCase):
    def parse(self, extra="", allow_dual=False, output=FIXTURE):
        fb = Mock()
        fb.run.return_value = (0, "", output + extra)
        return restore.check_getvar_all_no_foreign_parts(fb, "S", allow_dual=allow_dual)

    def test_six_luns(self):
        self.assertEqual(len(PART_LINES), 29 + 6 + 6 + 6 + 77 + 8)
        self.assertEqual(FIXTURE.count("partition-size:last_parti:"), 5)
        sizes = self.parse()
        for name, size in stock_sizes().items():
            self.assertEqual(sizes[name], size, name)
        self.assertEqual(sizes["xbl_sc_logs"], 0x11cb0000)
        self.assertEqual(sizes["super"], 11 * GiB)
        self.assertEqual(sizes["rescue"], 128 * MiB)
        self.assertEqual(sizes["blackbox"], 154 * MiB)
        self.assertEqual(sizes["rawdump"], 300 * MiB)
        self.assertNotIn("last_parti", sizes)
        without_tail = "\n".join(line for line in PART_LINES if ":last_parti:" not in line) + "\n"
        for extra in ("", "partition-size:LAST_PARTI: 0x50000000", "partition-size:last_parti: 0x0\n" * 5):
            self.assertEqual(self.parse(extra, output=without_tail), sizes)

    def test_stock_names_above_threshold(self):
        # Catch omissions even when the usual size is below the 64 MiB guard.
        names = {line.split(":")[1] for line in PART_LINES[29:]} | set(REGIONAL)
        output = "\n".join(f"partition-size:{name}: 0x128b0000" for name in names)
        sizes = self.parse(output=output)
        self.assertEqual(set(sizes), {n.lower() for n in names} - {"last_parti"})

    def test_invalid_tail_size_still_fails(self):
        for value in ("", "0xZZ", "0x1000 junk"):
            with self.subTest(value=value), self.assertRaisesRegex(RuntimeError, "Malformed|Invalid hex"):
                self.parse(f"partition-size:last_parti: {value}")

    def test_conflicts_except_shared_tail(self):
        for name in ("userdata", "super", "rawdump", "boot_a", "xbl_sc_logs", "winesp",
                     "winstage", "win11", "last_parti_extra", "unknown"):
            dup = f"partition-size:{name}: 0x1000\npartition-size:{name.upper()}: 0x2000"
            with self.subTest(name=name), self.assertRaisesRegex(RuntimeError, "Conflicting duplicate"):
                self.parse(dup, allow_dual=True)
        self.assertEqual(self.parse("partition-size:SUPER: 0X2C0000000")["super"], 11 * GiB)

    def test_foreign_and_unknown_large(self):
        for dual in (False, True):
            for name in "esp win linux ubuntu swap winpe rootfs windows efi msdos".split():
                with self.subTest(name=name, dual=dual), self.assertRaisesRegex(RuntimeError, "foreign partition"):
                    self.parse(f"partition-size:{name.upper()}: 0x1000", dual)
            for name, size in (("mycustomos", 256), ("xbl_sc_logs_other", 64), ("last_parti2", 64)):
                with self.subTest(name=name, dual=dual), self.assertRaisesRegex(RuntimeError, "unrecognized large"):
                    self.parse(f"partition-size:{name}: {size * MiB:#x}", dual)

    def test_zero_does_not_hide_forbidden_names(self):
        for name in ("esp", "win11"):
            with self.subTest(name=name), self.assertRaisesRegex(RuntimeError, "Detected"):
                self.parse(f"partition-size:{name}: 0x0")

    def test_anchor_mismatch_still_blocks_writes(self):
        for name in ("switch", "devinfo", "metadata", "rescue", "super"):
            sizes = stock_sizes()
            sizes[name] += gpt.LBS
            with self.subTest(name=name), self.assertRaisesRegex(RuntimeError, "size mismatch"):
                restore.preflight_fresh_dual_repartition(ShengFastboot(sizes), "S")

    def test_legacy_dual_reinstall_and_update(self):
        sizes = stock_sizes(0x20000c0000)
        sizes.update(winesp=256 * MiB, winstage=9 * GiB, win11=64 * GiB + gpt.LBS)
        with redirect_stdout(io.StringIO()):
            restore.verify_mode_partitions(ShengFastboot(sizes), "S", "dual")

    def test_stock_dual_restore_and_resize(self):
        with tempfile.TemporaryDirectory() as tmp, redirect_stdout(io.StringIO()):
            for gib in (105, 224, 462, 938):  # representative 128/256/512 GB and 1 TB
                total = gib * GiB + 123 * gpt.LBS
                fb = ShengFastboot(stock_sizes(total))
                for win_gb in (64, 32):
                    with self.subTest(gib=gib, win_gb=win_gb):
                        restore.verify_mode_partitions(fb, "S", "single")
                        self.assertEqual(restore.preflight_fresh_dual_repartition(fb, "S"), total)
                        path = Path(tmp) / "dual.bin"
                        gpt.build_gpt_both0(total, win_gb, path)
                        _, slots = gpt.parse_and_validate_gpt_both0(path.read_bytes())
                        fb = ShengFastboot({p[0]: (p[2] - p[1] + 1) * gpt.LBS for p in slots})
                        restore.verify_mode_partitions(fb, "S", "dual", win_gb, total)
                        # Reinstall / offline update uses the existing layout without a requested size.
                        restore.verify_mode_partitions(fb, "S", "dual")
                        with self.assertRaisesRegex(RuntimeError, "existing Dual-Boot"):
                            restore.preflight_fresh_dual_repartition(fb, "S")
                        with self.assertRaisesRegex(RuntimeError, "existing Dual-Boot"):
                            restore.verify_mode_partitions(fb, "S", "single")
                        rc = restore.run_restore(
                            work_dir=Path(tmp), boot_restore="keep", stock_boot=None, backup_gpt=None,
                            wipe_userdata="no", non_interactive=True, dry_run=False, fb=fb, sleep_fn=lambda _: None,
                        )
                        self.assertEqual(rc, 0)
                        self.assertEqual(fb.restored, total)


class StockBackup(unittest.TestCase):
    def test_306_backup_requires_complete_guid_set(self):
        disk = "2d765e56343b918b7706c795bc3f5914"
        ids = gpt.STOCK_UNIQUE_GUIDS[disk]
        # Independent digest of the disk + 29 slot GUIDs in gpt_main0.bin.
        self.assertEqual(hashlib.sha256(bytes.fromhex(disk + "".join(ids))).hexdigest(),
                         "c0cf47fdbf0b907af7bf5bd0f8f6bab4ae2859e10a5ffaae817e5ff8e56f500d")
        total = 224 * GiB
        last = gpt.USERDATA_FIRST_LBA + total // gpt.LBS - 1
        parts = [(name, kind, ids[i], start, end, attrs)
                 for i, (name, kind, _, start, end, attrs) in enumerate(gpt.OFFICIAL_PARTS_1_28)]
        parts.append(("userdata", gpt.USERDATA_TYPE_HEX, ids[28], gpt.USERDATA_FIRST_LBA, last, 0))

        def pack(disk_guid, entries):
            with patch.object(gpt, "OFFICIAL_DISK_GUID", disk_guid):
                return gpt._pack_gpt_both0(entries, last)

        backup = pack(disk, parts)
        self.assertEqual(gpt.validate_backup_stock_gpt(backup), total)
        other = pack(gpt.OFFICIAL_DISK_GUID, parts)
        for invalid in (other, backup[:-gpt.LBS] + other[-gpt.LBS:], pack("00" * 16, parts)):
            with self.assertRaises(ValueError):
                gpt.validate_backup_stock_gpt(invalid)
        for i in (0, 27, 28):
            mixed = list(parts)
            name, kind, _, start, end, attrs = parts[i]
            mixed[i] = (name, kind, gpt.STOCK_UNIQUE_GUIDS[gpt.OFFICIAL_DISK_GUID][i], start, end, attrs)
            with self.subTest(slot=i + 1), self.assertRaisesRegex(ValueError, "Backup GPT slot"):
                gpt.validate_backup_stock_gpt(pack(disk, mixed))
