#!/usr/bin/env python3
"""
ensure_fastboot.py - Provision and verify modern Android Platform-Tools (fastboot)
for Xiaomi Pad 6S Pro 12.4 (sheng, SM8550).

Solves 'Failed to load/authenticate boot image: Device Error' caused by missing or
outdated host fastboot binaries that lack full Android Boot Image Header v4 / SM8550
support.

Resolution order:
  1. Explicit --fastboot / WINSHENG_FASTBOOT override (must exist & pass version check; fail-closed).
  2. Bundled Platform-Tools in <release_dir>/dist/tools/platform-tools or <release_dir>/tools/platform-tools.
  3. Integrity-verified cached Platform-Tools r37.0.4 in <work_dir>/platform-tools/r37.0.4.
  4. Modern system PATH fastboot (>= 35.0.0, or >= 34.0.0 on hosts without official prebuilt zip).
  5. Automatic HTTPS download of pinned Google official Platform-Tools r37.0.4:
       - Primary (China mainland direct official CDN): https://googledownloads.cn/android/repository/...
       - Fallback (Google official global CDN):        https://dl.google.com/android/repository/...
     Verified with exact byte size + SHA-256 + Zip-Slip/symlink/zip-bomb checks + live '--version' probe.

Output contract:
  - All progress/diagnostic logs go strictly to stderr.
  - stdout emits ONLY the single resolved absolute path to fastboot(.exe).
"""
from __future__ import annotations

import argparse
import contextlib
import hashlib
import json
import os
import platform
import re
import shutil
import ssl
import stat
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path
from typing import Callable, Iterator

PLATFORM_TOOLS_VERSION = "37.0.4"
PLATFORM_TOOLS_VER_TUPLE = (37, 0, 4)
# System PATH fastboot must be >= 35.0.0 on hosts where we can auto-download 37.0.4,
# and >= 34.0.0 on non-x86_64 Linux (e.g., Debian/Ubuntu ARM64 distro package).
MIN_SYSTEM_FASTBOOT_AUTO = (35, 0, 0)
MIN_FASTBOOT_VERSION = (34, 0, 0)

MAX_EXTRACTED_BYTES = 128 * 1024 * 1024  # 128 MiB zip-bomb cap
DOWNLOAD_TIMEOUT_S = 30.0
VERSION_TIMEOUT_S = 10.0

# Pinned Google official Android SDK Platform-Tools r37.0.4
# Cross-verified against https://dl.google.com/android/repository/repository2-3.xml SHA-1
OFFICIAL_ARCHIVES: dict[str, dict[str, object]] = {
    "windows": {
        "filename": "platform-tools_r37.0.4-win.zip",
        "size": 8186951,
        "sha256": "03970b47fa3fa4115287c1ed1a47226bbee4d7af467abf42b31ddcdbac02722a",
        "exe_rel": "platform-tools/fastboot.exe",
        "required_rels": (
            "platform-tools/fastboot.exe",
            "platform-tools/AdbWinApi.dll",
            "platform-tools/AdbWinUsbApi.dll",
        ),
        "file_sha256": {
            "platform-tools/fastboot.exe": "1dd7b2c68d9a7196388fcb8e8394c3bc4c2a04139cd46696c5f89af032a3cc2c",
            "platform-tools/AdbWinApi.dll": "440711d973a1bec0aa50ba6cc9092c6b20fcc9cabbd96774630ef1eaa3f93e9f",
            "platform-tools/AdbWinUsbApi.dll": "fbdd4b8e9646df7c8bfbefae742727feb0ec23a364c33885de62dab86af902a5",
        },
    },
    "darwin": {
        "filename": "platform-tools_r37.0.4-darwin.zip",
        "size": 16602139,
        "sha256": "afc79bd65189cd57bbd55ee86cecbf5ceac7df986eb44c089fe20b2797112045",
        "exe_rel": "platform-tools/fastboot",
        "required_rels": (
            "platform-tools/fastboot",
            "platform-tools/lib64/libc++.dylib",
        ),
        "file_sha256": {
            "platform-tools/fastboot": "323b6e40291dee6062145feaa85e9973f3bdf65981e86d5012ec6b299ce7d0b0",
            "platform-tools/lib64/libc++.dylib": "963fb8be4fb507890ac0d741c22d63b68486a15e7bb6a8afd1c0c3d185743870",
        },
    },
    "linux": {
        "filename": "platform-tools_r37.0.4-linux.zip",
        "size": 9562182,
        "sha256": "dc3b78d8707b2163a510bc6a4715315e7735df71282d5112544fceeb96ad9ec8",
        "exe_rel": "platform-tools/fastboot",
        "required_rels": (
            "platform-tools/fastboot",
            "platform-tools/lib64/libc++.so",
        ),
        "file_sha256": {
            "platform-tools/fastboot": "4641c91cb836e928c6b74ab6a811fac80c435da022134da5fbea978f675a843a",
            "platform-tools/lib64/libc++.so": "102893393c9e81a3d6175fc72bfbd88d80d81527eebd3dc9787276b4943bb7cb",
        },
    },
}

OFFICIAL_MIRROR_BASES = (
    "https://googledownloads.cn/android/repository/",
    "https://dl.google.com/android/repository/",
)

_VERSION_RE = re.compile(r"fastboot\s+version\s+(?:\d+:)?(\d+)\.(\d+)\.(\d+)", re.I)


def _log(msg: str) -> None:
    print(msg, file=sys.stderr, flush=True)


def detect_host_platform(sys_name: str | None = None, machine: str | None = None) -> tuple[str, bool]:
    """Return (os_key, can_auto_download) for the current host."""
    s = (sys_name if sys_name is not None else platform.system()).strip().lower()
    m = (machine if machine is not None else platform.machine()).strip().lower()
    if s.startswith("win") or s in ("msys", "cygwin"):
        # Official Windows PE32 fastboot.exe runs on x86, x64, and Windows 11 ARM64 via WoW64/Prism.
        return "windows", True
    if s == "darwin":
        # Official macOS archive is Universal2 (x86_64 + arm64).
        return "darwin", True
    if s == "linux":
        # Official Linux archive is x86_64 ELF only.
        return "linux", m in ("x86_64", "amd64")
    return s or "unknown", False


def parse_fastboot_version(text: str) -> tuple[int, int, int] | None:
    """Parse 'fastboot version [epoch:]MAJOR.MINOR.PATCH...' into (major, minor, patch)."""
    m = _VERSION_RE.search(text or "")
    if not m:
        return None
    return int(m.group(1)), int(m.group(2)), int(m.group(3))


