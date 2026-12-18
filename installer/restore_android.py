#!/usr/bin/env python3
"""
restore_android.py - Safe Stock Single-Boot Android Restoration & Shared Fastboot
Preflight Engine for Xiaomi Pad 6S Pro 12.4 (sheng, SM8550, UFS 4.0 4K sectors).

Shared by both installer/install.sh (macOS/Linux) and installer/install.bat (Windows)
so both hosts share identical fail-closed 3-state Fastboot getvar parsing,
LUN 0 geometry validation, SHA-256 snapshot verification, and brick-safety guards.

Zero external dependencies (Python 3.9+ stdlib only).
"""
from __future__ import annotations

import argparse
import enum
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import gen_dual_gpt  # noqa: E402
import patch_dualboot  # noqa: E402

FOREIGN_PART_NAMES = ("esp", "win", "linux", "ubuntu", "swap", "winpe", "rootfs", "windows", "efi", "msdos")
DUAL_PART_NAMES = ("winesp", "winstage", "win11")
OFFICIAL_LUN0_NAMES = frozenset(name for name, *_ in gen_dual_gpt.OFFICIAL_PARTS_1_28) | {"userdata"}
# ABL's getvar all combines UFS LUNs without LUN numbers. Use exact names from
# sheng OS3.0.306.0.WNXCNXM gpt_main1..5 / rawprogram1..5 even for small entries.
# In particular, xbl_sc_logs (#76 on LUN 4) can grow to fill the LUN tail.
KNOWN_STOCK_NON_LUN0_NAMES = frozenset({
    # LUNs 1 and 2
    "xbl_a", "xbl_config_a", "multiimgqti_a", "multiimgoem_a", "apdp",
    "xbl_b", "xbl_config_b", "multiimgqti_b", "multiimgoem_b", "apdpb",
    # LUN 3
    "align_to_128k_1", "bk31", "cdt", "bk32", "ddr",
    # LUN 4
    "uefi_a", "aop_a", "aop_config_a", "bk41_a", "tz_a", "hyp_a", "modem_a",
    "bluetooth_a", "mdtpsecapp_a", "mdtp_a", "abl_a", "dsp_a", "keymaster_a", "boot_a",
    "devcfg_a", "qupfw_a", "vbmeta_a", "dtbo_a", "uefisecapp_a", "imagefv_a", "shrm_a",
    "cpucp_a", "featenabler_a", "vendor_boot_a", "qmcs", "qweslicstore_a", "recovery_a",
    "xbl_ramdump_a", "rticmpdata_a", "init_boot_a",
    "uefi_b", "aop_b", "aop_config_b", "bk41_b", "tz_b", "hyp_b", "modem_b",
    "bluetooth_b", "mdtpsecapp_b", "mdtp_b", "abl_b", "dsp_b", "keymaster_b", "boot_b",
    "devcfg_b", "qupfw_b", "vbmeta_b", "dtbo_b", "uefisecapp_b", "imagefv_b", "shrm_b",
    "cpucp_b", "featenabler_b", "vendor_boot_b", "qweslicstore_b", "recovery_b",
    "xbl_ramdump_b", "rticmpdata_b", "init_boot_b",
    "dip", "bk42", "splash", "limits", "limits-cdsp", "toolsfv", "gsort", "bk43",
    "storsec", "uefivarstore", "secdata", "mdcompress", "connsec", "tzsc", "spunvm",
    "xbl_sc_test_mode", "xbl_sc_logs",
    # LUN 5 and the shared tail label on LUNs 1..5
    "align_to_128k_2", "bk51", "modemst1", "modemst2", "fsg", "fsc", "persist", "last_parti",
    # Other HyperOS / MIUI regional and firmware variants
    "cust", "opcust", "mi_ext", "exaid", "minidump", "logdump", "persistbak",
    "pvmfw_a", "pvmfw_b", "vm-bootsys_a", "vm-bootsys_b", "vendor_kernel_boot_a",
    "vendor_kernel_boot_b", "vbmeta_vendor_a", "vbmeta_vendor_b", "cache", "reserve", "carrier",
})

GETVAR_TIMEOUT_S = 15.0
DEVICES_TIMEOUT_S = 15.0
FLASH_TIMEOUT_S = 90.0
REBOOT_WAIT_DEADLINE_S = 60.0
INITIAL_WAIT_DEADLINE_S = 300.0

# Match ONLY a standalone, unambiguous remote bootloader variable-absence line (optional exact 'getvar:<var> ' prefix, no value tokens)
_REMOTE_ABSENT_BODY = (
    r"FAILED\s*\(\s*remote:\s*['\"]?(?:(?:getvar\s+)?variable\s+not\s+found|unknown\s+variable|no\s+such\s+partition)['\"]?\s*\)\s*$"
)
_REMOTE_ABSENT_PAT = re.compile(r"^\s*" + _REMOTE_ABSENT_BODY, re.I)


def _remote_absent_line_pat(var: str) -> re.Pattern[str]:
    return re.compile(r"^\s*(?:getvar:" + re.escape(var) + r"\s+)?" + _REMOTE_ABSENT_BODY, re.I)
_HOST_ERR_PAT = re.compile(
    r"fastboot:\s*error:|status\s+read\s+failed|write\s+to\s+device\s+failed|broken\s+pipe|"
    r"no\s+such\s+device|device\s+['\"][^'\"]*['\"]\s+not\s+found|i/o\s+error|protocol\s+fault",
    re.I,
)


class VarState(enum.Enum):
    PRESENT = "present"
    ABSENT = "absent"
    ERROR = "error"


class FastbootRunner:
    """Thin fastboot subprocess wrapper (overrideable in --self-test)."""

    def __init__(self, fastboot_bin: str | None = None) -> None:
        if fastboot_bin is not None:
            fb = fastboot_bin.strip()
            if not fb:
                raise ValueError("fastboot_bin override cannot be empty/whitespace")
            self.fastboot_bin = fb
        elif "WINSHENG_FASTBOOT" in os.environ:
            fb = os.environ["WINSHENG_FASTBOOT"].strip()
            if not fb:
                raise ValueError("WINSHENG_FASTBOOT environment variable is set but empty/whitespace")
            self.fastboot_bin = fb
        else:
            self.fastboot_bin = "fastboot"

    def run(self, args: list[str], timeout_s: float) -> tuple[int, str, str]:
        if timeout_s <= 0:
            return 124, "", f"deadline expired before running fastboot: {' '.join(args)}"
        try:
            proc = subprocess.run(
                [self.fastboot_bin, *args],
                capture_output=True,
                text=True,
                errors="replace",
                timeout=timeout_s,
                check=False,
            )
            return proc.returncode, proc.stdout or "", proc.stderr or ""
        except FileNotFoundError as exc:
            return 127, "", f"fastboot not found ({self.fastboot_bin}): {exc}"
        except subprocess.TimeoutExpired:
            return 124, "", f"fastboot timed out after {timeout_s:.2f}s: {' '.join(args)}"
        except OSError as exc:
            return 1, "", f"fastboot execution failed ({self.fastboot_bin}): {exc}"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def normalize_slot(raw: str) -> str:
    s = (raw or "").strip().lower()
    if s in ("a", "_a"):
        return "a"
    if s in ("b", "_b"):
        return "b"
    return ""


def fb_getvar_state(
    fb: FastbootRunner,
    serial: str,
    var: str,
    timeout_s: float = GETVAR_TIMEOUT_S,
) -> tuple[VarState, str, str]:
    """Fail-closed 3-state fastboot getvar parser (PRESENT / ABSENT / ERROR).

    Scans the entire response:
      - PRESENT: rc == 0, zero FAILED/host-error lines, exactly one matching line with a single token (no trailing junk).
      - ABSENT : zero host-error lines, zero value lines, exactly ONE FAILED line which matches _REMOTE_ABSENT_PAT.
      - ERROR  : everything else (transport errors, duplicate/contradictory lines, malformed multi-token values, non-absent FAILED).
    """
    if timeout_s <= 0:
        return VarState.ERROR, "", f"deadline expired before getvar {var}"
    rc, stdout, stderr = fb.run(["-s", serial, "getvar", var], timeout_s=timeout_s)
    combined = (stdout + "\n" + stderr).strip()
    if rc < 0 or rc == 124 or rc == 127:
        return VarState.ERROR, "", combined

    pat = re.compile(r"^\s*(?:\(bootloader\)\s*)?" + re.escape(var) + r":\s*([^\r\n]*?)\s*$", re.I)
    absent_pat = _remote_absent_line_pat(var)
    matches: list[str] = []
    failed_lines = 0
    remote_absent_lines = 0
    saw_host_err = False
    saw_malformed_val = False

    for line in combined.splitlines():
        if _HOST_ERR_PAT.search(line):
            saw_host_err = True
        if "failed" in line.lower():
            failed_lines += 1
            if absent_pat.match(line) and not pat.search(line):
                remote_absent_lines += 1
            else:
                saw_malformed_val = True
            continue
        m = pat.search(line)
        if m:
            raw_val = m.group(1).strip()
            toks = raw_val.split()
            if len(toks) != 1 or _HOST_ERR_PAT.search(raw_val) or _REMOTE_ABSENT_PAT.search(raw_val):
                saw_malformed_val = True
            else:
                matches.append(toks[0])

    if saw_host_err or saw_malformed_val:
        return VarState.ERROR, "", combined
    if failed_lines > 0:
        if failed_lines == 1 and remote_absent_lines == 1 and not matches:
            return VarState.ABSENT, "", combined
        return VarState.ERROR, "", combined
    if rc != 0:
        return VarState.ERROR, "", combined
    if len(matches) == 1:
        return VarState.PRESENT, matches[0], combined
    return VarState.ERROR, "", combined


