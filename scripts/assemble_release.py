#!/usr/bin/env python3
"""Assemble only release inputs, sign project binaries, verify twice and archive."""
from __future__ import annotations

import argparse
from email.utils import parsedate_to_datetime
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from installer import ensure_fastboot
from scripts import verify_release_package as verify
from scripts.build_all_drivers import PEN_FILES, SURFACE_FILES
from scripts.release_signing import ROOT, Signer

PREFIX = "SharkyWoA-sheng"
UEFI = (*verify.REQUIRED_UEFI_IMGS, *verify.REQUIRED_UEFI_FDS, verify.REQUIRED_UEFI_SHIM)
FPC = "drivers/FpcFingerprint/"
FPC_STATIC = ("README-FPC-ONLY.txt", "grab_logs.bat", "install_fpc.ps1", "install_fpc.bat",
              "reload_driver.bat", "create_root_dev.ps1", "fpcsheng.elf")
STATIC_DIRS = ("firmware/", "esp_files/", "compat/", f"drivers/{verify.WIFI}/")
PRESENT = "tools/PresentMon.exe"


def junk(name):
    return name in (".DS_Store", "__pycache__") or name.startswith("._") or name.endswith(".pyc")


def seed(base, dist, include_uefi, include_adreno=False):
    required = {PRESENT, *(FPC + name for name in FPC_STATIC)}
    if include_uefi:
        required.update(UEFI)
    static_dirs = STATIC_DIRS + (("drivers/Adreno740/",) if include_adreno else ())
    with zipfile.ZipFile(base) as archive:
        prefix = PREFIX + "/dist/"
        manifest = archive.read(prefix + "SHA256SUMS.txt").decode("utf-8")
        sums = {}
        for line in manifest.splitlines():
            digest, name = line.split("  ", 1)
            if name in sums or not re.fullmatch("[a-f0-9]{64}", digest):
                raise ValueError(f"Invalid base checksum entry {name}")
            sums[name] = digest
        seen = set()
        for info in archive.infolist():
            if info.is_dir() or not info.filename.startswith(prefix):
                continue
            rel = info.filename[len(prefix):]
            if rel not in required and not rel.startswith(static_dirs):
                continue
            parts = rel.split("/")
            if any(junk(p) for p in parts) or rel == "firmware/fpcsheng.elf":
                continue
            if (any(not p or p.endswith((" ", ".")) for p in parts) or ":" in rel or "\\" in rel
                    or stat.S_IFMT(info.external_attr >> 16) not in (0, stat.S_IFREG)
                    or rel.casefold() in seen):
                raise ValueError(f"Unsafe or duplicate base member {rel}")
            seen.add(rel.casefold())
            dst = dist / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(info) as src, dst.open("xb") as out:
                shutil.copyfileobj(src, out)
            if verify.sha256_file(dst) != sums.get(rel):
                raise ValueError(f"Base checksum mismatch: {rel}")
        for name in sums:
            if (name.startswith(static_dirs) and name != "firmware/fpcsheng.elf"
                    and not any(junk(part) for part in name.split("/")) and name.casefold() not in seen):
                raise ValueError(f"Missing base member {name}")
        for name in required:
            if not (dist / name).is_file():
                raise FileNotFoundError(name)
        for name in static_dirs:
            if not (dist / name).is_dir():
                raise FileNotFoundError(name)


def copy_tree(src, dst):
    for path in sorted(src.rglob("*")):
        rel = path.relative_to(src)
        if any(junk(p) for p in rel.parts):
            continue
        if path.is_symlink():
            raise ValueError(f"Unexpected symbolic link {path}")
        if path.is_file():
            (dst / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, dst / rel)


def platform_tools(source, tools, work):
    if source is None:
        spec = ensure_fastboot.OFFICIAL_ARCHIVES["windows"]
        urls = [base + spec["filename"] for base in ensure_fastboot.OFFICIAL_MIRROR_BASES]
        archive = work / spec["filename"]
        ensure_fastboot.download_verified_archive(urls, archive, spec["size"], spec["sha256"])
        ensure_fastboot.safe_extract_platform_tools(archive, work, "windows")
        source = work / "platform-tools"
    target = tools / "platform-tools"
    target.mkdir()
    for name, digest in verify.PINNED_PLATFORM_TOOLS_SHA256.items():
        if verify.sha256_file(source / name) != digest:
            raise ValueError(f"Unexpected Platform-Tools r37.0.4 binary {name}")
        shutil.copyfile(source / name, target / name)