def format_ver(ver: tuple[int, int, int]) -> str:
    return f"{ver[0]}.{ver[1]}.{ver[2]}"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def probe_fastboot_binary(
    exe: Path,
    min_ver: tuple[int, int, int] = MIN_FASTBOOT_VERSION,
    runner: Callable[..., subprocess.CompletedProcess] = subprocess.run,
) -> tuple[bool, tuple[int, int, int] | None, str]:
    """Run '<exe> --version' and verify it succeeds and meets min_ver."""
    try:
        if not exe.is_file():
            return False, None, f"not a file: {exe}"
    except (OSError, ValueError, RuntimeError) as exc:
        return False, None, f"inaccessible file: {exc}"
    try:
        proc = runner(
            [str(exe), "--version"],
            capture_output=True,
            text=True,
            errors="replace",
            timeout=VERSION_TIMEOUT_S,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        return False, None, f"execution failed: {exc}"
    out = ((proc.stdout or "") + "\n" + (proc.stderr or "")).strip()
    if proc.returncode != 0:
        return False, None, f"exited with rc={proc.returncode}: {out}"
    ver = parse_fastboot_version(out)
    if ver is None:
        return False, None, f"unrecognized --version output: {out!r}"
    if ver < min_ver:
        return False, ver, f"version {format_ver(ver)} < required {format_ver(min_ver)}"
    return True, ver, out


def check_windows_companions(exe: Path, os_key: str) -> tuple[bool, str]:
    """Ensure required Windows DLLs exist beside a bundled/cached fastboot.exe."""
    if os_key != "windows":
        return True, ""
    parent = exe.parent
    missing = []
    for dll in ("AdbWinApi.dll", "AdbWinUsbApi.dll"):
        try:
            if not (parent / dll).is_file():
                missing.append(dll)
        except (OSError, ValueError, RuntimeError) as exc:
            return False, f"companion DLL check failed beside {exe} ({dll}): {exc}"
    if missing:
        return False, f"missing companion DLL(s) beside {exe}: {', '.join(missing)}"
    return True, ""


def iter_system_fastboot(os_key: str) -> list[Path]:
    """Return all unique fastboot executables strictly on system PATH in search order (never implicitly from CWD)."""
    path_env = os.environ.get("PATH", "")
    if not path_env:
        return []
    exe_name = "fastboot.exe" if os_key == "windows" else "fastboot"
    found: list[Path] = []
    seen: set[str] = set()
    for raw_dir in path_env.split(os.pathsep):
        d = raw_dir.strip().strip('"')
        if not d:
            continue
        cand = Path(d) / exe_name
        try:
            if not cand.is_file():
                continue
        except (OSError, ValueError, RuntimeError):
            continue
        # Keep the PATH spelling until both sides of any symlink have been checked.
        key = str(cand).lower() if os_key == "windows" else str(cand)
        if key not in seen:
            seen.add(key)
            found.append(cand)
    return found


def find_system_fastboot(os_key: str) -> Path | None:
    cands = iter_system_fastboot(os_key)
    return cands[0].resolve() if cands else None


@contextlib.contextmanager
def _cache_lock(cache_parent: Path, timeout_s: float = 60.0) -> Iterator[None]:
    """Serialize cache verification and atomic publication across concurrent installer processes."""
    cache_parent.mkdir(parents=True, exist_ok=True)
    lock_path = cache_parent / f".r{PLATFORM_TOOLS_VERSION}.lock"
    f = lock_path.open("a+b")
    acquired = False
    try:
        if sys.platform == "win32":
            import msvcrt

            f.seek(0, os.SEEK_END)
            if f.tell() == 0:
                f.write(b"\x00")
                f.flush()
            deadline = time.monotonic() + timeout_s
            while True:
                f.seek(0)
                try:
                    msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
                    acquired = True
                    break
                except OSError:
                    if time.monotonic() >= deadline:
                        raise RuntimeError(f"Timed out waiting for Platform-Tools cache lock: {lock_path}")
                    time.sleep(0.1)
        else:
            import fcntl

            deadline = time.monotonic() + timeout_s
            while True:
                try:
                    fcntl.flock(f.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
                    acquired = True
                    break
                except BlockingIOError:
                    if time.monotonic() >= deadline:
                        raise RuntimeError(f"Timed out waiting for Platform-Tools cache lock: {lock_path}")
                    time.sleep(0.1)
        yield
    finally:
        if acquired:
            try:
                if sys.platform == "win32":
                    import msvcrt

                    f.seek(0)
                    msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1)
                else:
                    import fcntl

                    fcntl.flock(f.fileno(), fcntl.LOCK_UN)
            except OSError:
                pass
        f.close()


class _HttpsOnlyRedirectHandler(urllib.request.HTTPRedirectHandler):
    """Reject any HTTP redirect that downgrades from https:// to non-https://."""

    def redirect_request(self, req, fp, code, msg, headers, newurl):
        parsed = urllib.parse.urlparse(newurl)
        if parsed.scheme.lower() != "https":
            raise urllib.error.URLError(f"Refused non-HTTPS redirect to {newurl!r}")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def download_verified_archive(
    urls: list[str],
    dst_zip: Path,
    expected_size: int,
    expected_sha256: str,
    opener_fn: Callable[[urllib.request.Request, float], object] | None = None,
) -> str:
    """Download from HTTPS mirrors with strict size cap and SHA-256 verification."""
    if opener_fn is None:
        ctx = ssl.create_default_context()
        opener = urllib.request.build_opener(
            urllib.request.HTTPSHandler(context=ctx),
            _HttpsOnlyRedirectHandler(),
        )

        def _open(req: urllib.request.Request, timeout_s: float):
            return opener.open(req, timeout=timeout_s)

        opener_fn = _open

    errors: list[str] = []
    for url in urls:
        parsed = urllib.parse.urlparse(url)
        if parsed.scheme.lower() != "https":
            errors.append(f"{url}: refused non-HTTPS URL")
            continue
        _log(f"[INFO] Downloading Android Platform-Tools r{PLATFORM_TOOLS_VERSION} from {url} ...")
        dst_zip.unlink(missing_ok=True)
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "SharkyWoA-sheng-installer/1.0"})
            h = hashlib.sha256()
            total = 0
            with opener_fn(req, DOWNLOAD_TIMEOUT_S) as resp:  # type: ignore[union-attr]
                final_url = getattr(resp, "geturl", lambda: url)()
                if urllib.parse.urlparse(final_url).scheme.lower() != "https":
                    raise RuntimeError(f"Refused non-HTTPS final URL: {final_url!r}")
                with dst_zip.open("wb") as out:
                    while True:
                        chunk = resp.read(65536)
                        if not chunk:
                            break
                        total += len(chunk)
                        if total > expected_size:
                            raise RuntimeError(
                                f"Download exceeded expected size ({expected_size} bytes); aborting."
                            )
                        h.update(chunk)
                        out.write(chunk)
            if total != expected_size:
                raise RuntimeError(f"Downloaded size mismatch: got {total} B, expected {expected_size} B")
            got_sha = h.hexdigest()
            if got_sha.lower() != expected_sha256.lower():
                raise RuntimeError(f"SHA-256 mismatch: got {got_sha}, expected {expected_sha256}")
            _log(f"[OK] Verified Platform-Tools archive ({total:,} B, sha256={got_sha[:16]}...)")
            return url
        except Exception as exc:
            dst_zip.unlink(missing_ok=True)
            errors.append(f"{url}: {exc}")
            _log(f"[WARN] Download attempt failed ({url}): {exc}")

    raise RuntimeError(
        "Failed to download verified Android Platform-Tools from all official mirrors:\n  - "
        + "\n  - ".join(errors)
    )


