#!/usr/bin/env python3
"""
flash_raw_sparse.py - Stream-flash a large raw image to a Fastboot partition
in 512 MiB Android sparse chunks, requiring only ~512 MiB of temporary host
disk space (instead of doubling an 8 GiB image to convert raw -> sparse).

Works identically to fastboot's own sparse_file_resparse(): each chunk is a
valid Android sparse image (magic 0xED26FF3A, blk_sz=4096) with a leading
DONT_CARE skip to the chunk's byte offset, followed by RAW non-zero blocks
(or DONT_CARE for zero runs), followed by a trailing DONT_CARE to total size.
"""
from __future__ import annotations

import argparse
import os
import struct
import subprocess
import tempfile
from pathlib import Path

SPARSE_MAGIC = 0xED26FF3A
CHUNK_RAW = 0xCAC1
CHUNK_FILL = 0xCAC2
CHUNK_DONT_CARE = 0xCAC3
BLK_SZ = 4096


def _fastboot_exe() -> str:
    if "WINSHENG_FASTBOOT" in os.environ:
        fb = os.environ["WINSHENG_FASTBOOT"].strip()
        if not fb:
            raise ValueError("WINSHENG_FASTBOOT environment variable is set but empty/whitespace")
        return fb
    return "fastboot"


def is_android_sparse(path: Path) -> bool:
    with open(path, "rb") as f:
        hdr = f.read(4)
    return len(hdr) == 4 and struct.unpack("<I", hdr)[0] == SPARSE_MAGIC


def emit_dont_care(chunks: list[tuple[int, int, bytes]], nblks: int) -> None:
    # Each sparse chunk header holds uint32 chunk_sz; split if needed
    while nblks > 0:
        step = min(nblks, 0x7FFFFFFF)
        chunks.append((CHUNK_DONT_CARE, step, b""))
        nblks -= step


def flash_raw_in_sparse_chunks(
    raw_path: Path,
    partition: str,
    serial: str | None = None,
    chunk_mib: int = 448,
) -> None:
    total_bytes = raw_path.stat().st_size
    if total_bytes % BLK_SZ != 0:
        raise ValueError(f"{raw_path} size ({total_bytes}) is not a multiple of {BLK_SZ}")
    total_blks = total_bytes // BLK_SZ
    slice_blks = (chunk_mib * 1024 * 1024) // BLK_SZ
    num_slices = (total_blks + slice_blks - 1) // slice_blks

    fb_base = [_fastboot_exe()]
    if serial:
        fb_base += ["-s", serial]

    zero_blk = b"\x00" * BLK_SZ
    tmp_dir = raw_path.parent
    # Auto-clamp slice size to available host disk space so low-disk hosts never hit ENOSPC
    import shutil
    free_mib = shutil.disk_usage(tmp_dir).free // (1024 * 1024)
    if free_mib < chunk_mib + 128:
        chunk_mib = max(32, min(chunk_mib, max(32, free_mib - 128)))
        slice_blks = (chunk_mib * 1024 * 1024) // BLK_SZ
        num_slices = (total_blks + slice_blks - 1) // slice_blks

    print(
        f"[INFO] Streaming {total_bytes // (1024 * 1024)} MiB raw image -> '{partition}' "
        f"in {num_slices} sparse slices ({chunk_mib} MiB max temp disk)..."
    )

    with open(raw_path, "rb") as rf:
        for s_idx in range(num_slices):
            start_blk = s_idx * slice_blks
            count_blks = min(slice_blks, total_blks - start_blk)
            rf.seek(start_blk * BLK_SZ)
            data = rf.read(count_blks * BLK_SZ)

            # Build sparse chunk list for this slice, skipping pure-zero runs
            chunks: list[tuple[int, int, bytes]] = []
            if start_blk > 0:
                emit_dont_care(chunks, start_blk)

            has_data = False
            i = 0
            # Scan in 1 MiB (256-block) superblocks: emit CHUNK_FILL(0) for zero runs
            # inside this slice so stale UFS data (e.g. FAT tables/dirs) is cleanly zeroed.
            step = 256
            zero_super = b"\x00" * (step * BLK_SZ)
            while i < count_blks:
                run = min(step, count_blks - i)
                seg = data[i * BLK_SZ : (i + run) * BLK_SZ]
                if (run == step and seg == zero_super) or (run != step and seg == zero_blk * run):
                    if chunks and chunks[-1][0] == CHUNK_FILL:
                        prev_t, prev_n, prev_b = chunks[-1]
                        chunks[-1] = (prev_t, prev_n + run, prev_b)
                    else:
                        chunks.append((CHUNK_FILL, run, b"\x00\x00\x00\x00"))
                else:
                    # Coalesce adjacent RAW runs using mutable bytearray (O(N), zero swap!)
                    if chunks and chunks[-1][0] == CHUNK_RAW:
                        prev_t, prev_n, prev_b = chunks[-1]
                        prev_b.extend(seg)
                        chunks[-1] = (prev_t, prev_n + run, prev_b)
                    else:
                        chunks.append((CHUNK_RAW, run, bytearray(seg)))
                    has_data = True
                i += run

            if not has_data:
                print(f"  [{s_idx + 1}/{num_slices}] offset {start_blk * BLK_SZ // (1024 * 1024)} MiB: all zeros (zero-fill skipped)")
                continue

            tail_blks = total_blks - (start_blk + count_blks)
            if tail_blks > 0:
                emit_dont_care(chunks, tail_blks)

            fd, tmp_name = tempfile.mkstemp(prefix=f"winstage_s{s_idx:02d}_", suffix=".simg", dir=str(tmp_dir))
            tmp_path = Path(tmp_name)
            try:
                with os.fdopen(fd, "wb") as wf:
                    wf.write(
                        struct.pack(
                            "<IHHHHIIII",
                            SPARSE_MAGIC, 1, 0, 28, 12, BLK_SZ, total_blks, len(chunks), 0,
                        )
                    )
                    for ctype, nblks, payload in chunks:
                        wf.write(struct.pack("<HHII", ctype, 0, nblks, 12 + len(payload)))
                        if payload:
                            wf.write(payload)
                mb = tmp_path.stat().st_size // (1024 * 1024)
                print(f"  [{s_idx + 1}/{num_slices}] flashing {mb} MiB (offset {start_blk * BLK_SZ // (1024 * 1024)} MiB)...", flush=True)
                subprocess.check_call(fb_base + ["flash", partition, str(tmp_path)])
            finally:
                tmp_path.unlink(missing_ok=True)

    print(f"[OK] Finished streaming raw image to '{partition}'!")


def main() -> int:
    ap = argparse.ArgumentParser(description="Stream-flash raw image to Fastboot in 448 MiB sparse slices")
    ap.add_argument("--serial", default=None, help="Fastboot device serial")
    ap.add_argument("--partition", required=True, help="Target partition name")
    ap.add_argument("--image", type=Path, required=True, help="Input raw or sparse image")
    ap.add_argument("--chunk-mib", type=int, default=448, help="Max MiB per sparse slice (default 448)")
    args = ap.parse_args()

    if is_android_sparse(args.image):
        cmd = [_fastboot_exe()]
        if args.serial:
            cmd += ["-s", args.serial]
        cmd += ["-S", f"{args.chunk_mib}M", "flash", args.partition, str(args.image)]
        subprocess.check_call(cmd)
    else:
        flash_raw_in_sparse_chunks(args.image, args.partition, args.serial, args.chunk_mib)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