def fb_get_hex_size(
    fb: FastbootRunner,
    serial: str,
    part: str,
    timeout_s: float = GETVAR_TIMEOUT_S,
) -> tuple[VarState, int, str]:
    st, val, raw = fb_getvar_state(fb, serial, f"partition-size:{part}", timeout_s=timeout_s)
    if st != VarState.PRESENT:
        return st, 0, raw
    try:
        sz = gen_dual_gpt.parse_size_bytes(val, fastboot_hex=True)
    except ValueError as exc:
        return VarState.ERROR, 0, f"Malformed hex size for {part!r}: {val!r} ({exc})"
    if sz == 0:
        # Never treat a 0x0 partition-size response as ABSENT without explicit remote variable-not-found!
        return VarState.ERROR, 0, f"Unexpected zero partition-size for {part!r} ({val!r})"
    return VarState.PRESENT, sz, raw


def check_getvar_all_no_foreign_parts(
    fb: FastbootRunner,
    serial: str,
    *,
    allow_dual: bool,
) -> dict[str, int]:
    """Query 'fastboot getvar all' to catch foreign partitions and return parsed partition sizes for cross-checking."""
    rc, stdout, stderr = fb.run(["-s", serial, "getvar", "all"], timeout_s=GETVAR_TIMEOUT_S)
    combined = (stdout + "\n" + stderr).strip()
    if rc < 0 or rc == 124 or rc == 127 or _HOST_ERR_PAT.search(combined):
        raise RuntimeError(f"Fastboot transport error during 'getvar all' (rc={rc}): {combined}")
    # AOSP fastboot can print FAILED while still exiting 0 — inspect lines unconditionally!
    part_re = re.compile(r"^\s*(?:\(bootloader\)\s*)?partition-size:([^:]+):\s*([^\r\n]+?)\s*$", re.I)
    failed_lines = [ln for ln in combined.splitlines() if "failed" in ln.lower()]
    has_part_lines = any("partition-size:" in ln.lower() for ln in combined.splitlines())
    if failed_lines:
        if len(failed_lines) == 1 and _remote_absent_line_pat("all").match(failed_lines[0]) and not has_part_lines and rc != 0:
            return {}
        raise RuntimeError(f"'fastboot getvar all' reported failure (rc={rc}): {combined}")
    if rc != 0:
        raise RuntimeError(f"'fastboot getvar all' failed unexpectedly (rc={rc}): {combined}")

    allowed_names = OFFICIAL_LUN0_NAMES | KNOWN_STOCK_NON_LUN0_NAMES
    if allow_dual:
        allowed_names |= set(DUAL_PART_NAMES)
    parsed_sizes: dict[str, int] = {}
    for line in combined.splitlines():
        m = part_re.match(line)
        if not m:
            if "partition-size:" in line.lower():
                raise RuntimeError(f"Malformed/truncated partition-size line in getvar all: {line!r}")
            continue
        pname = m.group(1).strip()
        pval = m.group(2).strip()
        if len(pval.split()) != 1:
            raise RuntimeError(f"Malformed partition-size line in getvar all: {line!r}")
        try:
            psz = gen_dual_gpt.parse_size_bytes(pval, fastboot_hex=True)
        except ValueError as exc:
            raise RuntimeError(f"Invalid hex size in getvar all for {pname!r}: {pval!r}") from exc
        pl = pname.lower()
        # Each nonzero LUN has its own last_parti. Validate every value above,
        # but there is no single size to cross-check and LUN 0 never uses it.
        if pl == "last_parti":
            continue
        if pl in parsed_sizes and parsed_sizes[pl] != psz:
            raise RuntimeError(
                f"Conflicting duplicate partition-size for '{pname}' in getvar all: "
                f"{parsed_sizes[pl]:#x} vs {psz:#x}!"
            )
        parsed_sizes[pl] = psz
        if not allow_dual and pl in DUAL_PART_NAMES:
            raise RuntimeError(f"Detected existing Dual-Boot partition '{pname}' ({psz:#x} B) in getvar all!")
        if pl in FOREIGN_PART_NAMES:
            raise RuntimeError(f"Detected foreign partition '{pname}' ({psz:#x} B) in getvar all!")
        if pl not in allowed_names and psz >= 64 * 1024 * 1024:
            raise RuntimeError(
                f"Detected unrecognized large partition '{pname}' ({psz / (1024**2):.1f} MiB) in getvar all! "
                "Refusing to assume stock LUN 0 geometry on a custom-partitioned device."
            )
    return parsed_sizes


def _cross_check_getvar_all(
    all_sizes: dict[str, int],
    expected: dict[str, int],
    context: str,
) -> None:
    """Fail closed if 'getvar all' and individual 'getvar partition-size:<name>' disagree on any partition size."""
    if not all_sizes:
        return
    for name, indiv_sz in expected.items():
        pl = name.lower()
        if pl in all_sizes and all_sizes[pl] != indiv_sz:
            raise RuntimeError(
                f"Conflicting partition-size for '{name}' during {context}: "
                f"individual getvar={indiv_sz:#x} B != getvar all={all_sizes[pl]:#x} B! "
                "Refusing to generate or verify GPT from contradictory Fastboot evidence."
            )


def wait_single_fastboot(
    fb: FastbootRunner,
    max_wait_s: float = INITIAL_WAIT_DEADLINE_S,
    sleep_fn=time.sleep,
    clock_fn=time.monotonic,
) -> str:
    """Wait (with bounded deadline) for a SINGLE fastboot device; abort on >1 devices or enumeration errors."""
    deadline = (clock_fn() + max_wait_s) if max_wait_s > 0 else None
    while True:
        rem = (deadline - clock_fn()) if deadline is not None else DEVICES_TIMEOUT_S
        if deadline is not None and rem <= 0:
            raise RuntimeError(f"Timed out after {max_wait_s:.0f}s waiting for a single fastboot device.")
        rc, stdout, stderr = fb.run(["devices"], timeout_s=min(DEVICES_TIMEOUT_S, rem))
        if rc != 0:
            raise RuntimeError(f"'fastboot devices' failed (rc={rc}): {(stderr or stdout).strip()}")
        serials: list[str] = []
        for line in stdout.splitlines():
            parts = line.split()
            if len(parts) >= 2 and parts[1].lower() == "fastboot":
                serials.append(parts[0])
        if len(serials) == 1:
            return serials[0]
        if len(serials) > 1:
            raise RuntimeError(
                f"Detected {len(serials)} fastboot devices ({', '.join(serials)})! "
                "Disconnect all other devices so ONLY Xiaomi Pad 6S Pro (sheng) is attached."
            )
        if deadline is not None:
            rem_after = deadline - clock_fn()
            if rem_after <= 0:
                raise RuntimeError(f"Timed out after {max_wait_s:.0f}s waiting for a single fastboot device.")
            sleep_fn(min(1.0, rem_after))
        else:
            sleep_fn(1.0)


def verify_bootloader_sheng(
    fb: FastbootRunner,
    serial: str,
    deadline: float | None = None,
    clock_fn=time.monotonic,
) -> None:
    def _rem() -> float:
        if deadline is None:
            return GETVAR_TIMEOUT_S
        r = deadline - clock_fn()
        if r <= 0:
            raise RuntimeError("Monotonic deadline expired while verifying bootloader state!")
        return min(GETVAR_TIMEOUT_S, r)

    st_usr, val_usr, raw_usr = fb_getvar_state(fb, serial, "is-userspace", timeout_s=_rem())
    if st_usr == VarState.PRESENT:
        if val_usr.lower() != "no":
            raise RuntimeError(
                f"Device is NOT in ABL bootloader Fastboot (is-userspace={val_usr!r}, expected 'no' or absent)! "
                "Run 'fastboot reboot bootloader' first."
            )
    elif st_usr != VarState.ABSENT:
        raise RuntimeError(f"Failed verifying ABL bootloader mode via is-userspace (state={st_usr.value}): {raw_usr}")

    st_p, prod, raw_p = fb_getvar_state(fb, serial, "product", timeout_s=_rem())
    if st_p != VarState.PRESENT or prod.lower() != "sheng":
        raise RuntimeError(
            f"Refusing to touch device '{serial}': product={prod!r} (state={st_p.value}, expected 'sheng'). "
            f"Details: {raw_p}"
        )
    st_u, unl, raw_u = fb_getvar_state(fb, serial, "unlocked", timeout_s=_rem())
    if st_u != VarState.PRESENT or unl.lower() != "yes":
        raise RuntimeError(
            f"Refusing to touch device '{serial}': bootloader unlocked={unl!r} (state={st_u.value}, expected 'yes'). "
            f"Details: {raw_u}"
        )


def wait_fastboot_reboot_ready(
    fb: FastbootRunner,
    serial: str,
    deadline_s: float = REBOOT_WAIT_DEADLINE_S,
    sleep_fn=time.sleep,
    clock_fn=time.monotonic,
) -> None:
    """Wait with strict monotonic deadline (clamping every subprocess call) after 'fastboot reboot bootloader'."""
    deadline = clock_fn() + deadline_s
    init_sleep = min(4.0, max(0.0, deadline - clock_fn()))
    if init_sleep > 0:
        sleep_fn(init_sleep)
    while True:
        rem = deadline - clock_fn()
        if rem <= 0:
            break
        st_p, prod, _ = fb_getvar_state(fb, serial, "product", timeout_s=min(GETVAR_TIMEOUT_S, rem))
        if st_p == VarState.PRESENT and prod.lower() == "sheng":
            verify_bootloader_sheng(fb, serial, deadline=deadline, clock_fn=clock_fn)
            return
        rem_after = deadline - clock_fn()
        if rem_after <= 0:
            break
        sleep_fn(min(1.0, rem_after))
    raise RuntimeError(
        f"Timed out after {deadline_s:.0f}s waiting for Xiaomi Pad 6S Pro (sheng) to return to ABL Fastboot!"
    )


def verify_official_anchors(fb: FastbootRunner, serial: str) -> dict[str, int]:
    """Verify key LUN 0 partitions 1..28 match official OS3.0.303.0 sizes exactly."""
    observed: dict[str, int] = {}
    for name, expected_bytes in gen_dual_gpt.OFFICIAL_ANCHOR_SIZES.items():
        st, sz, raw = fb_get_hex_size(fb, serial, name)
        if st != VarState.PRESENT:
            raise RuntimeError(
                f"Failed to verify official LUN 0 partition '{name}' (state={st.value}): {raw}"
            )
        if sz != expected_bytes:
            raise RuntimeError(
                f"Official LUN 0 partition '{name}' size mismatch: got {sz:#x} B, expected {expected_bytes:#x} B. "
                "Refusing to overwrite LUN 0 GPT on an unrecognized firmware/partition layout!"
            )
        observed[name] = sz
    return observed