def _validate_zip_member(info: zipfile.ZipInfo, extract_root: Path) -> Path:
    """Strictly validate a zip member against Zip-Slip, symlinks, and special files."""
    name = info.filename
    if not name or "\x00" in name:
        raise RuntimeError(f"Invalid zip entry name: {name!r}")
    if "\\" in name or name.startswith("/") or re.match(r"^[A-Za-z]:", name):
        raise RuntimeError(f"Unsafe zip entry path: {name!r}")
    parts = [p for p in name.split("/") if p]
    if not parts or parts[0] != "platform-tools" or any(p in (".", "..") for p in parts):
        raise RuntimeError(f"Zip entry outside 'platform-tools/': {name!r}")

    unix_mode = (info.external_attr >> 16) & 0o170000
    if unix_mode != 0:
        if unix_mode == stat.S_IFLNK:
            raise RuntimeError(f"Refusing symlink entry in zip archive: {name!r}")
        if info.is_dir():
            if unix_mode != stat.S_IFDIR:
                raise RuntimeError(f"Unexpected directory mode {oct(unix_mode)} for {name!r}")
        elif unix_mode != stat.S_IFREG:
            raise RuntimeError(f"Refusing non-regular file mode {oct(unix_mode)} for {name!r}")

    target = (extract_root / Path(*parts)).resolve()
    root_resolved = extract_root.resolve()
    try:
        target.relative_to(root_resolved)
    except ValueError as exc:
        raise RuntimeError(f"Zip-Slip path traversal detected: {name!r}") from exc
    return target


def safe_extract_platform_tools(zip_path: Path, extract_root: Path, os_key: str) -> None:
    """Safely extract verified platform-tools zip with Zip-Slip, symlink, and size-cap checks."""
    extract_root.mkdir(parents=True, exist_ok=True)
    total_written = 0
    with zipfile.ZipFile(zip_path, "r") as zf:
        for info in zf.infolist():
            target = _validate_zip_member(info, extract_root)
            if info.is_dir():
                target.mkdir(parents=True, exist_ok=True)
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            with zf.open(info, "r") as src, target.open("wb") as dst:
                while True:
                    buf = src.read(65536)
                    if not buf:
                        break
                    total_written += len(buf)
                    if total_written > MAX_EXTRACTED_BYTES:
                        raise RuntimeError(
                            f"Zip archive exceeded maximum uncompressed size ({MAX_EXTRACTED_BYTES} bytes)"
                        )
                    dst.write(buf)
            if os_key != "windows":
                perm = (info.external_attr >> 16) & 0o777
                if perm:
                    os.chmod(target, perm & 0o755)
                elif target.name in ("fastboot", "adb", "mke2fs", "make_f2fs", "e2fsdroid", "etc1tool", "hprof-conv", "sqlite3"):
                    os.chmod(target, 0o755)


def write_cache_manifest(cache_dir: Path, required_rels: tuple[str, ...]) -> None:
    hashes: dict[str, str] = {}
    for rel in required_rels:
        p = cache_dir / Path(*rel.split("/"))
        if not p.is_file():
            raise RuntimeError(f"Extracted platform-tools missing required file: {rel}")
        hashes[rel] = sha256_file(p)
    manifest = {
        "version": PLATFORM_TOOLS_VERSION,
        "files": hashes,
    }
    (cache_dir / ".verified.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def verify_cached_dir(
    cache_dir: Path,
    os_key: str,
    runner: Callable[..., subprocess.CompletedProcess] = subprocess.run,
) -> tuple[bool, Path | None, tuple[int, int, int] | None, str]:
    spec = OFFICIAL_ARCHIVES.get(os_key)
    if not spec:
        return False, None, None, f"unsupported auto-download OS {os_key!r}"
    manifest_path = cache_dir / ".verified.json"
    try:
        if not manifest_path.is_file():
            return False, None, None, "missing .verified.json"
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, ValueError, RuntimeError) as exc:
        return False, None, None, f"corrupt/unreadable .verified.json: {exc}"
    if not isinstance(manifest, dict):
        return False, None, None, f"invalid .verified.json root type: {type(manifest).__name__}"
    if manifest.get("version") != PLATFORM_TOOLS_VERSION:
        return False, None, None, f"manifest version mismatch: {manifest.get('version')!r}"
    files = manifest.get("files")
    if not isinstance(files, dict):
        return False, None, None, "invalid manifest files dict"
    try:
        cache_root_res = cache_dir.resolve()
    except (OSError, ValueError, RuntimeError) as exc:
        return False, None, None, f"cache root unresolvable: {exc}"
    required_rels: tuple[str, ...] = spec["required_rels"]  # type: ignore[assignment]
    pinned_hashes: dict[str, str] = spec.get("file_sha256", {})  # type: ignore[assignment]
    for req_rel in required_rels:
        if req_rel not in files:
            return False, None, None, f"manifest missing required entry: {req_rel}"
    for rel, exp_sha in sorted(files.items()):
        if not isinstance(rel, str) or not rel or "\x00" in rel or rel.startswith("/") or "\\" in rel:
            return False, None, None, f"invalid manifest relative path: {rel!r}"
        rel_parts = rel.split("/")
        if any(seg in ("", ".", "..") or ":" in seg for seg in rel_parts):
            return False, None, None, f"unsafe manifest relative path: {rel!r}"
        if not isinstance(exp_sha, str) or len(exp_sha) != 64:
            return False, None, None, f"manifest missing valid sha256 for {rel}"
        try:
            int(exp_sha, 16)
        except ValueError:
            return False, None, None, f"manifest non-hex sha256 for {rel}"
        exp_sha_low = exp_sha.lower()
        pinned_sha = pinned_hashes.get(rel)
        if pinned_sha and exp_sha_low != pinned_sha.lower():
            return False, None, None, f"manifest sha256 differs from pinned official r{PLATFORM_TOOLS_VERSION} hash for {rel}"
        try:
            p = cache_dir / Path(*rel_parts)
            p_res = p.resolve()
            if p_res != cache_root_res and cache_root_res not in p_res.parents:
                return False, None, None, f"cached file resolves outside cache root: {rel} -> {p_res}"
            if not p_res.is_file():
                return False, None, None, f"cached file missing: {rel}"
            actual_sha = sha256_file(p_res)
            if actual_sha != exp_sha_low or (pinned_sha and actual_sha != pinned_sha.lower()):
                return False, None, None, f"cached file hash mismatch: {rel}"
        except (OSError, ValueError, RuntimeError) as exc:
            return False, None, None, f"cached file unreadable ({rel}): {exc}"
    try:
        exe_raw = cache_dir / Path(*str(spec["exe_rel"]).split("/"))
        exe = exe_raw.resolve()
        nominal_parent = exe_raw.parent.resolve()
    except (OSError, ValueError, RuntimeError) as exc:
        return False, None, None, f"cached executable path unresolvable: {exc}"
    if exe != cache_root_res and cache_root_res not in exe.parents:
        return False, None, None, f"cached executable resolves outside cache root: {exe}"
    ok_dll, dll_err = check_windows_companions(exe, os_key)
    if not ok_dll:
        return False, None, None, dll_err
    # If exe.parent differs from the nominal platform-tools directory (e.g., symlinked binary),
    # also verify resolved containment & hashes of required companions adjacent to exe.parent.
    if exe.parent != nominal_parent:
        for rel in required_rels:
            exp_sha_low = str(files[rel]).lower()
            pinned_sha = pinned_hashes.get(rel)
            rel_parts = rel.split("/")
            sub_rel = Path(*rel_parts[1:]) if rel_parts and rel_parts[0] == "platform-tools" else Path(*rel_parts)
            try:
                adj = (exe.parent / sub_rel).resolve()
                if adj != cache_root_res and cache_root_res not in adj.parents:
                    return False, None, None, f"cached companion resolves outside cache root: {adj}"
                if not adj.is_file():
                    return False, None, None, f"resolved cached file missing: {adj}"
                adj_sha = sha256_file(adj)
                if adj_sha != exp_sha_low or (pinned_sha and adj_sha != pinned_sha.lower()):
                    return False, None, None, f"resolved cached file hash mismatch: {adj.name}"
            except (OSError, ValueError, RuntimeError) as exc:
                return False, None, None, f"resolved cached file unreadable ({rel}): {exc}"
    ok, ver, detail = probe_fastboot_binary(exe, min_ver=PLATFORM_TOOLS_VER_TUPLE, runner=runner)
    if not ok:
        return False, None, ver, detail
    return True, exe, ver, "cache verified"