def drivers(args, signer, dist):
    # Deliberately ignore all upstream signatures, catalogs and unlisted files.
    for name, files in verify.REQUIRED_DRIVER_BINARIES.items():
        if name == verify.WIFI or (name == "Adreno740" and args.adreno_dir is None):
            continue
        target = dist / "drivers" / name
        target.mkdir(exist_ok=True)
        src = args.adreno_dir if name == "Adreno740" else args.modular_drivers_dir / name
        inf = "WinShengFpc.inf" if name == "FpcFingerprint" else name + ".inf"
        shutil.copyfile(src / inf, target / inf)
        for file in files:
            if name == "FpcFingerprint" and file in FPC_STATIC:
                continue
            origin = args.iris_mft_dir if file.startswith("WinQcomIrisMft") else src
            if file.endswith(".json"):
                shutil.copyfile(origin / file, target / file)
            else:
                signer.sign(origin / file, target / file)
        if name == "FpcFingerprint":
            shutil.copyfile(signer.der, target / "winsheng_fpc_test.cer")
            shutil.copyfile(target / "fpcsheng.elf", dist / "firmware/fpcsheng.elf")
        signer.catalog(target)
    for directory, mapping in (("umd", verify.REQUIRED_UMD_ARM64), ("umd_x86", verify.REQUIRED_UMD_X86)):
        (dist / directory).mkdir()
        for file, name in mapping.items():
            shutil.copyfile(dist / "drivers" / name / file, dist / directory / file)


def applications(args, signer, tools):
    for exe in verify.NATIVE_TOOLS:
        signer.sign(args.tools_dir / exe, tools / exe)
    ui = tools / "surface-mode-winui3"
    copy_tree(args.winui3_dir, ui)
    for ext in (".exe", ".dll"):
        app = ui / ("ShengControlCenter" + ext)
        signer.sign(app, app)
    shutil.copyfile(tools / "PresentMon.exe", ui / "PresentMon.exe")
    source = ROOT / "drivers/NovatekTouch/tools"
    surface = tools / "surface-mode"
    surface.mkdir()
    for name in SURFACE_FILES:
        shutil.copyfile(source / "surface-mode" / name, surface / name)
    tray = args.pen_dir / "ShengSurfaceMode.exe"
    if tray.is_file():
        signer.sign(tray, surface / tray.name)
        parts = [f"{cs.name}:{verify.sha256_file(cs).upper()}" for cs in sorted(surface.glob("*.cs"))]
        (surface / "ShengSurfaceMode.cs.sha256").write_text(
            ";".join(parts + ["arm64manifest_v1"]), encoding="ascii")
    pen = tools / "pen"
    pen.mkdir()
    for rel in PEN_FILES:
        name = Path(rel).name
        src = args.pen_dir / name
        shutil.copyfile(src if src.is_file() else source / rel, pen / name)
    for cs, exe in verify.REQUIRED_PEN_TOOLS:
        signer.sign(args.pen_dir / exe, pen / exe)
        digest = verify.sha256_file(pen / cs).upper()
        (pen / (cs + ".sha256")).write_text(digest + ":arm64manifest_v1\n", encoding="ascii")


def _archive_date_time(epoch=None):
    """Return a deterministic UTC ZIP timestamp strictly after DOS epoch (1980-01-01).

    Windows robocopy treats 1980-01-01 00:00:00 as a zero/sentinel timestamp and silently
    skips overwriting same-size files even with /IS /IT. Using the resolved release epoch
    (SOURCE_DATE_EPOCH or HEAD commit timestamp) preserves reproducible builds while
    keeping mtimes monotonic across releases.
    """
    if epoch is None:
        raw = os.environ.get("SOURCE_DATE_EPOCH", "").strip()
        if raw:
            epoch = int(raw)
        else:
            out = subprocess.check_output(
                ["git", "-C", str(ROOT), "log", "-1", "--format=%ct"],
                text=True,
                stderr=subprocess.DEVNULL,
            ).strip()
            if not out:
                raise ValueError("Cannot determine deterministic archive timestamp; set SOURCE_DATE_EPOCH")
            epoch = int(out)
    else:
        epoch = int(epoch)
    # Clamp to valid non-sentinel DOS ZIP range: 1980-01-02 00:00:00 .. 2107-12-31 23:59:58
    epoch = max(315619200, min(epoch, 4354819198))
    tm = time.gmtime(epoch)
    return (tm.tm_year, tm.tm_mon, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec & ~1)