def preflight_fresh_dual_repartition(fb: FastbootRunner, serial: str) -> int:
    """Ensure device is on clean stock 29-partition LUN 0 before fresh dual-boot repartitioning (P0-2, R3-#3, R6-#4)."""
    anchors = verify_official_anchors(fb, serial)
    all_sizes = check_getvar_all_no_foreign_parts(fb, serial, allow_dual=False)
    for part in (*DUAL_PART_NAMES, *FOREIGN_PART_NAMES):
        st, sz, raw = fb_get_hex_size(fb, serial, part)
        if st == VarState.ERROR:
            raise RuntimeError(f"Fastboot query error checking '{part}' before fresh repartition: {raw}")
        if st == VarState.PRESENT:
            raise RuntimeError(
                f"Refusing fresh dual-boot repartition: partition '{part}' ({sz:#x} B) ALREADY exists on LUN 0! "
                "Re-shrinking an already-shrunk userdata would corrupt LUN 0 geometry. "
                "Pass '--repartition no' to reinstall on existing Dual-Boot, or run '--restore-android' first."
            )
    st_u, udata_sz, raw_u = fb_get_hex_size(fb, serial, "userdata")
    if st_u != VarState.PRESENT:
        raise RuntimeError(f"Could not read valid stock partition-size:userdata (state={st_u.value}): {raw_u}")
    if not (gen_dual_gpt.MIN_STOCK_USERDATA_BYTES <= udata_sz <= gen_dual_gpt.MAX_STOCK_USERDATA_BYTES):
        raise RuntimeError(
            f"Stock partition-size:userdata ({udata_sz:#x} B) is outside expected sheng LUN 0 range!"
        )
    _cross_check_getvar_all(all_sizes, {**anchors, "userdata": udata_sz}, "fresh dual-boot preflight")
    return udata_sz