def ensure_fastboot(
    *,
    release_dir: Path | None = None,
    work_dir: Path | None = None,
    explicit_fastboot: str | None = None,
    force_download: bool = False,
    os_key: str | None = None,
    can_auto_download: bool | None = None,
    runner: Callable[..., subprocess.CompletedProcess] = subprocess.run,
    opener_fn: Callable[[urllib.request.Request, float], object] | None = None,
    system_fastboot_finder: Callable[[str], list[Path] | Path | None] = iter_system_fastboot,
) -> Path:
    det_os, det_can = detect_host_platform()
    if os_key is None:
        os_key = det_os
    if can_auto_download is None:
        can_auto_download = det_can

    exe_name = "fastboot.exe" if os_key == "windows" else "fastboot"
    spec_pinned = OFFICIAL_ARCHIVES.get(os_key)
    pinned_files: dict[str, str] = (
        spec_pinned.get("file_sha256", {}) if isinstance(spec_pinned, dict) else {}  # type: ignore[assignment]
    )

    def _verify_pinned_in_dir(fb_path: Path) -> tuple[bool, str]:
        if not pinned_files:
            return True, ""
        # Always verify the exact executable file being returned against the pinned fastboot hash!
        exp_exe_sha = pinned_files.get(f"platform-tools/{exe_name}") or pinned_files.get(exe_name)
        if exp_exe_sha:
            try:
                if not fb_path.is_file() or sha256_file(fb_path) != exp_exe_sha.lower():
                    return False, f"executable failed pinned r{PLATFORM_TOOLS_VERSION} SHA-256 check: {fb_path.name}"
            except (OSError, ValueError, RuntimeError) as exc:
                return False, f"unreadable executable ({fb_path}): {exc}"
        for rel_key, exp_sha in pinned_files.items():
            rel_parts = rel_key.split("/")
            sub_rel = Path(*rel_parts[1:]) if rel_parts and rel_parts[0] == "platform-tools" else Path(*rel_parts)
            bf = fb_path.parent / sub_rel
            try:
                if not bf.is_file() or sha256_file(bf) != exp_sha.lower():
                    return False, f"file failed pinned r{PLATFORM_TOOLS_VERSION} SHA-256 check: {bf.name}"
            except (OSError, ValueError, RuntimeError) as exc:
                return False, f"unreadable file ({bf}): {exc}"
        return True, ""

    bundled_resolved: set[Path] = set()
    if release_dir is not None:
        for raw_cand in (
            release_dir / "dist" / "tools" / "platform-tools" / exe_name,
            release_dir / "tools" / "platform-tools" / exe_name,
        ):
            try:
                bundled_resolved.add(raw_cand.resolve())
            except (OSError, ValueError, RuntimeError):
                pass

    cache_parent = (work_dir if work_dir is not None else Path.cwd() / "out_installer") / "platform-tools"
    cache_dir = cache_parent / f"r{PLATFORM_TOOLS_VERSION}"

    def _is_in_managed_cache(raw: Path, resolved: Path) -> bool:
        # Check lexical containment even if an executable or directory points outside.
        # Also cover an aliased work directory, and fail closed on inaccessible roots.
        try:
            roots = (Path(os.path.abspath(cache_dir)), cache_parent.resolve() / cache_dir.name,
                     cache_dir.resolve())
            return any(path == root or root in path.parents
                       for path in (Path(os.path.abspath(raw)), resolved) for root in roots)
        except (OSError, ValueError, RuntimeError):
            return True

    # 1. Explicit override (--fastboot or WINSHENG_FASTBOOT) -> resolve absolute path BEFORE probing, fail closed
    env_fb = os.environ.get("WINSHENG_FASTBOOT")
    override_raw = explicit_fastboot if explicit_fastboot is not None else env_fb
    if override_raw is not None:
        cleaned = override_raw.strip().strip('"').strip("'")
        if not cleaned:
            raise RuntimeError("WINSHENG_FASTBOOT / --fastboot override is empty/whitespace!")
        try:
            raw_cand = Path(cleaned).expanduser()
            cand = raw_cand.resolve()
            is_f = cand.is_file()
        except (OSError, ValueError, RuntimeError) as exc:
            raise RuntimeError(f"Explicit fastboot override inaccessible ({cleaned}): {exc}") from exc
        if not is_f:
            raise RuntimeError(f"Explicit fastboot override not found: {cand}")
        ok_dll, dll_err = check_windows_companions(cand, os_key)
        if not ok_dll:
            raise RuntimeError(f"Explicit fastboot override incomplete: {dll_err}")
        # If explicit override points at bundled or cached r37.0.4 platform-tools, enforce pinned hashes strictly!
        in_managed_cache = _is_in_managed_cache(raw_cand, cand)
        is_managed_path = (cand in bundled_resolved) or in_managed_cache
        if is_managed_path:
            ok_pin, pin_err = _verify_pinned_in_dir(cand)
            if not ok_pin:
                raise RuntimeError(f"Explicit fastboot override failed pinned integrity check ({cand}): {pin_err}")
        ok, ver, detail = probe_fastboot_binary(cand, min_ver=MIN_FASTBOOT_VERSION, runner=runner)
        if not ok or ver is None:
            raise RuntimeError(f"Explicit fastboot override failed verification ({cand}): {detail}")
        _log(f"[OK] Using explicit fastboot v{format_ver(ver)}: {cand}")
        return cand

    # 2. Bundled Platform-Tools inside release package (works 100% offline & overrides stale PATH)
    #    Enforce exact pinned official r37.0.4 binary + companion hashes AND >= r37.0.4 version.
    rejected_bundled: set[Path] = set()
    if not force_download and release_dir is not None:
        bundled_candidates = (
            release_dir / "dist" / "tools" / "platform-tools" / exe_name,
            release_dir / "tools" / "platform-tools" / exe_name,
        )
        for raw_cand in bundled_candidates:
            try:
                cand = raw_cand.resolve()
                if not cand.is_file():
                    continue
            except (OSError, ValueError, RuntimeError) as exc:
                _log(f"[WARN] Skipping inaccessible bundled fastboot ({raw_cand}): {exc}")
                continue
            ok_dll, dll_err = check_windows_companions(cand, os_key)
            if not ok_dll:
                _log(f"[WARN] Skipping incomplete bundled fastboot ({dll_err})")
                rejected_bundled.add(cand)
                continue
            ok_pin, pin_err = _verify_pinned_in_dir(cand)
            if not ok_pin:
                _log(f"[WARN] Bundled platform-tools {pin_err}; checking cache/mirror...")
                rejected_bundled.add(cand)
                continue
            ok, ver, detail = probe_fastboot_binary(cand, min_ver=PLATFORM_TOOLS_VER_TUPLE, runner=runner)
            if ok and ver is not None:
                _log(f"[OK] Using bundled fastboot v{format_ver(ver)}: {cand}")
                return cand
            _log(f"[WARN] Bundled fastboot at {cand} rejected ({detail}); checking cache/mirror...")
            rejected_bundled.add(cand)

    # 3. Verified cached download in <work_dir>/platform-tools/r37.0.4 (serialized under _cache_lock)
    rejected_cache_roots: list[Path] = []
    rejected_cache_exes: set[Path] = set()
    if os_key in OFFICIAL_ARCHIVES:
        try:
            has_cache_parent = cache_parent.is_dir()
        except (OSError, ValueError, RuntimeError):
            has_cache_parent = False
        if has_cache_parent:
            try:
                with _cache_lock(cache_parent):
                    try:
                        has_cache_dir = cache_dir.is_dir()
                    except (OSError, ValueError, RuntimeError):
                        has_cache_dir = False
                    if has_cache_dir:
                        ok_c, exe_c, ver_c, reason_c = verify_cached_dir(cache_dir, os_key, runner=runner)
                        if ok_c and exe_c is not None and ver_c is not None:
                            _log(f"[OK] Using cached Platform-Tools fastboot v{format_ver(ver_c)}: {exe_c}")
                            return exe_c
                        _log(f"[WARN] Cached Platform-Tools at {cache_dir} invalid ({reason_c}); will refresh.")
                        try:
                            rejected_cache_roots.append(cache_dir.resolve())
                        except (OSError, ValueError, RuntimeError):
                            pass
                        for raw_ce in (cache_dir / "platform-tools" / exe_name, cache_dir / exe_name):
                            try:
                                if raw_ce.exists() or raw_ce.is_symlink():
                                    rejected_cache_exes.add(raw_ce.resolve())
                            except (OSError, ValueError, RuntimeError):
                                pass
            except (OSError, ValueError, RuntimeError) as exc:
                _log(f"[WARN] Cache check skipped ({exc}); checking system PATH...")

    # 4. System PATH fastboot (scan ALL PATH candidates; require Windows companion DLLs & modern version)
    #    NEVER accept a rejected bundled or rejected cached candidate via PATH fallback!
    stale_sys_msgs: list[str] = []
    if not force_download:
        raw_sys = system_fastboot_finder(os_key)
        sys_cands: list[Path]
        if raw_sys is None:
            sys_cands = []
        elif isinstance(raw_sys, Path):
            sys_cands = [raw_sys]
        else:
            sys_cands = list(raw_sys)

        min_sys = MIN_SYSTEM_FASTBOOT_AUTO if can_auto_download else MIN_FASTBOOT_VERSION
        for raw_fb in sys_cands:
            try:
                sys_fb = raw_fb.resolve()
                in_managed_cache_path = (
                    (sys_fb in rejected_cache_exes)
                    or any((sys_fb == root or root in sys_fb.parents) for root in rejected_cache_roots)
                    or _is_in_managed_cache(raw_fb, sys_fb)
                )
                if sys_fb in rejected_bundled or sys_fb in bundled_resolved or in_managed_cache_path:
                    stale_sys_msgs.append(f"{sys_fb}: rejected managed path")
                    _log(f"[WARN] Skipping managed bundled/cached fastboot on PATH ({sys_fb})")
                    continue
                ok_dll, dll_err = check_windows_companions(sys_fb, os_key)
                if not ok_dll:
                    stale_sys_msgs.append(f"{sys_fb}: {dll_err}")
                    _log(f"[WARN] Skipping incomplete system fastboot ({dll_err})")
                    continue
                ok_s, ver_s, detail_s = probe_fastboot_binary(sys_fb, min_ver=min_sys, runner=runner)
            except (OSError, ValueError, RuntimeError) as exc:
                stale_sys_msgs.append(f"{raw_fb}: {exc}")
                _log(f"[WARN] Skipping inaccessible system fastboot ({raw_fb}): {exc}")
                continue
            if ok_s and ver_s is not None:
                _log(f"[OK] Using system fastboot v{format_ver(ver_s)}: {sys_fb}")
                return sys_fb
            stale_sys_msgs.append(f"{sys_fb}: {detail_s}")
            _log(f"[WARN] System fastboot ({sys_fb}) rejected: {detail_s}")
        if stale_sys_msgs and can_auto_download:
            _log(f"[INFO] No suitable system fastboot found; provisioning latest Platform-Tools r{PLATFORM_TOOLS_VERSION}...")

    # 5. Auto-download pinned official Google Platform-Tools r37.0.4 (China-direct CDN primary), serialized by lock
    if not can_auto_download or os_key not in OFFICIAL_ARCHIVES:
        extra = f" ({'; '.join(stale_sys_msgs)})" if stale_sys_msgs else ""
        raise RuntimeError(
            f"No valid fastboot >= {format_ver(MIN_FASTBOOT_VERSION)} found on this host "
            f"(os={os_key}, auto-download unsupported for this architecture){extra}. "
            "Install a modern 'android-sdk-platform-tools' package from your distribution."
        )

    spec = OFFICIAL_ARCHIVES[os_key]
    fname = str(spec["filename"])
    exp_size = int(spec["size"])  # type: ignore[arg-type]
    exp_sha256 = str(spec["sha256"])
    required_rels: tuple[str, ...] = spec["required_rels"]  # type: ignore[assignment]
    urls = [base + fname for base in OFFICIAL_MIRROR_BASES]

    with _cache_lock(cache_parent):
        # Re-check cache under exclusive lock so concurrent installers never clobber a valid published cache
        try:
            recheck_dir = cache_dir.is_dir()
        except (OSError, ValueError, RuntimeError):
            recheck_dir = False
        if recheck_dir:
            ok_c2, exe_c2, ver_c2, _ = verify_cached_dir(cache_dir, os_key, runner=runner)
            if ok_c2 and exe_c2 is not None and ver_c2 is not None:
                _log(f"[OK] Using cached Platform-Tools fastboot v{format_ver(ver_c2)}: {exe_c2}")
                return exe_c2

        tmp_stage = Path(tempfile.mkdtemp(prefix=f".pt_r{PLATFORM_TOOLS_VERSION}_", dir=str(cache_parent)))
        stale_retired: Path | None = None
        try:
            zip_path = tmp_stage / fname
            extract_dir = tmp_stage / "extracted"
            try:
                download_verified_archive(urls, zip_path, exp_size, exp_sha256, opener_fn=opener_fn)
            except Exception as exc:
                manual_hint = (
                    f"\n  Manual download (China direct): {urls[0]}"
                    f"\n  Manual download (Global):       {urls[1]}"
                    f"\n  Extract into:                   <SharkyWoA-sheng>/dist/tools/platform-tools/"
                )
                raise RuntimeError(f"{exc}{manual_hint}") from exc

            safe_extract_platform_tools(zip_path, extract_dir, os_key)
            zip_path.unlink(missing_ok=True)
            write_cache_manifest(extract_dir, required_rels)

            staged_exe = (extract_dir / Path(*str(spec["exe_rel"]).split("/"))).resolve()
            ok_dll_new, dll_err_new = check_windows_companions(staged_exe, os_key)
            if not ok_dll_new:
                raise RuntimeError(f"Downloaded fastboot missing companion files: {dll_err_new}")
            ok_new, ver_new, detail_new = probe_fastboot_binary(
                staged_exe, min_ver=PLATFORM_TOOLS_VER_TUPLE, runner=runner
            )
            if not ok_new or ver_new is None:
                raise RuntimeError(f"Downloaded fastboot failed self-verification ({staged_exe}): {detail_new}")

            # Atomically retire any corrupt/stale cache_dir and publish extract_dir -> cache_dir
            if cache_dir.exists():
                stale_retired = cache_parent / f".pt_stale_{os.getpid()}_{time.time_ns()}"
                try:
                    os.replace(cache_dir, stale_retired)
                except OSError as exc:
                    raise RuntimeError(
                        f"Cannot atomically replace invalid cache directory {cache_dir} "
                        f"(may be in use by another process): {exc}"
                    ) from exc

            try:
                os.replace(extract_dir, cache_dir)
            except OSError as exc:
                raise RuntimeError(f"Atomic publication of Platform-Tools cache failed ({cache_dir}): {exc}") from exc

            # Final verification on the published cache directory before returning!
            ok_pub, exe_pub, ver_pub, reason_pub = verify_cached_dir(cache_dir, os_key, runner=runner)
            if not ok_pub or exe_pub is None or ver_pub is None:
                raise RuntimeError(f"Published Platform-Tools cache failed final verification: {reason_pub}")
            _log(f"[OK] Ready: Platform-Tools fastboot v{format_ver(ver_pub)} -> {exe_pub}")
            return exe_pub
        finally:
            shutil.rmtree(tmp_stage, ignore_errors=True)
            if stale_retired is not None:
                shutil.rmtree(stale_retired, ignore_errors=True)