def write_archive(root, path, epoch=None):
    stamp = _archive_date_time(epoch)
    with zipfile.ZipFile(path, "w") as archive:
        for file in sorted(root.rglob("*")):
            if not file.is_file():
                continue
            entry = zipfile.ZipInfo(file.relative_to(root.parent).as_posix(), date_time=stamp)
            entry.create_system = 3
            mode = 0o755 if file.suffix in (".sh", ".py") else 0o644
            entry.external_attr = (stat.S_IFREG | mode) << 16
            entry.compress_type = zipfile.ZIP_DEFLATED
            with file.open("rb") as src, archive.open(entry, "w") as dst:
                shutil.copyfileobj(src, dst, 1024 * 1024)
    with zipfile.ZipFile(path) as archive:
        bad = archive.testzip()
        if bad:
            raise ValueError(f"Archive CRC failed for {bad}")


def release_notes(zh, en, checksum):
    return f"""> [!CAUTION]
> **分发声明：请勿将本项目及其发布文件发布或转载至酷安，严禁使用任何中国的网盘进行分发。**

### English

{en.strip() or "Windows 11 ARM64 installer for Xiaomi Pad 6S Pro 12.4 (sheng). Run Update-OnTablet.bat to update on the tablet."}

### 中文

{zh.strip() or "小米平板 6S Pro 12.4（sheng）Windows 11 ARM64 安装包。平板端升级请运行 Update-OnTablet.bat。"}

### SHA-256

```
{checksum}
```
"""


def assemble(args):
    if not re.fullmatch(r"v[0-9][A-Za-z0-9._+-]*", args.tag) or ".." in args.tag or args.tag.endswith("."):
        raise ValueError("Expected a release tag such as v1.9.2")
    signer = Signer(args.cert_dir)
    if signer.sha256 != args.expected_cert_sha256.lower():
        raise ValueError("Signing certificate does not match expected SHA-256")
    # Use a stable signing time that is within the certificate validity window,
    # including for a test certificate created after the source commit.
    start = subprocess.check_output(["openssl", "x509", "-in", signer.pem, "-noout", "-startdate"], text=True)
    not_before = parsedate_to_datetime(start.split("=", 1)[1].strip())
    if not signer.epoch:
        signer.epoch = subprocess.check_output(["git", "-C", ROOT, "log", "-1", "--format=%ct"], text=True).strip()
    signer.epoch = str(max(int(signer.epoch), int(not_before.timestamp())))
    args.output_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output_dir) as tmp:
        work = Path(tmp)
        root = work / PREFIX
        dist = root / "dist"
        seed(args.base_zip, dist, args.uefi_dir is None, args.adreno_dir is None)
        if args.uefi_dir:
            for name in UEFI:
                shutil.copyfile(args.uefi_dir / name, dist / name)
        for name in ("LICENSE", "README.md", "README.zh-CN.md", "Update-OnTablet.bat", "components.toml"):
            shutil.copyfile(ROOT / name, root / name)
        for name in ("docs", "installer", "scripts"):
            copy_tree(ROOT / name, root / name)
        platform_tools(args.platform_tools_dir, dist / "tools", work)
        drivers(args, signer, dist)
        applications(args, signer, dist / "tools")
        gate = [sys.executable, ROOT / "scripts/verify_release_package.py", "--root", root,
                "--expected-cert-sha256", signer.sha256]
        subprocess.run([*gate, "--write-sums"], check=True)
        subprocess.run(gate, check=True)
        archive = work / f"{PREFIX}-installer-{args.tag}.zip"
        write_archive(root, archive, epoch=int(signer.epoch))
        checksum = f"{verify.sha256_file(archive)}  {archive.name}"
        sidecar = archive.with_suffix(".zip.sha256")
        sidecar.write_text(checksum + "\n", encoding="ascii")
        notes = work / "release-notes.md"
        notes.write_text(release_notes(args.notes_zh, args.notes_en, checksum), encoding="utf-8")
        for file in (archive, sidecar, notes):
            file.replace(args.output_dir / file.name)
        print(checksum)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--tag", required=True)
    for arg in ("base-zip", "modular-drivers-dir", "iris-mft-dir", "winui3-dir", "pen-dir", "cert-dir"):
        ap.add_argument("--" + arg, type=Path, required=True)
    ap.add_argument("--adreno-dir", type=Path)
    ap.add_argument("--tools-dir", "--native-tools-dir", type=Path)
    ap.add_argument("--platform-tools-dir", type=Path)
    ap.add_argument("--uefi-dir", type=Path)
    ap.add_argument("--output-dir", "--out-dir", type=Path, default=ROOT / "out")
    ap.add_argument("--notes-zh", default="")
    ap.add_argument("--notes-en", default="")
    ap.add_argument("--expected-cert-sha256", default=verify.CANONICAL_TEST_CERT_SHA256)
    args = ap.parse_args()
    if args.tools_dir is None:
        args.tools_dir = args.modular_drivers_dir.parent / "tools"
    assemble(args)


if __name__ == "__main__":
    main()