def verify_mode_partitions(
    fb: FastbootRunner,
    serial: str,
    mode: str,
    expected_win_gb: int | None = None,
    expected_total_userdata: int | None = None,
) -> None:
    """Fail-closed partition layout & geometry verification for dual or single install/update (P0-3, P0-4, R3-#6, R4-#6, R6-#4)."""
    if mode == "dual":
        anchors = verify_official_anchors(fb, serial)
        all_sizes = check_getvar_all_no_foreign_parts(fb, serial, allow_dual=True)
        sizes: dict[str, int] = {}
        for p in (*DUAL_PART_NAMES, "userdata"):
            st, sz, raw = fb_get_hex_size(fb, serial, p)
            if st != VarState.PRESENT:
                raise RuntimeError(f"Required Dual-Boot partition '{p}' not verified (state={st.value}): {raw}")
            sizes[p] = sz
        _cross_check_getvar_all(all_sizes, {**anchors, **sizes}, "dual-boot verification")
        # Validate full SharkyWoA Dual-Boot geometry (rejects impossible sizes like 0x1!)
        computed_total = gen_dual_gpt.compute_stock_userdata_bytes(
            userdata_bytes=sizes["userdata"],
            winesp_bytes=sizes["winesp"],
            winstage_bytes=sizes["winstage"],
            win11_bytes=sizes["win11"],
            super_bytes=anchors["super"],
        )
        if expected_total_userdata is not None and computed_total != expected_total_userdata:
            tail_delta = expected_total_userdata - computed_total
            # Xiaomi ABL on 256 GB sheng places the backup GPT entry array at N-7 (2 extra 4 KiB
            # sectors = 8192 B beyond standard N-5), trimming only the trailing win11 partition.
            abl_n7_ok = (
                tail_delta == 8192
                and sizes["winesp"] == 300 * 1024 * 1024
                and (expected_win_gb is None or (sizes["win11"] // (1024 ** 3)) == expected_win_gb)
            )
            if abl_n7_ok:
                print(
                    f"[INFO] Accepted exact 8192 B (2x 4 KiB) ABL N-7 backup GPT tail reservation "
                    f"on LUN 0 (sum={computed_total:#x} B, stock={expected_total_userdata:#x} B).",
                    flush=True,
                )
            else:
                raise RuntimeError(
                    f"Post-repartition total LUN 0 capacity mismatch: sum(userdata+winesp+winstage+win11)={computed_total:#x} B "
                    f"!= pre-repartition stock userdata={expected_total_userdata:#x} B! Refusing userdata erase."
                )
        if expected_win_gb is not None:
            if sizes["winesp"] != 300 * 1024 * 1024:
                raise RuntimeError(f"Post-repartition winesp size mismatch: {sizes['winesp']:#x} != 300 MiB")
            actual_win_gb = sizes["win11"] // (1024 ** 3)
            if actual_win_gb != expected_win_gb:
                raise RuntimeError(
                    f"Post-repartition win11 size mismatch: got {actual_win_gb} GiB ({sizes['win11']:#x} B), "
                    f"expected {expected_win_gb} GiB!"
                )
        print(
            f"[OK] Verified Dual-Boot layout: userdata={sizes['userdata']:#x}, "
            f"winesp={sizes['winesp']:#x}, winstage={sizes['winstage']:#x}, win11={sizes['win11']:#x}",
            flush=True,
        )
    elif mode == "single":
        anchors = verify_official_anchors(fb, serial)
        all_sizes = check_getvar_all_no_foreign_parts(fb, serial, allow_dual=False)
        for p in (*DUAL_PART_NAMES, *FOREIGN_PART_NAMES):
            st, sz, raw = fb_get_hex_size(fb, serial, p)
            if st == VarState.ERROR:
                raise RuntimeError(
                    f"Fastboot query failed checking '{p}' before Single-Boot operation (fail-closed): {raw}"
                )
            if st == VarState.PRESENT:
                raise RuntimeError(
                    f"Refusing Single-Boot operation: Dual-Boot/extra partition '{p}' ({sz:#x} B) exists! "
                    "Continuing in Single-Boot mode would erase Android 'super' and 'rescue'. Use Dual-Boot mode instead."
                )
        st_u, udata_sz, raw_u = fb_get_hex_size(fb, serial, "userdata")
        if st_u != VarState.PRESENT:
            raise RuntimeError(f"Could not read valid partition-size:userdata for Single-Boot (state={st_u.value}): {raw_u}")
        if not (gen_dual_gpt.MIN_STOCK_USERDATA_BYTES <= udata_sz <= gen_dual_gpt.MAX_STOCK_USERDATA_BYTES):
            raise RuntimeError(
                f"Single-Boot partition-size:userdata ({udata_sz:#x} B) is outside expected sheng LUN 0 range!"
            )
        _cross_check_getvar_all(all_sizes, {**anchors, "userdata": udata_sz}, "single-boot verification")
    else:
        raise ValueError(f"Invalid mode {mode!r}")


def _strip_user_path(raw: str) -> str:
    s = (raw or "").strip()
    while len(s) >= 2 and ((s[0] == '"' and s[-1] == '"') or (s[0] == "'" and s[-1] == "'")):
        s = s[1:-1].strip()
    return s


def _run_checked_fastboot(fb: FastbootRunner, args: list[str], timeout_s: float, desc: str) -> None:
    rc, stdout, stderr = fb.run(args, timeout_s=timeout_s)
    if stdout.strip():
        print(stdout.strip(), flush=True)
    if stderr.strip():
        print(stderr.strip(), flush=True)
    if rc != 0:
        raise RuntimeError(f"Fastboot command failed during {desc} (rc={rc}): fastboot {' '.join(args)}")


def run_restore(
    *,
    work_dir: Path,
    boot_restore: str | None,
    stock_boot: str | None,
    backup_gpt: str | None,
    wipe_userdata: str | None,
    non_interactive: bool,
    dry_run: bool,
    fb: FastbootRunner | None = None,
    input_fn=input,
    sleep_fn=time.sleep,
    clock_fn=time.monotonic,
) -> int:
    # Reject explicit empty/whitespace CLI strings (P1-10)
    if boot_restore is not None and not boot_restore.strip():
        raise ValueError("--boot-restore cannot be empty/whitespace")
    if stock_boot is not None and not _strip_user_path(stock_boot):
        raise ValueError("--stock-boot cannot be empty/whitespace")
    if backup_gpt is not None and not _strip_user_path(backup_gpt):
        raise ValueError("--backup-gpt cannot be empty/whitespace")
    if wipe_userdata is not None and not wipe_userdata.strip():
        raise ValueError("--wipe-userdata cannot be empty/whitespace")

    br_val = (boot_restore or "").strip().lower()
    sb_val = _strip_user_path(stock_boot or "")
    bg_val = _strip_user_path(backup_gpt or "")
    wu_val = (wipe_userdata or "").strip().lower()

    if sb_val and not br_val:
        br_val = "flash"

    if not non_interactive:
        if not br_val:
            print("", flush=True)
            print("Select boot partition restoration:", flush=True)
            print("  1) Keep current boot_a/boot_b unchanged (default; stays in Fastboot after GPT restore)", flush=True)
            print("  2) Switch active A/B slot back (Legacy 2-slot mode: switch UEFI slot -> verified bootable HyperOS slot)", flush=True)
            print("  3) Flash stock HyperOS boot.img to active slot (removes Single-Slot Sharky Boot Menu)", flush=True)
            choice = input_fn("Enter choice [1/2/3] (default 1): ").strip() or "1"
            if choice == "1":
                br_val = "keep"
            elif choice == "2":
                br_val = "switch-slot"
            elif choice == "3":
                br_val = "flash"
            else:
                print(f"[ERROR] Invalid choice {choice!r}. Enter 1, 2, or 3.", flush=True)
                return 1

        if br_val == "flash" and not sb_val:
            sb_val = _strip_user_path(
                input_fn("Enter full path to stock HyperOS boot.img matching your tablet ROM: ")
            )

        if not wu_val:
            print("", flush=True)
            print("Erase Android userdata + metadata after restoring full-disk GPT?", flush=True)
            print("  N (default): Preserve existing Android data (Factory Reset in HyperOS later to expand F2FS capacity)", flush=True)
            print("  Y          : Erase userdata + metadata (HyperOS formats full restored capacity on first boot)", flush=True)
            wu = (input_fn("Erase Android userdata + metadata? [y/N] (default N): ").strip() or "N").lower()
            if wu in ("y", "yes"):
                wu_val = "yes"
            elif wu in ("n", "no"):
                wu_val = "no"
            else:
                print(f"[ERROR] Invalid choice {wu!r}. Enter Y or N.", flush=True)
                return 1
        elif wu_val == "yes":
            print("", flush=True)
            print("[WARNING] --wipe-userdata yes will ERASE ALL Android user data (userdata + metadata)!", flush=True)
            wu_conf = (input_fn("Confirm erasing ALL Android userdata + metadata? [y/N] (default N): ").strip() or "N").lower()
            if wu_conf in ("n", "no"):
                print("[ABORT] Userdata erase cancelled. Device was NOT modified.", flush=True)
                return 1
            if wu_conf not in ("y", "yes"):
                print(f"[ERROR] Invalid choice {wu_conf!r}. Enter Y or N.", flush=True)
                return 1

    br_val = br_val or "keep"
    if br_val not in ("keep", "switch-slot", "flash"):
        print(f"[ERROR] Invalid --boot-restore {br_val!r} (expected 'keep', 'switch-slot', or 'flash').", flush=True)
        return 1
    if br_val != "flash" and sb_val:
        print(f"[ERROR] --stock-boot requires --boot-restore flash (got --boot-restore={br_val!r}).", flush=True)
        return 1

    wu_val = wu_val or "no"
    if wu_val not in ("yes", "no"):
        print(f"[ERROR] Invalid --wipe-userdata {wu_val!r} (expected 'yes' or 'no').", flush=True)
        return 1

    work_dir.mkdir(parents=True, exist_ok=True)
    run_tmp = Path(tempfile.mkdtemp(prefix="winsheng_restore_", dir=str(work_dir)))
    try:
        # 1. Snapshot + strictly validate optional --stock-boot and --backup-gpt into per-run private directory
        boot_snapshot: Path | None = None
        boot_snapshot_sha256 = ""
        boot_info: dict | None = None
        if br_val == "flash":
            if not sb_val:
                print("[ERROR] Stock HyperOS boot.img path is required when --boot-restore=flash.", flush=True)
                return 1
            src_boot = Path(sb_val).expanduser().resolve()
            if not src_boot.is_file():
                print(f"[ERROR] Stock boot image not found: {src_boot}", flush=True)
                return 1
            boot_snapshot = run_tmp / "stock_boot_snapshot.img"
            shutil.copy2(src_boot, boot_snapshot)
            boot_bytes = boot_snapshot.read_bytes()
            boot_info = patch_dualboot.validate_stock_boot_bytes(boot_bytes)
            boot_snapshot_sha256 = hashlib.sha256(boot_bytes).hexdigest()
            print(
                f"[OK] Structurally validated & snapshotted Android ARM64 boot v4 image: {src_boot.name} "
                f"(size={boot_info['file_size']} B, comp={boot_info['kernel_compression']}, sha256={boot_snapshot_sha256[:16]}...)",
                flush=True,
            )
            print("     IMPORTANT: Confirm this boot.img comes from the exact HyperOS ROM version installed on your tablet.", flush=True)

        gpt_to_flash = run_tmp / "gpt_both0_stock.bin"
        backup_gpt_udata_bytes: int | None = None
        gpt_sha256 = ""
        if bg_val:
            src_gpt = Path(bg_val).expanduser().resolve()
            if not src_gpt.is_file():
                print(f"[ERROR] Backup GPT file not found: {src_gpt}", flush=True)
                return 1
            # Copy directly to final flash target, validate exact bytes, and hash immediately (P1-4)
            shutil.copy2(src_gpt, gpt_to_flash)
            bg_bytes = gpt_to_flash.read_bytes()
            backup_gpt_udata_bytes = gen_dual_gpt.validate_backup_stock_gpt(bg_bytes)
            gpt_sha256 = hashlib.sha256(bg_bytes).hexdigest()
            print(
                f"[OK] Validated & snapshotted backup stock GPT: {src_gpt.name} "
                f"(userdata={backup_gpt_udata_bytes / (1024**3):.2f} GiB / 0x{backup_gpt_udata_bytes:x}, sha256={gpt_sha256[:16]}...)",
                flush=True,
            )

        print("", flush=True)
        print("========================================================================", flush=True)
        print("  WARNING: Restore Stock Single-Boot Android (Xiaomi Pad 6S Pro / sheng)", flush=True)
        print("========================================================================", flush=True)
        print("  - ALL Windows 11 partitions (winesp, winstage, win11) and Windows data", flush=True)
        print("    will be REMOVED from LUN 0 GPT and reclaimed into Android 'userdata'!", flush=True)
        print("  - Only supports confirmed SharkyWoA Dual-Boot layouts (all 3 Dual-Boot", flush=True)
        print("    partitions present + 5 official LUN 0 anchor partitions verified).", flush=True)
        print("  - Single-Boot Windows (which overwrote Android 'super') is REJECTED;", flush=True)
        print("    flash an official Xiaomi HyperOS Fastboot ROM via MiFlash instead.", flush=True)
        if br_val == "keep":
            print("  - NOTE (--boot-restore=keep): boot_a/boot_b will NOT be modified.", flush=True)
            print("    If Legacy 2-Slot UEFI or Single-Slot Sharky Boot Menu is installed,", flush=True)
            print("    it will remain active until you switch slots or flash stock boot.img.", flush=True)
        print("------------------------------------------------------------------------", flush=True)
        print("  Action        : restore-android (Restore Stock Single-Boot Android)", flush=True)
        br_desc = f"{br_val} ({sb_val})" if br_val == "flash" else br_val
        print(f"  Boot Restore  : {br_desc}", flush=True)
        if bg_val:
            print(f"  Backup GPT    : {bg_val}", flush=True)
        print(f"  Wipe Userdata : {wu_val}", flush=True)
        if dry_run:
            print("  Dry-Run       : YES (no device flashing)", flush=True)
        print("========================================================================", flush=True)
        print("", flush=True)

        if dry_run:
            dry_gpt = run_tmp / "gpt_both0_stock_dryrun.bin"
            dry_exp = run_tmp / "expected_userdata_bytes_dryrun.txt"
            total_b = gen_dual_gpt.compute_stock_userdata_bytes(
                userdata_bytes=0x20000C0000,
                winesp_bytes=0x12C00000,
                winstage_bytes=0x240000000,
                win11_bytes=0x1000001000,
                super_bytes=gen_dual_gpt.EXPECTED_SUPER_BYTES,
            )
            gen_dual_gpt.build_stock_gpt_both0(total_b, dry_gpt, expected_size_out=dry_exp)
            if gen_dual_gpt.validate_backup_stock_gpt(dry_gpt.read_bytes()) != total_b:
                raise RuntimeError("Dry-run stock GPT failed validation!")
            print("[DRY-RUN] Verified restore-android stock GPT generator & preflight options. Skipping device flashing.", flush=True)
            return 0

        if not non_interactive:
            if wu_val == "yes":
                confirm = input_fn(
                    "Type RESTORE-AND-WIPE to permanently remove Dual-Boot Windows partitions AND ERASE Android userdata + metadata: "
                ).strip()
                if confirm != "RESTORE-AND-WIPE":
                    print("[ABORT] Confirmation did not match 'RESTORE-AND-WIPE'. Device was NOT modified.", flush=True)
                    return 1
            else:
                confirm = input_fn("Type RESTORE to permanently remove Dual-Boot Windows partitions and continue: ").strip()
                if confirm != "RESTORE":
                    print("[ABORT] Confirmation did not match 'RESTORE'. Device was NOT modified.", flush=True)
                    return 1

        # 2. Fastboot single-device + bootloader + unlock verification
        if fb is None:
            fb = FastbootRunner()
        print("[1/5] Waiting for a SINGLE Xiaomi Pad 6S Pro (sheng) in ABL Fastboot mode...", flush=True)
        serial = wait_single_fastboot(fb, sleep_fn=sleep_fn, clock_fn=clock_fn)
        print(f"[OK] Detected single fastboot device: {serial}", flush=True)
        verify_bootloader_sheng(fb, serial, clock_fn=clock_fn)
        print(f"[OK] Verified target device: serial={serial}, product=sheng, unlocked=yes, bootloader=ABL", flush=True)

        # 3. Complete preflight BEFORE any destructive operation
        print("[2/5] Running strict preflight checks (LUN 0 layout + boot slot health)...", flush=True)
        anchors = verify_official_anchors(fb, serial)
        print(
            "[OK] Verified official LUN 0 anchor partitions: "
            + ", ".join(f"{k}={v:#x}" for k, v in anchors.items()),
            flush=True,
        )
        pre_all_sizes = check_getvar_all_no_foreign_parts(fb, serial, allow_dual=True)

        for fpart in FOREIGN_PART_NAMES:
            st_f, sz_f, raw_f = fb_get_hex_size(fb, serial, fpart)
            if st_f == VarState.ERROR:
                raise RuntimeError(f"Fastboot query error while checking partition '{fpart}': {raw_f}")
            if st_f == VarState.PRESENT:
                raise RuntimeError(
                    f"Detected non-SharkyWoA partition '{fpart}' ({sz_f:#x} B). "
                    "Refusing to overwrite LUN 0 GPT on an unrecognized layout! Use an official HyperOS Fastboot ROM."
                )

        dual_sizes: dict[str, int] = {}
        dual_absent: list[str] = []
        for dpart in DUAL_PART_NAMES:
            st_d, sz_d, raw_d = fb_get_hex_size(fb, serial, dpart)
            if st_d == VarState.ERROR:
                raise RuntimeError(
                    f"Ambiguous/failed fastboot query for '{dpart}' (state=ERROR). "
                    f"Aborting without touching device! Details: {raw_d}"
                )
            if st_d == VarState.PRESENT:
                dual_sizes[dpart] = sz_d
            else:
                dual_absent.append(dpart)

        if len(dual_sizes) == 0:
            raise RuntimeError(
                "No SharkyWoA Dual-Boot partitions (winesp/winstage/win11) detected on LUN 0! "
                "Refusing all destructive operations (GPT / userdata / boot) for safety:\n"
                "  - If you installed Single-Boot Windows (--mode single), Android 'super' was overwritten with WinPE;\n"
                "    you MUST flash an official Xiaomi HyperOS Fastboot ROM (flash_all / MiFlash) to restore Android.\n"
                "  - If LUN 0 is already stock Android and you only want to flash boot.img or switch slot,\n"
                "    run 'fastboot flash boot_<slot> <stock_boot.img>' or 'fastboot set_active <slot>' directly."
            )
        if len(dual_sizes) != 3:
            raise RuntimeError(
                f"Partial Dual-Boot partition table detected (present={sorted(dual_sizes)}, absent={dual_absent})! "
                "Refusing to overwrite partition:0 because full LUN 0 capacity cannot be safely verified. "
                "Flash an official Xiaomi HyperOS Fastboot ROM (flash_all / MiFlash) instead."
            )

        st_u, udata_sz, raw_u = fb_get_hex_size(fb, serial, "userdata")
        if st_u != VarState.PRESENT:
            raise RuntimeError(f"Could not read valid partition-size:userdata (state={st_u.value}): {raw_u}")
        _cross_check_getvar_all(
            pre_all_sizes,
            {**anchors, **dual_sizes, "userdata": udata_sz},
            "restore-android preflight",
        )

        print(
            f"[OK] Confirmed SharkyWoA Dual-Boot layout: userdata={udata_sz:#x}, "
            f"winesp={dual_sizes['winesp']:#x}, winstage={dual_sizes['winstage']:#x}, win11={dual_sizes['win11']:#x}",
            flush=True,
        )

        expected_udata_bytes = gen_dual_gpt.compute_stock_userdata_bytes(
            userdata_bytes=udata_sz,
            winesp_bytes=dual_sizes["winesp"],
            winstage_bytes=dual_sizes["winstage"],
            win11_bytes=dual_sizes["win11"],
            super_bytes=anchors["super"],
        )

        if backup_gpt_udata_bytes is not None:
            if backup_gpt_udata_bytes != expected_udata_bytes:
                raise RuntimeError(
                    f"Supplied --backup-gpt userdata size ({backup_gpt_udata_bytes:#x} B) does not match "
                    f"computed LUN 0 capacity ({expected_udata_bytes:#x} B)! Refusing to flash mismatched GPT."
                )
            print("[OK] Using strictly validated --backup-gpt snapshot matching LUN 0 capacity.", flush=True)
        else:
            gen_dual_gpt.build_stock_gpt_both0(expected_udata_bytes, gpt_to_flash)
            gen_bytes = gpt_to_flash.read_bytes()
            if gen_dual_gpt.validate_backup_stock_gpt(gen_bytes) != expected_udata_bytes:
                raise RuntimeError("Generated stock GPT failed internal readback validation!")
            gpt_sha256 = hashlib.sha256(gen_bytes).hexdigest()

        # Boot slot preflight BEFORE modifying GPT (fail-closed!)
        st_slot, raw_slot, raw_slot_out = fb_getvar_state(fb, serial, "current-slot")
        cur_slot = normalize_slot(raw_slot) if st_slot == VarState.PRESENT else ""
        other_slot = ("b" if cur_slot == "a" else "a") if cur_slot else ""
        if br_val in ("flash", "switch-slot") and not cur_slot:
            raise RuntimeError(
                f"Cannot determine active A/B boot slot before GPT modification "
                f"(state={st_slot.value}, raw={raw_slot!r}, details={raw_slot_out}). Aborting safely!"
            )

        if br_val == "flash":
            assert boot_snapshot is not None and boot_info is not None
            boot_part = f"boot_{cur_slot}"
            st_bp, bp_sz, raw_bp = fb_get_hex_size(fb, serial, boot_part)
            if st_bp != VarState.PRESENT:
                raise RuntimeError(f"Could not read partition-size:{boot_part} (state={st_bp.value}): {raw_bp}")
            if boot_info["file_size"] > bp_sz:
                raise RuntimeError(
                    f"Stock boot image ({boot_info['file_size']} B) exceeds target {boot_part} capacity ({bp_sz} B)!"
                )
            _cross_check_getvar_all(pre_all_sizes, {boot_part: bp_sz}, "restore-android boot preflight")
            print(f"[OK] Boot preflight: {boot_part} capacity={bp_sz:#x} B >= stock image {boot_info['file_size']:#x} B", flush=True)
        elif br_val == "switch-slot":
            # Fail-closed slot-unbootable check (P1-2): MUST explicitly report PRESENT + 'no'!
            st_unb, val_unb, raw_unb = fb_getvar_state(fb, serial, f"slot-unbootable:{other_slot}")
            if st_unb != VarState.PRESENT or val_unb.lower() != "no":
                raise RuntimeError(
                    f"Target slot '{other_slot}' did not confirm slot-unbootable=no "
                    f"(state={st_unb.value}, value={val_unb!r}, details={raw_unb})! "
                    "Refusing --boot-restore=switch-slot before touching GPT. Use --stock-boot <boot.img> instead."
                )
            st_suc, val_suc, _ = fb_getvar_state(fb, serial, f"slot-successful:{other_slot}")
            if st_suc == VarState.PRESENT and val_suc.lower() == "no":
                print(
                    f"[WARN] Target slot '{other_slot}' reports slot-successful=no (may be an unverified OTA slot).",
                    flush=True,
                )
            print(f"[OK] Boot preflight: current-slot={cur_slot}, target switch slot={other_slot} confirmed bootable.", flush=True)
        else:
            print(f"[OK] Boot preflight: --boot-restore=keep (current-slot={cur_slot or 'unknown'}, will not modify boot).", flush=True)

        # 4. Flash Stock 29-partition LUN 0 GPT (NO pre-flash destructive erase!)
        print("[3/5] Flashing Stock 29-partition Single-Boot Android GPT (partition:0)...", flush=True)
        if sha256_file(gpt_to_flash) != gpt_sha256:
            raise RuntimeError("GPT snapshot integrity mismatch before flash! Aborting.")
        _run_checked_fastboot(fb, ["-s", serial, "flash", "partition:0", str(gpt_to_flash)], FLASH_TIMEOUT_S, "flash partition:0")
        _run_checked_fastboot(fb, ["-s", serial, "reboot", "bootloader"], FLASH_TIMEOUT_S, "reboot bootloader")
        wait_fastboot_reboot_ready(fb, serial, sleep_fn=sleep_fn, clock_fn=clock_fn)

        # Strict post-flash verification BEFORE any userdata erase or boot modification!
        print("[3b/5] Verifying restored Stock 29-partition GPT after bootloader reload...", flush=True)
        post_anchors = verify_official_anchors(fb, serial)
        post_all_sizes = check_getvar_all_no_foreign_parts(fb, serial, allow_dual=False)
        for dpart in DUAL_PART_NAMES:
            st_post, sz_post, raw_post = fb_get_hex_size(fb, serial, dpart)
            if st_post != VarState.ABSENT:
                raise RuntimeError(
                    f"Post-flash verification FAILED: partition '{dpart}' expected ABSENT, "
                    f"got state={st_post.value} (size={sz_post:#x}, details={raw_post})!"
                )
        st_pu, post_udata, raw_pu = fb_get_hex_size(fb, serial, "userdata")
        if st_pu != VarState.PRESENT or post_udata != expected_udata_bytes:
            raise RuntimeError(
                f"Post-flash userdata verification FAILED: state={st_pu.value}, "
                f"actual={post_udata:#x} B != expected={expected_udata_bytes:#x} B ({raw_pu})!"
            )
        _cross_check_getvar_all(
            post_all_sizes,
            {**post_anchors, "userdata": post_udata},
            "restore-android post-flash verification",
        )
        print(
            f"[OK] Verified restored Stock LUN 0 GPT: {len(post_anchors)}/5 official anchors intact, "
            f"winesp/winstage/win11 ABSENT, userdata={post_udata / (1024**3):.2f} GiB ({post_udata:#x})!",
            flush=True,
        )

        # 5. Optional userdata + metadata erase (checked individually!)
        if wu_val == "yes":
            print("[4/5] Erasing Android userdata & metadata (--wipe-userdata=yes)...", flush=True)
            _run_checked_fastboot(fb, ["-s", serial, "erase", "userdata"], FLASH_TIMEOUT_S, "erase userdata")
            _run_checked_fastboot(fb, ["-s", serial, "erase", "metadata"], FLASH_TIMEOUT_S, "erase metadata")
        else:
            print("[4/5] Preserving existing Android userdata (--wipe-userdata=no).", flush=True)

        # 6. Boot slot restoration (re-validate current-slot after bootloader reload! P1-3)
        print(f"[5/5] Applying boot restoration (--boot-restore={br_val})...", flush=True)
        if br_val in ("flash", "switch-slot"):
            st_pslot, raw_pslot, raw_pslot_out = fb_getvar_state(fb, serial, "current-slot")
            post_slot = normalize_slot(raw_pslot) if st_pslot == VarState.PRESENT else ""
            if post_slot != cur_slot:
                raise RuntimeError(
                    f"Active A/B boot slot changed unexpectedly after bootloader reload "
                    f"(pre={cur_slot!r}, post={post_slot!r}, state={st_pslot.value}, details={raw_pslot_out})! "
                    "Aborting boot modification so the wrong slot is never touched."
                )

        if br_val == "flash":
            assert boot_snapshot is not None and boot_info is not None
            if sha256_file(boot_snapshot) != boot_snapshot_sha256:
                raise RuntimeError("Stock boot snapshot integrity mismatch before flash! Aborting.")
            target_boot = f"boot_{cur_slot}"
            st_pbp, post_bp_sz, raw_pbp = fb_get_hex_size(fb, serial, target_boot)
            if st_pbp != VarState.PRESENT:
                raise RuntimeError(
                    f"Could not verify post-reboot partition-size:{target_boot} (state={st_pbp.value}): {raw_pbp}"
                )
            if boot_info["file_size"] > post_bp_sz:
                raise RuntimeError(
                    f"Stock boot image ({boot_info['file_size']} B) exceeds post-reboot {target_boot} capacity ({post_bp_sz} B)!"
                )
            _cross_check_getvar_all(post_all_sizes, {target_boot: post_bp_sz}, "restore-android post-reboot boot verification")
            print(f"      Flashing verified stock HyperOS boot image to {target_boot}...", flush=True)
            _run_checked_fastboot(fb, ["-s", serial, "flash", target_boot, str(boot_snapshot)], FLASH_TIMEOUT_S, f"flash {target_boot}")
            print(f"[OK] Restored stock HyperOS boot image on {target_boot}!", flush=True)
            print("[INFO] Rebooting Xiaomi Pad 6S Pro into Android / HyperOS...", flush=True)
            _run_checked_fastboot(fb, ["-s", serial, "reboot"], FLASH_TIMEOUT_S, "reboot")
        elif br_val == "switch-slot":
            print(f"      Switching active A/B slot: {cur_slot} -> {other_slot}...", flush=True)
            _run_checked_fastboot(fb, ["-s", serial, "set_active", other_slot], FLASH_TIMEOUT_S, f"set_active {other_slot}")
            st_ns, new_slot_raw, raw_ns = fb_getvar_state(fb, serial, "current-slot")
            new_slot = normalize_slot(new_slot_raw) if st_ns == VarState.PRESENT else ""
            if new_slot != other_slot:
                raise RuntimeError(
                    f"Post-switch verification FAILED: current-slot={new_slot!r} (expected {other_slot!r}; details={raw_ns})!"
                )
            print(f"[OK] Verified active slot switched to '{other_slot}'!", flush=True)
            print("[INFO] Rebooting Xiaomi Pad 6S Pro into Android / HyperOS...", flush=True)
            _run_checked_fastboot(fb, ["-s", serial, "reboot"], FLASH_TIMEOUT_S, "reboot")
        else:
            print("[INFO] Left boot_a/boot_b unchanged (--boot-restore=keep).", flush=True)
            print("       Device kept in Fastboot mode so you can verify or flash stock boot.img if needed.", flush=True)
            if not non_interactive:
                ans = (input_fn("Reboot into Android now? [y/N] (default N): ").strip() or "N").lower()
                if ans in ("y", "yes"):
                    _run_checked_fastboot(fb, ["-s", serial, "reboot"], FLASH_TIMEOUT_S, "reboot")
                else:
                    print("       Next step: run 'fastboot flash boot_<slot> <stock_boot.img>' (if needed), then 'fastboot reboot'.", flush=True)
            else:
                print("       Next step: run 'fastboot reboot' (or flash stock boot.img first if Dualboot/UEFI was installed).", flush=True)

        print("", flush=True)
        print("[OK] Stock Single-Boot Android restore complete!", flush=True)
        if wu_val == "no":
            print("     Tip: Existing Android data was preserved. If Android Storage still shows the old smaller capacity,", flush=True)
            print("          back up your data and perform a Factory Reset in HyperOS Settings/Recovery to reclaim full disk.", flush=True)
        return 0
    finally:
        shutil.rmtree(run_tmp, ignore_errors=True)


def _build_synthetic_stock_boot() -> bytes:
    import struct
    raw_k = 5 * 1024 * 1024 + 123
    hdr = bytearray(patch_dualboot.SECTOR_SIZE)
    struct.pack_into("<8sIIII", hdr, 0, patch_dualboot.ANDROID_MAGIC, raw_k, 0, 0, 1584)
    struct.pack_into("<I", hdr, 40, 4)
    k = bytearray(patch_dualboot.align_up(raw_k, patch_dualboot.SECTOR_SIZE))
    struct.pack_into("<IIQQQ", k, 0, 0xFA405A4D, 0x14000400, 0, 0x2E00000, 0xA)
    k[0x38:0x3C] = patch_dualboot.ARM64_MAGIC
    struct.pack_into("<I", k, 0x3C, 0x40)
    k[0x40:0x44] = b"PE\x00\x00"
    struct.pack_into("<I", k, 0x1004, 0xD503201F)  # valid ARM64 NOP at branch target +0x1004
    return bytes(hdr) + bytes(k)


def run_self_test() -> None:
    class MockFastboot(FastbootRunner):
        def __init__(self, vars_map: dict[str, tuple[int, str]], post_vars: dict[str, tuple[int, str]] | None = None):
            self.vars_map = dict(vars_map)
            self.post_vars = dict(post_vars) if post_vars is not None else None
            self.rebooted_bl = False
            self.calls: list[list[str]] = []
            self.timeouts: list[float] = []

        def run(self, args: list[str], timeout_s: float) -> tuple[int, str, str]:
            self.calls.append(list(args))
            self.timeouts.append(timeout_s)
            if args == ["devices"]:
                return 0, "SHENG1234\tfastboot\n", ""
            if len(args) >= 4 and args[2] == "getvar":
                var = args[3]
                cur = self.post_vars if (self.rebooted_bl and self.post_vars is not None) else self.vars_map
                if var == "all":
                    if "all" in cur:
                        rc, txt = cur["all"]
                        return rc, "", txt
                    lines = []
                    for k, (krc, ktxt) in cur.items():
                        if krc == 0 and k.startswith("partition-size:"):
                            lines.append(f"(bootloader) {ktxt.strip()}")
                    return 0, "", "\n".join(lines) + "\n"
                if var in cur:
                    rc, txt = cur[var]
                    return rc, "", txt
                return 1, "", f"getvar:{var} FAILED (remote: 'GetVar Variable Not found')\n"
            if len(args) >= 4 and args[2] == "reboot" and args[3] == "bootloader":
                self.rebooted_bl = True
                return 0, "", "Rebooting into bootloader OKAY\n"
            if len(args) >= 4 and args[2] == "set_active":
                slot = args[3]
                cur = self.post_vars if (self.rebooted_bl and self.post_vars is not None) else self.vars_map
                cur["current-slot"] = (0, f"current-slot: _{slot}\n")
                return 0, "", f"Setting current slot to '{slot}' OKAY\n"
            return 0, "", "OKAY\n"

    def make_base_vars() -> dict[str, tuple[int, str]]:
        m: dict[str, tuple[int, str]] = {
            "is-userspace": (0, "is-userspace: no\n"),
            "product": (0, "product: sheng\n"),
            "unlocked": (0, "unlocked: yes\n"),
            "current-slot": (0, "current-slot: _a\n"),
            "slot-unbootable:b": (0, "slot-unbootable:b: no\n"),
            "slot-successful:b": (0, "slot-successful:b: yes\n"),
            "partition-size:boot_a": (0, "partition-size:boot_a: 0xc000000\n"),
            "partition-size:userdata": (0, "partition-size:userdata: 0x20000c0000\n"),
            "partition-size:winesp": (0, "partition-size:winesp: 0x12c00000\n"),
            "partition-size:winstage": (0, "partition-size:winstage: 0x240000000\n"),
            "partition-size:win11": (0, "partition-size:win11: 0x1000001000\n"),
        }
        for name, sz in gen_dual_gpt.OFFICIAL_ANCHOR_SIZES.items():
            m[f"partition-size:{name}"] = (0, f"partition-size:{name}: {sz:#x}\n")
        return m

    # P0-1 & R3-#2 & R3-#4 direct parser adversarial tests
    fb_p0 = MockFastboot({
        "partition-size:win11": (1, "fastboot: error: device 'S' not found\n"),
        "partition-size:winesp": (1, "partition-size:winesp: 0x12c00000\nFAILED (status read failed)\n"),
        "partition-size:winstage": (0, "partition-size:winstage: 0x240000000\npartition-size:winstage: 0x100000000\n"),
        "partition-size:pipe_err": (1, "getvar:partition-size:pipe_err FAILED (remote: 'GetVar Variable Not found')\nFAILED (Write to device failed (Broken pipe))\n"),
        "partition-size:dup_abs": (1, "FAILED (remote: 'GetVar Variable Not found')\nFAILED (remote: 'GetVar Variable Not found')\n"),
        "partition-size:unk_type": (1, "FAILED (remote: 'unknown variable type')\n"),
        "partition-size:zero_sz": (0, "partition-size:zero_sz: 0x0\n"),
        "is-userspace": (0, "is-userspace: no yes\n"),
        "current-slot": (0, "current-slot: a b\n"),
        "slot-unbootable:b": (0, "slot-unbootable:b: no\n  slot-unbootable:b: yes\n"),
    })
    assert fb_getvar_state(fb_p0, "S", "partition-size:win11")[0] == VarState.ERROR
    assert fb_getvar_state(fb_p0, "S", "partition-size:winesp")[0] == VarState.ERROR
    assert fb_getvar_state(fb_p0, "S", "partition-size:winstage")[0] == VarState.ERROR
    assert fb_getvar_state(fb_p0, "S", "partition-size:pipe_err")[0] == VarState.ERROR
    assert fb_getvar_state(fb_p0, "S", "partition-size:dup_abs")[0] == VarState.ERROR
    assert fb_getvar_state(fb_p0, "S", "partition-size:unk_type")[0] == VarState.ERROR
    assert fb_get_hex_size(fb_p0, "S", "zero_sz")[0] == VarState.ERROR
    assert fb_getvar_state(fb_p0, "S", "is-userspace")[0] == VarState.ERROR
    assert fb_getvar_state(fb_p0, "S", "current-slot")[0] == VarState.ERROR
    assert fb_getvar_state(fb_p0, "S", "slot-unbootable:b")[0] == VarState.ERROR
    assert fb_getvar_state(fb_p0, "S", "partition-size:absent_part")[0] == VarState.ABSENT

    # R3-#3 foreign rootfs partition rejected by preflight_fresh_dual_repartition!
    stock_with_rootfs = make_base_vars()
    del stock_with_rootfs["partition-size:winesp"]
    del stock_with_rootfs["partition-size:winstage"]
    del stock_with_rootfs["partition-size:win11"]
    stock_with_rootfs["partition-size:rootfs"] = (0, f"partition-size:rootfs: {96 * 1024**3:#x}\n")
    try:
        preflight_fresh_dual_repartition(MockFastboot(stock_with_rootfs), "SHENG1234")
        raise AssertionError("Should reject 96 GiB foreign rootfs partition!")
    except RuntimeError:
        pass

    # R4-#3 foreign partition with spaces ("Other OS") & FAILED with rc=0 rejected!
    stock_with_spaces = make_base_vars()
    del stock_with_spaces["partition-size:winesp"]
    del stock_with_spaces["partition-size:winstage"]
    del stock_with_spaces["partition-size:win11"]
    stock_with_spaces["partition-size:Other OS"] = (0, f"partition-size:Other OS: {96 * 1024**3:#x}\n")
    try:
        preflight_fresh_dual_repartition(MockFastboot(stock_with_spaces), "SHENG1234")
        raise AssertionError("Should reject 96 GiB 'Other OS' partition with space!")
    except RuntimeError:
        pass
    fb_getvar_all_fail0 = MockFastboot({**stock_with_spaces, "all": (0, "FAILED (status read failed)\n")})
    try:
        check_getvar_all_no_foreign_parts(fb_getvar_all_fail0, "SHENG1234", allow_dual=False)
        raise AssertionError("Should reject getvar all FAILED even when rc==0!")
    except RuntimeError:
        pass
    fb_getvar_all_trunc = MockFastboot({**stock_with_spaces, "all": (1, "(bootloader) partition-size:userdata:\nFAILED (remote: 'GetVar Variable Not found')\n")})
    try:
        check_getvar_all_no_foreign_parts(fb_getvar_all_trunc, "SHENG1234", allow_dual=False)
        raise AssertionError("Should reject truncated partition-size line paired with remote-absent FAILED!")
    except RuntimeError:
        pass
    fb_getvar_all_trunc0 = MockFastboot({**stock_with_spaces, "all": (0, "(bootloader) partition-size:Other OS:\n")})
    try:
        check_getvar_all_no_foreign_parts(fb_getvar_all_trunc0, "SHENG1234", allow_dual=False)
        raise AssertionError("Should reject truncated partition-size line with rc==0!")
    except RuntimeError:
        pass
    fb_single_trunc = MockFastboot({"partition-size:win11": (1, "(bootloader) partition-size:win11:\ngetvar:partition-size:win11 FAILED (remote: 'GetVar Variable Not found')\n")})
    assert fb_getvar_state(fb_single_trunc, "S", "partition-size:win11")[0] == VarState.ERROR

    # R4-#6 post-repartition verify rejects unchanged userdata + Windows partitions exceeding pre-repartition capacity!
    try:
        verify_mode_partitions(
            MockFastboot(make_base_vars()), "SHENG1234", "dual",
            expected_win_gb=64, expected_total_userdata=0x20000C0000,
        )
        raise AssertionError("Should reject post-repartition total capacity mismatch!")
    except RuntimeError:
        pass

    # R3-#6 dual-mode verification rejects impossible 0x1 partition sizes!
    bad_dual_1b = make_base_vars()
    bad_dual_1b["partition-size:winesp"] = (0, "partition-size:winesp: 0x1\n")
    bad_dual_1b["partition-size:winstage"] = (0, "partition-size:winstage: 0x1\n")
    bad_dual_1b["partition-size:win11"] = (0, "partition-size:win11: 0x1\n")
    try:
        verify_mode_partitions(MockFastboot(bad_dual_1b), "SHENG1234", "dual")
        raise AssertionError("Dual verification should reject 0x1 partition sizes!")
    except ValueError:
        pass

    # R3-#12 FastbootRunner does NOT inflate sub-500ms timeout to 500ms
    real_fb = FastbootRunner()
    assert real_fb.run(["devices"], timeout_s=0.0)[0] == 124

    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        stock_boot = tmp / "stock_boot.img"
        stock_boot.write_bytes(_build_synthetic_stock_boot())

        # 1. Happy path
        pre1 = make_base_vars()
        post1 = make_base_vars()
        del post1["partition-size:winesp"]
        del post1["partition-size:winstage"]
        del post1["partition-size:win11"]
        post1["partition-size:userdata"] = (0, "partition-size:userdata: 0x3252cc1000\n")
        fb1 = MockFastboot(pre1, post1)
        rc1 = run_restore(
            work_dir=tmp / "w1", boot_restore="flash", stock_boot=str(stock_boot), backup_gpt=None,
            wipe_userdata="yes", non_interactive=True, dry_run=False, fb=fb1, sleep_fn=lambda _: None,
        )
        assert rc1 == 0
        mut_calls = [c[2:] for c in fb1.calls if len(c) >= 3 and c[2] in ("erase", "flash", "set_active", "reboot")]
        assert mut_calls[0][0] == "flash" and mut_calls[0][1] == "partition:0"
        assert mut_calls[1] == ["reboot", "bootloader"]
        assert mut_calls[2] == ["erase", "userdata"]
        assert mut_calls[3] == ["erase", "metadata"]
        assert mut_calls[4][0] == "flash" and mut_calls[4][1] == "boot_a"
        assert mut_calls[5] == ["reboot"]

        # 2. P0-1 post-flash device-not-found MUST ABORT before erase userdata!
        post_dev_gone = dict(post1)
        post_dev_gone["partition-size:win11"] = (1, "fastboot: error: device 'SHENG1234' not found\n")
        fb_p01 = MockFastboot(make_base_vars(), post_dev_gone)
        try:
            run_restore(
                work_dir=tmp / "wp01", boot_restore="keep", stock_boot=None, backup_gpt=None,
                wipe_userdata="yes", non_interactive=True, dry_run=False, fb=fb_p01, sleep_fn=lambda _: None,
            )
            raise AssertionError("Post-flash device-not-found should have aborted before erase userdata!")
        except RuntimeError:
            pass
        assert not any(len(c) >= 3 and c[2] == "erase" for c in fb_p01.calls)

        # 3. P0-2 fresh dual repartition on already-dual device MUST ABORT!
        try:
            preflight_fresh_dual_repartition(MockFastboot(make_base_vars()), "SHENG1234")
            raise AssertionError("preflight_fresh_dual_repartition should reject existing dual-boot!")
        except RuntimeError:
            pass

        # 4. P0-4 single-mode guard on transport error MUST ABORT (fail-closed)!
        fb_s_err = MockFastboot({"partition-size:winesp": (1, "FAILED (status read failed)\n")})
        try:
            verify_mode_partitions(fb_s_err, "SHENG1234", "single")
            raise AssertionError("Single-mode guard should fail closed on transport error!")
        except RuntimeError:
            pass

        # 5. P1-1 is-userspace transport error MUST ABORT!
        pre_uerr = make_base_vars()
        pre_uerr["is-userspace"] = (1, "FAILED (status read failed)\n")
        fb_uerr = MockFastboot(pre_uerr)
        try:
            run_restore(
                work_dir=tmp / "wuerr", boot_restore="keep", stock_boot=None, backup_gpt=None,
                wipe_userdata="no", non_interactive=True, dry_run=False, fb=fb_uerr, sleep_fn=lambda _: None,
            )
            raise AssertionError("is-userspace transport error should have aborted!")
        except RuntimeError:
            pass

        # 6. P1-2 slot-unbootable transport error MUST ABORT before GPT flash!
        pre_serr = make_base_vars()
        pre_serr["slot-unbootable:b"] = (1, "FAILED (status read failed)\n")
        fb_serr = MockFastboot(pre_serr)
        try:
            run_restore(
                work_dir=tmp / "wserr", boot_restore="switch-slot", stock_boot=None, backup_gpt=None,
                wipe_userdata="no", non_interactive=True, dry_run=False, fb=fb_serr, sleep_fn=lambda _: None,
            )
            raise AssertionError("slot-unbootable error should have aborted before GPT flash!")
        except RuntimeError:
            pass
        assert not any(len(c) >= 3 and c[2] in ("erase", "flash", "set_active", "reboot") for c in fb_serr.calls)

        # 7. P1-3 current-slot flipped across bootloader reload MUST ABORT before flashing boot!
        post_flip = dict(post1)
        post_flip["current-slot"] = (0, "current-slot: _b\n")
        fb_flip = MockFastboot(make_base_vars(), post_flip)
        try:
            run_restore(
                work_dir=tmp / "wflip", boot_restore="flash", stock_boot=str(stock_boot), backup_gpt=None,
                wipe_userdata="no", non_interactive=True, dry_run=False, fb=fb_flip, sleep_fn=lambda _: None,
            )
            raise AssertionError("Slot flip across reboot should have aborted before boot flash!")
        except RuntimeError:
            pass
        assert not any(len(c) >= 4 and c[2] == "flash" and c[3].startswith("boot_") for c in fb_flip.calls)

        # 8. P1-10 empty/whitespace direct args rejected
        for kwargs in (
            dict(boot_restore=" ", stock_boot=None, backup_gpt=None, wipe_userdata=None),
            dict(boot_restore=None, stock_boot="   ", backup_gpt=None, wipe_userdata=None),
            dict(boot_restore=None, stock_boot=None, backup_gpt="   ", wipe_userdata=None),
            dict(boot_restore=None, stock_boot=None, backup_gpt=None, wipe_userdata=""),
        ):
            try:
                run_restore(work_dir=tmp / "warg", non_interactive=True, dry_run=True, **kwargs)
                raise AssertionError(f"Should reject empty/whitespace args: {kwargs}")
            except ValueError:
                pass

        # 9. P2-1 monotonic deadline clamps subprocess timeouts strictly <= remaining time
        fake_now = [0.0]

        def fake_clock() -> float:
            return fake_now[0]

        def fake_sleep(dt: float) -> None:
            fake_now[0] += dt

        class SlowFailFb(FastbootRunner):
            def __init__(self) -> None:
                self.seen_timeouts: list[float] = []

            def run(self, args: list[str], timeout_s: float) -> tuple[int, str, str]:
                self.seen_timeouts.append(timeout_s)
                fake_now[0] += timeout_s
                return 124, "", "timed out"

        sfb = SlowFailFb()
        try:
            wait_fastboot_reboot_ready(sfb, "SHENG1234", deadline_s=60.0, sleep_fn=fake_sleep, clock_fn=fake_clock)
            raise AssertionError("Should have timed out at 60s!")
        except RuntimeError:
            pass
        assert fake_now[0] <= 60.001, f"Exceeded 60s deadline: {fake_now[0]}"

        # 10. Round-6 #3: Inline contradictory value + FAILED on same line MUST return ERROR (not ABSENT!)
        bad_inline_vars = make_base_vars()
        bad_inline_vars["is-userspace"] = (0, "is-userspace: yes FAILED (remote: GetVar Variable Not found)\n")
        fb_inline = MockFastboot(bad_inline_vars)
        st_inl, _, _ = fb_getvar_state(fb_inline, "SHENG1234", "is-userspace")
        assert st_inl == VarState.ERROR, f"Inline value+FAILED must be ERROR, got {st_inl}"
        try:
            verify_bootloader_sheng(fb_inline, "SHENG1234")
            raise AssertionError("verify_bootloader_sheng must reject inline contradictory is-userspace reply!")
        except RuntimeError:
            pass

        # 11. Round-6 #4: Conflicting partition-size between 'getvar all' and individual 'getvar' MUST fail closed!
        conflict_vars = make_base_vars()
        for dp in DUAL_PART_NAMES:
            conflict_vars[f"partition-size:{dp}"] = (1, "FAILED (remote: GetVar Variable Not found)\n")
        conflict_vars["partition-size:userdata"] = (0, f"partition-size:userdata: {112 * 1024**3:#x}\n")
        conflict_vars["all"] = (
            0,
            f"(bootloader) partition-size:userdata: {224 * 1024**3:#x}\n"
            f"(bootloader) partition-size:super: {gen_dual_gpt.EXPECTED_SUPER_BYTES:#x}\n",
        )
        fb_conf = MockFastboot(conflict_vars)
        try:
            preflight_fresh_dual_repartition(fb_conf, "SHENG1234")
            raise AssertionError("preflight_fresh_dual_repartition must reject conflicting userdata size vs getvar all!")
        except RuntimeError:
            pass
        try:
            verify_mode_partitions(fb_conf, "SHENG1234", "single")
            raise AssertionError("verify_mode_partitions(single) must reject conflicting userdata size vs getvar all!")
        except RuntimeError:
            pass

        # 12. Round-7 #2: Conflicting boot_<slot> size between 'getvar all' and individual 'getvar' MUST fail closed!
        pre_boot_conf = make_base_vars()
        pre_boot_conf["all"] = (
            0,
            "(bootloader) partition-size:boot_a: 0x400000\n"
            f"(bootloader) partition-size:super: {gen_dual_gpt.EXPECTED_SUPER_BYTES:#x}\n",
        )
        fb_bconf_pre = MockFastboot(pre_boot_conf, post1)
        try:
            run_restore(
                work_dir=tmp / "wbconf_pre", boot_restore="flash", stock_boot=str(stock_boot), backup_gpt=None,
                wipe_userdata="no", non_interactive=True, dry_run=False, fb=fb_bconf_pre, sleep_fn=lambda _: None,
            )
            raise AssertionError("run_restore must reject conflicting preflight boot_a capacity vs getvar all!")
        except RuntimeError:
            pass
        assert not any(len(c) >= 3 and c[2] in ("erase", "flash", "set_active", "reboot") for c in fb_bconf_pre.calls)

        post_boot_conf = dict(post1)
        post_boot_conf["all"] = (
            0,
            "(bootloader) partition-size:boot_a: 0x400000\n"
            f"(bootloader) partition-size:super: {gen_dual_gpt.EXPECTED_SUPER_BYTES:#x}\n",
        )
        fb_bconf_post = MockFastboot(make_base_vars(), post_boot_conf)
        try:
            run_restore(
                work_dir=tmp / "wbconf_post", boot_restore="flash", stock_boot=str(stock_boot), backup_gpt=None,
                wipe_userdata="no", non_interactive=True, dry_run=False, fb=fb_bconf_post, sleep_fn=lambda _: None,
            )
            raise AssertionError("run_restore must reject conflicting post-reboot boot_a capacity vs getvar all!")
        except RuntimeError:
            pass
        assert not any(len(c) >= 4 and c[2] == "flash" and c[3].startswith("boot_") for c in fb_bconf_post.calls)

        # 13. Round-8 P2: Interactive --wipe-userdata yes MUST still prompt for dedicated wipe confirmation!
        fb_iwipe = MockFastboot(make_base_vars(), post1)
        iwipe_prompts: list[str] = []

        def decline_wipe(prompt_txt: str) -> str:
            iwipe_prompts.append(prompt_txt)
            return "n"

        rc_iwipe = run_restore(
            work_dir=tmp / "wiwipe", boot_restore="keep", stock_boot=None, backup_gpt=None,
            wipe_userdata="yes", non_interactive=False, dry_run=False, fb=fb_iwipe,
            input_fn=decline_wipe, sleep_fn=lambda _: None,
        )
        assert (
            rc_iwipe == 1
            and len(iwipe_prompts) == 1
            and "confirm erasing" in iwipe_prompts[0].lower()
            and "[y/n]" in iwipe_prompts[0].lower()
        )
        assert not fb_iwipe.calls, "Declining interactive wipe confirmation must not run any fastboot commands!"
        # Also verify accepting wipe prompt but typing plain 'RESTORE' (not 'RESTORE-AND-WIPE') aborts cleanly!
        fb_iwipe2 = MockFastboot(make_base_vars(), post1)
        iwipe2_prompts: list[str] = []
        iwipe2_answers = iter(["yes", "RESTORE"])

        def accept_wipe_wrong_final(prompt_txt: str) -> str:
            iwipe2_prompts.append(prompt_txt)
            return next(iwipe2_answers)

        rc_iwipe2 = run_restore(
            work_dir=tmp / "wiwipe2", boot_restore="keep", stock_boot=None, backup_gpt=None,
            wipe_userdata="yes", non_interactive=False, dry_run=False, fb=fb_iwipe2,
            input_fn=accept_wipe_wrong_final, sleep_fn=lambda _: None,
        )
        assert rc_iwipe2 == 1 and len(iwipe2_prompts) == 2 and "RESTORE-AND-WIPE" in iwipe2_prompts[1]
        assert not fb_iwipe2.calls, "Plain RESTORE with wipe_userdata=yes must abort with zero fastboot calls!"

    print("[PASS] restore_android.py self-test: happy-path + all Round-1..Round-8 Codex adversarial checks ALL PASSED!")


def main() -> int:
    ap = argparse.ArgumentParser(description="Safe Stock Single-Boot Android restoration & fastboot preflight for sheng")
    ap.add_argument("--self-test", action="store_true", help="Run built-in mocked-fastboot safety test suite")
    ap.add_argument("--helper", choices=(
        "wait-verify-device",
        "preflight-fresh-repart",
        "verify-mode",
        "wait-reboot",
        "get-slot",
    ), default=None, help="Shared fastboot preflight helper subcommand for install.sh / install.bat")
    ap.add_argument("--serial", default=None, help="Fastboot device serial (for --helper)")
    ap.add_argument("--mode", default=None, help="dual | single (for --helper verify-mode)")
    ap.add_argument("--expected-win-gb", type=int, default=None, help="Expected Windows GiB after fresh dual repartition")
    ap.add_argument("--expected-total-userdata", default=None, help="Expected pre-repartition total userdata hex size")
    ap.add_argument("--work-dir", type=Path, default=SCRIPT_DIR.parent / "out_installer")
    ap.add_argument("--boot-restore", default=None, help="keep | switch-slot | flash")
    ap.add_argument("--stock-boot", default=None, help="Path to stock HyperOS boot.img")
    ap.add_argument("--backup-gpt", default=None, help="Optional path to original 45,056-byte stock gpt_both0.bin backup")
    ap.add_argument("--wipe-userdata", default=None, help="yes | no")
    ap.add_argument("--non-interactive", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    if args.self_test:
        run_self_test()
        return 0

    try:
        if args.helper is not None:
            fb = FastbootRunner()
            if args.helper == "wait-verify-device":
                ser = wait_single_fastboot(fb)
                verify_bootloader_sheng(fb, ser)
                print(ser)
                return 0
            if not args.serial:
                raise ValueError(f"--helper {args.helper} requires --serial")
            if args.helper == "preflight-fresh-repart":
                sz = preflight_fresh_dual_repartition(fb, args.serial)
                print(hex(sz))
                return 0
            if args.helper == "verify-mode":
                exp_tot = (
                    gen_dual_gpt.parse_size_bytes(args.expected_total_userdata, fastboot_hex=True)
                    if args.expected_total_userdata
                    else None
                )
                verify_mode_partitions(
                    fb,
                    args.serial,
                    (args.mode or "").strip().lower(),
                    expected_win_gb=args.expected_win_gb,
                    expected_total_userdata=exp_tot,
                )
                return 0
            if args.helper == "wait-reboot":
                wait_fastboot_reboot_ready(fb, args.serial)
                return 0
            if args.helper == "get-slot":
                st, raw, details = fb_getvar_state(fb, args.serial, "current-slot")
                slot = normalize_slot(raw) if st == VarState.PRESENT else ""
                if not slot:
                    raise RuntimeError(f"Could not determine active A/B boot slot (state={st.value}, raw={raw!r}): {details}")
                print(slot)
                return 0

        return run_restore(
            work_dir=args.work_dir.resolve(),
            boot_restore=args.boot_restore,
            stock_boot=args.stock_boot,
            backup_gpt=args.backup_gpt,
            wipe_userdata=args.wipe_userdata,
            non_interactive=args.non_interactive,
            dry_run=args.dry_run,
        )
    except (RuntimeError, ValueError) as exc:
        print(f"[ERROR] {exc}", file=sys.stderr, flush=True)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