def run_self_test() -> None:
    # 1. Version parser tests
    assert parse_fastboot_version("fastboot version 37.0.4-17106620\nInstalled as /x") == (37, 0, 4)
    assert parse_fastboot_version("fastboot version 1:34.0.4-1") == (34, 0, 4)
    assert parse_fastboot_version("fastboot version 28.0.3-5475833") == (28, 0, 3)
    assert parse_fastboot_version("garbage output") is None

    # 2. Platform / architecture detection
    assert detect_host_platform("Windows", "ARM64") == ("windows", True)
    assert detect_host_platform("Darwin", "arm64") == ("darwin", True)
    assert detect_host_platform("Linux", "x86_64") == ("linux", True)
    assert detect_host_platform("Linux", "aarch64") == ("linux", False)

    def make_runner(ver_map: dict[str, tuple[int, str]]):
        def _run(cmd, **kwargs):
            p = str(cmd[0])
            for key, (rc, out) in ver_map.items():
                if key in p:
                    return subprocess.CompletedProcess(cmd, rc, out, "")
            return subprocess.CompletedProcess(cmd, 1, "", "unknown binary")
        return _run

    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        rel = tmp / "release"
        work = tmp / "work"

        # 3. Bundled fastboot takes priority over stale system fastboot (and checks Windows DLLs)
        bundled_dir = rel / "dist" / "tools" / "platform-tools"
        bundled_dir.mkdir(parents=True)
        bundled_exe = bundled_dir / "fastboot.exe"
        bundled_exe.write_bytes(b"FAKE_WIN_FB_3704")
        sys_stale = tmp / "sys_old" / "fastboot.exe"
        sys_stale.parent.mkdir()
        sys_stale.write_bytes(b"FAKE_OLD_FB")

        # Missing companion DLLs -> bundled rejected!
        ok_dll, _ = check_windows_companions(bundled_exe, "windows")
        assert not ok_dll
        (bundled_dir / "AdbWinApi.dll").write_bytes(b"DLL1")
        (bundled_dir / "AdbWinUsbApi.dll").write_bytes(b"DLL2")
        assert check_windows_companions(bundled_exe, "windows")[0]

        orig_win_hashes = dict(OFFICIAL_ARCHIVES["windows"]["file_sha256"])  # type: ignore[arg-type]
        try:
            OFFICIAL_ARCHIVES["windows"]["file_sha256"] = {
                "platform-tools/fastboot.exe": sha256_file(bundled_exe),
                "platform-tools/AdbWinApi.dll": sha256_file(bundled_dir / "AdbWinApi.dll"),
                "platform-tools/AdbWinUsbApi.dll": sha256_file(bundled_dir / "AdbWinUsbApi.dll"),
            }
            # Bundled fastboot < 37.0.4 MUST be rejected even with matching files!
            ok_old_b = False
            try:
                ensure_fastboot(
                    release_dir=rel,
                    work_dir=work,
                    os_key="windows",
                    can_auto_download=False,
                    runner=make_runner({"release": (0, "fastboot version 34.0.0-1111111\n")}),
                    system_fastboot_finder=lambda _: [],
                )
            except RuntimeError:
                ok_old_b = True
            assert ok_old_b, "Bundled fastboot 34.0.0 should have been rejected!"

            res = ensure_fastboot(
                release_dir=rel,
                work_dir=work,
                os_key="windows",
                can_auto_download=True,
                runner=make_runner({
                    "release": (0, "fastboot version 37.0.4-17106620\n"),
                    "sys_old": (0, "fastboot version 30.0.5-6877874\n"),
                }),
                system_fastboot_finder=lambda _: sys_stale,
            )
            assert res == bundled_exe.resolve()
        finally:
            OFFICIAL_ARCHIVES["windows"]["file_sha256"] = orig_win_hashes

        # 4. Explicit WINSHENG_FASTBOOT override rejects stale/missing (fail-closed)
        try:
            ensure_fastboot(
                explicit_fastboot=str(sys_stale),
                os_key="windows",
                runner=make_runner({"sys_old": (0, "fastboot version 30.0.5-6877874\n")}),
            )
            raise AssertionError("Should reject stale explicit fastboot!")
        except RuntimeError:
            pass

        # 5. Zip-Slip, symlink, and zip-bomb rejections
        bad_zips = [
            ("slip.zip", "../evil.txt", b"x", 0),
            ("abs.zip", "/etc/evil", b"x", 0),
            ("outside.zip", "other/fastboot", b"x", 0),
            ("winbs.zip", "platform-tools\\..\\evil", b"x", 0),
            ("symlink.zip", "platform-tools/fastboot", b"/bin/sh", (stat.S_IFLNK | 0o777) << 16),
        ]
        for zname, entry, payload, ext_attr in bad_zips:
            zp = tmp / zname
            with zipfile.ZipFile(zp, "w") as zf:
                zi = zipfile.ZipInfo(entry)
                zi.external_attr = ext_attr
                zf.writestr(zi, payload)
            try:
                safe_extract_platform_tools(zp, tmp / f"out_{zname}", "linux")
                raise AssertionError(f"Should have rejected unsafe zip {zname}!")
            except RuntimeError:
                pass

        # 6. Full auto-download + SHA-256 verification + cache hit + tampered cache recovery
        good_zip = tmp / "good_linux.zip"
        with zipfile.ZipFile(good_zip, "w") as zf:
            zi1 = zipfile.ZipInfo("platform-tools/fastboot")
            zi1.external_attr = (stat.S_IFREG | 0o755) << 16
            zf.writestr(zi1, b"ELF_FAKE_FASTBOOT_3704")
            zi2 = zipfile.ZipInfo("platform-tools/lib64/libc++.so")
            zi2.external_attr = (stat.S_IFREG | 0o644) << 16
            zf.writestr(zi2, b"ELF_FAKE_LIBCPP")
        good_bytes = good_zip.read_bytes()
        good_sha = hashlib.sha256(good_bytes).hexdigest()

        # Temporarily patch OFFICIAL_ARCHIVES['linux'] in-memory for offline download test
        orig_linux = dict(OFFICIAL_ARCHIVES["linux"])
        try:
            OFFICIAL_ARCHIVES["linux"] = {
                "filename": "platform-tools_r37.0.4-linux.zip",
                "size": len(good_bytes),
                "sha256": good_sha,
                "exe_rel": "platform-tools/fastboot",
                "required_rels": ("platform-tools/fastboot", "platform-tools/lib64/libc++.so"),
                "file_sha256": {
                    "platform-tools/fastboot": hashlib.sha256(b"ELF_FAKE_FASTBOOT_3704").hexdigest(),
                    "platform-tools/lib64/libc++.so": hashlib.sha256(b"ELF_FAKE_LIBCPP").hexdigest(),
                },
            }

            # 6a. Corrupt mirror #1 -> cleanly falls back to mirror #2
            calls: list[str] = []

            class _FakeResp:
                def __init__(self, data: bytes, final_url: str) -> None:
                    self._data = data
                    self._pos = 0
                    self._url = final_url

                def __enter__(self):
                    return self

                def __exit__(self, *a):
                    return False

                def geturl(self) -> str:
                    return self._url

                def read(self, n: int) -> bytes:
                    if self._pos >= len(self._data):
                        return b""
                    out = self._data[self._pos : self._pos + n]
                    self._pos += len(out)
                    return out

            def fake_opener(req: urllib.request.Request, timeout_s: float):
                u = req.full_url
                calls.append(u)
                if "googledownloads.cn" in u:
                    # Simulate truncated/corrupt primary -> must reject & fallback
                    return _FakeResp(good_bytes[:-4] + b"BAD!", u)
                return _FakeResp(good_bytes, u)

            work2 = tmp / "work_dl"
            got_exe = ensure_fastboot(
                release_dir=None,
                work_dir=work2,
                os_key="linux",
                can_auto_download=True,
                runner=make_runner({
                    "r37.0.4": (0, "fastboot version 37.0.4-17106620\n"),
                    "sys_old": (0, "fastboot version 31.0.3-7562133\n"),
                }),
                opener_fn=fake_opener,
                system_fastboot_finder=lambda _: sys_stale,
            )
            assert len(calls) == 2 and "googledownloads.cn" in calls[0] and "dl.google.com" in calls[1]
            assert got_exe.is_file()
            if os.name == "posix":
                assert (got_exe.stat().st_mode & 0o111) != 0

            # 6b. Second run uses verified cache with ZERO network calls
            calls.clear()
            got_cached = ensure_fastboot(
                release_dir=None,
                work_dir=work2,
                os_key="linux",
                can_auto_download=True,
                runner=make_runner({"r37.0.4": (0, "fastboot version 37.0.4-17106620\n")}),
                opener_fn=fake_opener,
                system_fastboot_finder=lambda _: None,
            )
            assert got_cached == got_exe and len(calls) == 0

            # 6c. Tampering with cached binary invalidates cache & forces clean re-download
            got_exe.write_bytes(b"TAMPERED!")
            got_redl = ensure_fastboot(
                release_dir=None,
                work_dir=work2,
                os_key="linux",
                can_auto_download=True,
                runner=make_runner({"r37.0.4": (0, "fastboot version 37.0.4-17106620\n")}),
                opener_fn=fake_opener,
                system_fastboot_finder=lambda _: None,
            )
            assert got_redl == got_exe and len(calls) == 2 and got_exe.read_bytes() == b"ELF_FAKE_FASTBOOT_3704"

            # 6d. Non-HTTPS final URL downgrade rejected!
            try:
                download_verified_archive(
                    ["https://googledownloads.cn/android/repository/platform-tools_r37.0.4-linux.zip"],
                    tmp / "downgrade.zip",
                    len(good_bytes),
                    good_sha,
                    opener_fn=lambda req, t: _FakeResp(good_bytes, "http://evil.example/pt.zip"),
                )
                raise AssertionError("Should reject HTTP downgrade redirect!")
            except RuntimeError:
                pass

            # 6e. Invalid JSON manifest (null / array) safely triggers cache recovery without AttributeError!
            for bad_json in ("null\n", "[]\n"):
                (work2 / "platform-tools" / f"r{PLATFORM_TOOLS_VERSION}" / ".verified.json").write_text(
                    bad_json, encoding="utf-8"
                )
                calls.clear()
                got_rec = ensure_fastboot(
                    release_dir=None,
                    work_dir=work2,
                    os_key="linux",
                    can_auto_download=True,
                    runner=make_runner({"r37.0.4": (0, "fastboot version 37.0.4-17106620\n")}),
                    opener_fn=fake_opener,
                    system_fastboot_finder=lambda _: [],
                )
                assert got_rec == got_exe and len(calls) == 2
        finally:
            OFFICIAL_ARCHIVES["linux"] = orig_linux

        # 7. Linux ARM64 (no auto-download) scans ALL PATH entries (stale first -> valid second!)
        arm_old = tmp / "arm_old" / "fastboot"
        arm_old.parent.mkdir()
        arm_old.write_bytes(b"ARM64_OLD")
        arm_fb = tmp / "arm_fb" / "fastboot"
        arm_fb.parent.mkdir()
        arm_fb.write_bytes(b"ARM64_FB")
        got_arm = ensure_fastboot(
            release_dir=None,
            work_dir=work,
            os_key="linux",
            can_auto_download=False,
            runner=make_runner({
                "arm_old": (0, "fastboot version 29.0.6-6198805\n"),
                "arm_fb": (0, "fastboot version 1:34.0.4-1\n"),
            }),
            system_fastboot_finder=lambda _: [arm_old, arm_fb],
        )
        assert got_arm == arm_fb.resolve()

        # 8. Windows system PATH candidate without companion DLLs is skipped in favor of next valid PATH entry!
        win_nodll = tmp / "win_nodll" / "fastboot.exe"
        win_nodll.parent.mkdir()
        win_nodll.write_bytes(b"WIN_FB_NODLL")
        win_good = tmp / "win_good" / "fastboot.exe"
        win_good.parent.mkdir()
        win_good.write_bytes(b"WIN_FB_GOOD")
        (win_good.parent / "AdbWinApi.dll").write_bytes(b"DLL1")
        (win_good.parent / "AdbWinUsbApi.dll").write_bytes(b"DLL2")
        got_win_sys = ensure_fastboot(
            release_dir=None,
            work_dir=work,
            os_key="windows",
            can_auto_download=True,
            runner=make_runner({
                "win_nodll": (0, "fastboot version 37.0.4-17106620\n"),
                "win_good": (0, "fastboot version 36.0.0-12345\n"),
            }),
            system_fastboot_finder=lambda _: [win_nodll, win_good],
        )
        assert got_win_sys == win_good.resolve()

        # 9. Explicit relative override ('./fastboot') MUST probe the resolved absolute path (not bare 'fastboot')!
        rel_dir = tmp / "rel_cwd"
        rel_dir.mkdir()
        rel_fb = rel_dir / "fastboot"
        rel_fb.write_bytes(b"REL_FB")
        probed_cmds: list[str] = []

        def record_runner(cmd, **kwargs):
            probed_cmds.append(str(cmd[0]))
            return subprocess.CompletedProcess(cmd, 0, "fastboot version 37.0.4-17106620\n", "")

        old_cwd = os.getcwd()
        try:
            os.chdir(rel_dir)
            got_rel = ensure_fastboot(
                explicit_fastboot="./fastboot",
                os_key="linux",
                runner=record_runner,
            )
            assert got_rel == rel_fb.resolve()
            assert probed_cmds == [str(rel_fb.resolve())], f"Probed {probed_cmds}, expected {[str(rel_fb.resolve())]}"
        finally:
            os.chdir(old_cwd)

        try:
            ensure_fastboot(
                release_dir=None,
                work_dir=work,
                os_key="linux",
                can_auto_download=False,
                runner=make_runner({"arm_fb": (0, "fastboot version 29.0.6-6198805\n")}),
                system_fastboot_finder=lambda _: [arm_fb],
            )
            raise AssertionError("Should reject ancient fastboot on Linux ARM64!")
        except RuntimeError:
            pass

        # 10. Lossy codepage round-trip detection (e.g. CP932 U+301C -> U+FF5E, CP950 U+2022 -> U+2027)
        assert _encode_lossless_line("C:\\tools\\fastboot.exe", "cp932") == b"C:\\tools\\fastboot.exe\r\n"
        assert _encode_lossless_line("C:\\\u301c\\fastboot.exe", "cp932") is None
        assert _encode_lossless_line("C:\\\u2022\\fastboot.exe", "cp950") is None

    _log("[PASS] ensure_fastboot.py self-test: bundled priority, SHA-256, mirror fallback, Zip-Slip/symlink, tamper/JSON recovery, PATH scan, DLL, relative override & codepage checks ALL PASSED!")


