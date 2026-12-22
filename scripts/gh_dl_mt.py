#!/usr/bin/env python3
"""
gh_dl_mt.py - Multi-threaded (16-connection) GitHub Actions artifact downloader.
Uses aria2c if installed, otherwise built-in 16-thread HTTP Range downloader.
Usage: gh_dl_mt.py <owner/repo> <run_id> <output_dir>
"""
import concurrent.futures
import json
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
import zipfile
from pathlib import Path


class RangeIgnored(Exception):
    pass


def download_range_mt(url: str, dst: Path, threads: int = 16) -> None:
    if threads < 1:
        raise ValueError("Expected at least one download worker")
    try:
        with urllib.request.urlopen(urllib.request.Request(url, method="HEAD"), timeout=60) as resp:
            total = int(resp.headers.get("Content-Length", "0"))
            ranges = resp.headers.get("Accept-Ranges", "").lower() == "bytes"
    except urllib.error.HTTPError as exc:
        if exc.code not in (405, 501):
            raise
        total, ranges = 0, False

    def stream() -> None:
        with urllib.request.urlopen(url, timeout=60) as resp, tmp.open("wb") as f:
            if resp.status != 200:
                raise OSError(f"Expected full download, got HTTP {resp.status}")
            size = int(resp.headers.get("Content-Length", "0"))
            shutil.copyfileobj(resp, f, length=1024 * 1024)
            if any(expected and f.tell() != expected for expected in (total, size)):
                raise OSError("Incomplete artifact download")

    chunk = (total + threads - 1) // threads

    def fetch(start: int) -> None:
        end = min(total - 1, start + chunk - 1)
        request = urllib.request.Request(url, headers={"Range": f"bytes={start}-{end}"})
        with urllib.request.urlopen(request, timeout=60) as resp:
            if resp.status == 200:
                raise RangeIgnored
            if resp.status != 206 or resp.headers.get("Content-Range") != f"bytes {start}-{end}/{total}":
                raise OSError("Incorrect artifact byte range")
            remaining = end - start + 1
            with tmp.open("r+b") as f:
                f.seek(start)
                while remaining:
                    data = resp.read(min(remaining, 1024 * 1024))
                    if not data:
                        raise OSError("Truncated artifact byte range")
                    f.write(data)
                    remaining -= len(data)
                if resp.read(1):
                    raise OSError("Oversized artifact byte range")

    with tempfile.TemporaryDirectory(dir=dst.parent) as work:
        tmp = Path(work) / "download.part"
        if total < 2 * 1024 * 1024 or not ranges or threads == 1:
            stream()
        else:
            with tmp.open("wb") as f:
                f.truncate(total)
            try:
                # Probe before starting the remaining workers. Some proxies ignore Range.
                fetch(0)
                with concurrent.futures.ThreadPoolExecutor(max_workers=threads) as pool:
                    list(pool.map(fetch, range(chunk, total, chunk)))
            except RangeIgnored:
                stream()
        tmp.replace(dst)


def main() -> int:
    if len(sys.argv) != 4:
        print("Usage: gh_dl_mt.py <owner/repo> <run_id> <output_dir>")
        return 1
    repo, run_id, out_dir = sys.argv[1], sys.argv[2], Path(sys.argv[3])
    out_dir.mkdir(parents=True, exist_ok=True)
    token = subprocess.check_output(["gh", "auth", "token"], text=True).strip()
    pages = json.loads(subprocess.check_output([
        "gh", "api", "--paginate", "--slurp", f"repos/{repo}/actions/runs/{run_id}/artifacts?per_page=100",
    ]))
    artifacts = [a for page in pages for a in page["artifacts"] if not a.get("expired")]
    if not artifacts:
        raise RuntimeError(f"No available artifacts for {repo} run {run_id}")
    aria2 = shutil.which("aria2c")
    for a in artifacts:
        name = a["name"]
        url = a["archive_download_url"]
        loc = subprocess.check_output(
            ["curl", "-sI", "-H", f"Authorization: Bearer {token}", "-H", "Accept: application/vnd.github+json", url],
            text=True,
        )
        dl_url = None
        for line in loc.splitlines():
            if line.lower().startswith("location:"):
                dl_url = line.split(":", 1)[1].strip()
                break
        if not dl_url:
            # Some endpoints do not return redirects on HEAD. Let gh handle GET.
            subprocess.run(["gh", "run", "download", run_id, "--repo", repo, "--name", name,
                            "--dir", str(out_dir / name)], check=True)
            continue
        with tempfile.TemporaryDirectory(dir=out_dir) as work:
            zip_path = Path(work) / f"{name}.zip"
            if aria2:
                subprocess.check_call([
                    aria2, "-x", "16", "-s", "16", "-k", "1M",
                    "--allow-overwrite=true", "--console-log-level=warn",
                    "-d", work, "-o", f"{name}.zip", dl_url,
                ])
            else:
                download_range_mt(dl_url, zip_path, threads=16)
            dest = out_dir / name
            dest.mkdir(parents=True, exist_ok=True)
            with zipfile.ZipFile(zip_path, "r") as zf:
                zf.extractall(dest)
        print(f"[OK] 16-thread downloaded & extracted {repo}:{name} -> {dest}")
    return 0

if __name__ == "__main__":
    sys.exit(main())