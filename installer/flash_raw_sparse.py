#!/usr/bin/env python3
"""
flash_raw_sparse.py - Stream-flash a large raw image to a Fastboot partition
in 448 MiB Android sparse chunks, requiring only ~448 MiB of temporary host
disk space (instead of doubling an 8 GiB image to convert raw -> sparse).

Works identically to fastboot's own sparse_file_resparse(): each chunk is a
valid Android sparse image (magic 0xED26FF3A, blk_sz=4096) with a leading
DONT_CARE skip to the chunk's byte offset, followed by RAW non-zero blocks
(or FILL for zero runs), followed by a trailing DONT_CARE to total size.
"""
from __future__ import annotations

import argparse
import os
import shutil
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


def validate_chunk_size(chunk_mib: int) -> None:
    # A RAW chunk's 32-bit total_sz includes the 12-byte header.
    if not 1 <= chunk_mib <= 4095:
        raise ValueError("chunk size must be between 1 and 4095 MiB")


def emit_dont_care(chunks: list[tuple[int, int, bytes | memoryview]], nblks: int) -> None:
    # Each sparse chunk header holds uint32 chunk_sz; split if needed
    while nblks > 0:
        step = min(nblks, 0x7FFFFFFF)
        chunks.append((CHUNK_DONT_CARE, step, b""))
        nblks -= step


def write_slice(wf, data: memoryview, start_blk: int, total_blks: int) -> None:
    count_blks = len(data) // BLK_SZ
    # DONT_CARE protects other slices. Every block in this slice must
    # overwrite the old partition, even when the entire slice is zero.
    chunks: list[tuple[int, int, bytes | memoryview]] = []
    emit_dont_care(chunks, start_blk)
    step = 256
    zero = bytes(step * BLK_SZ)
    for i in range(0, count_blks, step):
        run = min(step, count_blks - i)
        seg = data[i * BLK_SZ : (i + run) * BLK_SZ]
        end = (i + run) * BLK_SZ
        kind = CHUNK_FILL if seg.tobytes() == zero[:len(seg)] else CHUNK_RAW
        if chunks and chunks[-1][0] == kind:
            run += chunks.pop()[1]
        payload = bytes(4) if kind == CHUNK_FILL else data[end - run * BLK_SZ:end]
        chunks.append((kind, run, payload))

    tail_blks = total_blks - (start_blk + count_blks)
    if tail_blks > 0:
        emit_dont_care(chunks, tail_blks)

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


def flash_raw_in_sparse_chunks(
    raw_path: Path,
    partition: str,
    serial: str | None = None,
    chunk_mib: int = 448,
) -> None:
    validate_chunk_size(chunk_mib)
    total_bytes = raw_path.stat().st_size
    if not total_bytes or total_bytes > 0xFFFFFFFF * BLK_SZ:
        raise ValueError(f"Invalid raw image size for Android sparse format: {total_bytes}")
    if total_bytes % BLK_SZ != 0:
        raise ValueError(f"{raw_path} size ({total_bytes}) is not a multiple of {BLK_SZ}")
    total_blks = total_bytes // BLK_SZ
    fb_base = [_fastboot_exe()]
    if serial:
        fb_base += ["-s", serial]

    tmp_dir = raw_path.parent
    # Keep room for sparse headers and other host writes, never grow a user limit.
    free_mib = shutil.disk_usage(tmp_dir).free // (1024 * 1024)
    if free_mib <= 128:
        raise OSError(f"Insufficient free space for sparse slices in {tmp_dir}")
    chunk_mib = min(chunk_mib, free_mib - 128)
    slice_blks = chunk_mib * 1024 * 1024 // BLK_SZ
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
            data = memoryview(rf.read(count_blks * BLK_SZ))
            if len(data) != count_blks * BLK_SZ:
                raise OSError(f"Short read from {raw_path} at block {start_blk}")

            fd, tmp_name = tempfile.mkstemp(prefix=f"winstage_s{s_idx:02d}_", suffix=".simg", dir=str(tmp_dir))
            tmp_path = Path(tmp_name)
            try:
                with os.fdopen(fd, "wb") as wf:
                    write_slice(wf, data, start_blk, total_blks)
                del data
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

    validate_chunk_size(args.chunk_mib)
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