def _encode_lossless_line(text: str, enc: str) -> bytes | None:
    """Encode text + CRLF in enc ONLY if decoding back is 100% lossless (catches CP932/CP950 silent substitutions)."""
    try:
        raw = text.encode(enc, errors="strict")
        if raw.decode(enc, errors="strict") != text:
            return None
        return raw + b"\r\n"
    except UnicodeError:
        return None


def _write_out_file(out_path: Path, resolved_path: Path) -> None:
    """Write resolved path for shell / Windows cmd.exe consumption (lossless console codepage safe on Windows)."""
    out_path.parent.mkdir(parents=True, exist_ok=True)
    text = str(resolved_path)
    if sys.platform == "win32":
        enc = "mbcs"
        try:
            import ctypes
            cp = ctypes.windll.kernel32.GetConsoleCP()
            if cp:
                enc = f"cp{cp}"
        except Exception:
            pass
        encoded = _encode_lossless_line(text, enc)
        if encoded is None:
            # Fall back to Windows 8.3 short path if current console codepage cannot losslessly represent the path
            try:
                import ctypes
                buf = ctypes.create_unicode_buffer(32768)
                n = ctypes.windll.kernel32.GetShortPathNameW(text, buf, len(buf))
                if n and n < len(buf):
                    encoded = _encode_lossless_line(buf.value, enc)
            except Exception as exc:
                raise RuntimeError(
                    f"Resolved fastboot path {text!r} cannot be losslessly represented in Windows console codepage {enc}: {exc}"
                ) from exc
        if encoded is None:
            raise RuntimeError(
                f"Resolved fastboot path {text!r} cannot be losslessly represented in Windows console codepage {enc}"
            )
        out_path.write_bytes(encoded)
    else:
        out_path.write_text(text + "\n", encoding="utf-8")


def main() -> int:
    ap = argparse.ArgumentParser(description="Provision & verify Android Platform-Tools fastboot for SharkyWoA-sheng")
    ap.add_argument("--release-dir", type=Path, default=None, help="SharkyWoA-sheng release root (checks dist/tools/platform-tools)")
    ap.add_argument("--work-dir", type=Path, default=None, help="Writable work directory for verified r37.0.4 cache")
    ap.add_argument("--fastboot", default=None, help="Explicit fastboot binary override")
    ap.add_argument("--force-download", action="store_true", help="Ignore system PATH and provision pinned r37.0.4")
    ap.add_argument("--out-file", type=Path, default=None, help="Optional file path to receive the resolved fastboot path")
    ap.add_argument("--self-test", action="store_true", help="Run built-in offline verification suite")
    args = ap.parse_args()

    if args.self_test:
        run_self_test()
        return 0

    try:
        resolved = ensure_fastboot(
            release_dir=args.release_dir.resolve() if args.release_dir is not None else None,
            work_dir=args.work_dir.resolve() if args.work_dir is not None else None,
            explicit_fastboot=args.fastboot,
            force_download=args.force_download,
        )
        if args.out_file is not None:
            _write_out_file(args.out_file, resolved)
            return 0
        print(str(resolved), flush=True)
        return 0
    except Exception as exc:
        _log(f"[ERROR] {exc}")
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
