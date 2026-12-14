#!/usr/bin/env python3
"""
patch_dualboot.py - Single-slot Multi-OS (edk2-msm BootShim.Dualboot) boot.img
patcher, lossless updater, unpatcher, and inspector for Xiaomi Pad 6S Pro (sheng).

Matches WinShengUefiCore.h and BootShim/BootShim.Dualboot.S bit-for-bit.
Zero external dependencies (Python 3 stdlib only).

Usage:
  python3 patch_dualboot.py inspect <boot.img>
  python3 patch_dualboot.py patch --boot <stock_or_patched.img> --shim <BootShim.Dualboot.bin> --fd <SILICIUM_UEFI.fd> --out <boot_dualboot.img>
  python3 patch_dualboot.py unpatch --boot <boot_dualboot.img> --out <boot_stock.img>
  python3 patch_dualboot.py --self-test [--shim <BootShim.Dualboot.bin>]
"""
from __future__ import annotations

import argparse
import gzip
import struct
import sys
from pathlib import Path

SECTOR_SIZE = 4096
ALIGN_2M = 2 * 1024 * 1024
BOOT_V4_HEADER_SIZE = 1584
BOOT_V4_SIG_OFFSET = 1580
ANDROID_MAGIC = b"ANDROID!"
ARM64_MAGIC = b"ARM\x64"
DUALBOOT_SIG = b"EDK2-MSM"
EXT_SIG = b"SHKYDB01"
UNC_SIG = b"UNCOMPRESSED_IMG"

MIN_SHIM_SIZE = 112
MAX_SHIM_SIZE = 512
MIN_FD_SIZE = 64 * 1024
MAX_FD_SIZE = 16 * 1024 * 1024
MIN_KERNEL_SIZE = 4 * 1024 * 1024
MAX_BOOT_SIZE = 192 * 1024 * 1024
MAX_UNCOMP_KERNEL_SIZE = 128 * 1024 * 1024


def align_up(v: int, a: int) -> int:
    return (v + (a - 1)) & ~(a - 1)


def validate_shim(shim: bytes) -> tuple[int, int]:
    if not (MIN_SHIM_SIZE <= len(shim) <= MAX_SHIM_SIZE) or (len(shim) % 4) != 0:
        raise ValueError(f"Invalid BootShim.Dualboot.bin size: {len(shim)} bytes")
    code0 = struct.unpack_from("<I", shim, 0x00)[0]
    if (code0 & 0xFC000000) != 0x14000000 or (code0 & 0x03FFFFFF) == 0:
        raise ValueError(f"BootShim code0 is not a valid non-zero ARM64 B instruction: 0x{code0:08x}")
    if shim[0x38:0x3C] != ARM64_MAGIC:
        raise ValueError("BootShim missing ARM64 magic at +0x38")
    if shim[0x40:0x48] != DUALBOOT_SIG:
        raise ValueError("BootShim missing EDK2-MSM signature at +0x40")
    if shim[0x60:0x68] != EXT_SIG:
        raise ValueError("BootShim missing SHKYDB01 extended metadata signature at +0x60")
    fd_base, fd_size = struct.unpack_from("<QQ", shim, 0x20)
    if fd_base == 0 or not (MIN_FD_SIZE <= fd_size <= MAX_FD_SIZE):
        raise ValueError(f"BootShim invalid FD_BASE=0x{fd_base:x} FD_SIZE=0x{fd_size:x}")
    return fd_base, fd_size


def inspect_boot_bytes(data: bytes) -> dict:
    if len(data) < 2 * SECTOR_SIZE or data[:8] != ANDROID_MAGIC:
        return {"kind": "unknown", "reason": "missing ANDROID! magic or too short"}
    ksz, rsz = struct.unpack_from("<II", data, 8)
    hdr_sz = struct.unpack_from("<I", data, 20)[0]
    hdr_ver = struct.unpack_from("<I", data, 40)[0]
    sig_sz = struct.unpack_from("<I", data, BOOT_V4_SIG_OFFSET)[0] if hdr_ver == 4 and hdr_sz >= BOOT_V4_SIG_OFFSET + 4 else 0
    kbase = data[SECTOR_SIZE:]
    kstart = 0x14 if kbase[:16] == UNC_SIG else 0
    if kbase[:2] == b"\x1f\x8b":
        kcomp = "gzip"
    elif kbase[:4] == b"\x02\x21\x4c\x18":
        kcomp = "lz4"
    elif kbase[:4] == b"\x28\xb5\x2f\xfd":
        kcomp = "zstd"
    else:
        kcomp = "none"
    info = {
        "header_version": hdr_ver,
        "header_size": hdr_sz,
        "kernel_size": ksz,
        "ramdisk_size": rsz,
        "signature_size": sig_sz,
        "kernel_compression": kcomp,
        "uncompressed_img_wrapper": kstart == 0x14,
    }
    if len(kbase) >= kstart + 0x68 and kbase[kstart + 0x38:kstart + 0x3C] == ARM64_MAGIC:
        info["arm64_magic"] = True
        info["code0"] = struct.unpack_from("<I", kbase, kstart + 0x00)[0]
        info["code1"] = struct.unpack_from("<I", kbase, kstart + 0x04)[0]
        info["text_offset"] = struct.unpack_from("<Q", kbase, kstart + 0x08)[0]
        info["image_size"] = struct.unpack_from("<Q", kbase, kstart + 0x10)[0]
        info["flags"] = struct.unpack_from("<Q", kbase, kstart + 0x18)[0]
        if kbase[kstart + 0x40:kstart + 0x48] == DUALBOOT_SIG:
            info["kind"] = "single-slot-dualboot"
            info["fd_base"], info["fd_size"], info["orig_kernel_aligned"] = struct.unpack_from(
                "<QQQ", kbase, kstart + 0x20
            )
            info["has_lossless_meta"] = kbase[kstart + 0x60:kstart + 0x68] == EXT_SIG
            if info["has_lossless_meta"]:
                info["orig_image_size"], info["orig_code01"], info["orig_raw_pe"] = struct.unpack_from(
                    "<QQQ", kbase, kstart + 0x48
                )
            return info
    if hdr_ver == 4 and rsz == 0 and 65536 <= ksz < MIN_KERNEL_SIZE:
        info["kind"] = "legacy-uefi"
    elif ksz >= MIN_KERNEL_SIZE or (rsz > 0 and ksz >= 65536) or (kcomp == "gzip" and ksz >= 18):
        info["kind"] = "stock-hyperos"
    else:
        info["kind"] = "unknown"
    return info


def patch_boot_bytes(boot_data: bytes, shim: bytes, uefi_fd: bytes, part_bytes: int = 192 * 1024 * 1024) -> tuple[bytes, bool]:
    if len(boot_data) < 2 * SECTOR_SIZE or boot_data[:8] != ANDROID_MAGIC:
        raise ValueError("Input is not a valid Android Boot Image")
    cur_ksz, rsz = struct.unpack_from("<II", boot_data, 8)
    hdr_sz = struct.unpack_from("<I", boot_data, 20)[0]
    hdr_ver = struct.unpack_from("<I", boot_data, 40)[0]
    if hdr_ver != 4 or not (BOOT_V4_HEADER_SIZE <= hdr_sz <= SECTOR_SIZE):
        raise ValueError(f"Unsupported Android Boot Image header: ver={hdr_ver} rsz={rsz} hdr_sz={hdr_sz}")
    is_gzip_hdr = (cur_ksz >= 18 and SECTOR_SIZE + 2 <= len(boot_data) and boot_data[SECTOR_SIZE:SECTOR_SIZE + 2] == b"\x1f\x8b")
    if not is_gzip_hdr and cur_ksz < MIN_KERNEL_SIZE:
        raise ValueError(f"Invalid kernel size: cur_ksz={cur_ksz}, rsz={rsz}")
    aln_cur_k = align_up(cur_ksz, SECTOR_SIZE)
    aln_rsz = align_up(rsz, SECTOR_SIZE)
    if rsz == 0:
        if SECTOR_SIZE + cur_ksz > len(boot_data):
            raise ValueError(f"Truncated kernel payload: cur_ksz={cur_ksz}, file_len={len(boot_data)}")
        ramdisk_padded = b""
    else:
        rd_off = SECTOR_SIZE + aln_cur_k
        if rd_off + rsz > len(boot_data):
            raise ValueError(f"Truncated ramdisk payload: rd_off={rd_off}, rsz={rsz}, file_len={len(boot_data)}")
        rd_raw = boot_data[rd_off:rd_off + rsz]
        ramdisk_padded = rd_raw + (b"\x00" * (aln_rsz - rsz))

    fd_base, _ = validate_shim(shim)
    if not (MIN_FD_SIZE <= len(uefi_fd) <= MAX_FD_SIZE):
        raise ValueError(f"Invalid SILICIUM_UEFI.fd size: {len(uefi_fd)} bytes")
    if uefi_fd[0x28:0x2C] != b"_FVH":
        raise ValueError("Invalid SILICIUM_UEFI.fd: missing _FVH Firmware Volume signature at offset 0x28")
    aligned_fd = align_up(len(uefi_fd), SECTOR_SIZE)

    kbase = boot_data[SECTOR_SIZE:SECTOR_SIZE + cur_ksz]
    if kbase[:4] in (b"\x02\x21\x4c\x18", b"\x28\xb5\x2f\xfd"):
        raise ValueError("Kernel payload uses unsupported compression (lz4/zstd); uncompressed or gzip ARM64 Image required")
    if kbase[:2] == b"\x1f\x8b":
        try:
            kbase = gzip.decompress(kbase)
        except Exception as exc:
            raise ValueError(f"Failed to decompress gzip kernel payload: {exc}") from exc
        if len(kbase) < MIN_KERNEL_SIZE or len(kbase) > MAX_UNCOMP_KERNEL_SIZE:
            raise ValueError(f"Decompressed gzip kernel has invalid size: {len(kbase)} bytes")
        cur_ksz = len(kbase)

    kstart = 0x14 if kbase[:16] == UNC_SIG else 0
    khdr = kbase[kstart:]
    if len(khdr) < 0x68 or khdr[0x38:0x3C] != ARM64_MAGIC:
        raise ValueError("Kernel payload is not a valid ARM64 Linux Image (missing ARMd magic at +0x38)")

    if khdr[0x40:0x48] == DUALBOOT_SIG:
        was_update = True
        patched_branch = struct.unpack_from("<I", khdr, 0x04)[0]
        upd_imm26 = patched_branch & 0x03FFFFFF
        if (patched_branch & 0xFC000000) != 0x14000000 or upd_imm26 == 0 or (upd_imm26 & 0x02000000) != 0:
            raise ValueError(f"Corrupt dualboot _KernelStart instruction: 0x{patched_branch:08x}")
        text_offset = struct.unpack_from("<Q", khdr, 0x08)[0]
        flags = struct.unpack_from("<Q", khdr, 0x18)[0]
        aligned_orig_k = struct.unpack_from("<Q", khdr, 0x30)[0]
        if aligned_orig_k < MIN_KERNEL_SIZE or kstart + aligned_orig_k > cur_ksz:
            raise ValueError(f"Corrupt dualboot _KernelSize=0x{aligned_orig_k:x}")
        upd_target = 4 + upd_imm26 * 4
        if upd_target < len(shim) or upd_target + 4 > aligned_orig_k:
            raise ValueError(
                f"Dualboot _KernelStart target 0x{upd_target:x} overlaps shim (len=0x{len(shim):x}) "
                f"or exceeds kernel size (0x{aligned_orig_k:x})"
            )
        if khdr[0x60:0x68] == EXT_SIG:
            has_lossless_meta = True
            orig_img_sz, orig_c01, orig_raw_pe = struct.unpack_from("<QQQ", khdr, 0x48)
        else:
            has_lossless_meta = False
            orig_img_sz = struct.unpack_from("<Q", khdr, 0x10)[0]
            orig_c01 = 0
            orig_raw_pe = aligned_orig_k & 0xFFFFFFFF
        kernel_body = bytearray(kbase[:kstart + aligned_orig_k])
    else:
        was_update = False
        has_lossless_meta = True
        raw_k = cur_ksz - kstart
        code0, code1 = struct.unpack_from("<II", khdr, 0x00)
        if (code0 & 0xFC000000) == 0x14000000:
            imm26 = code0 & 0x03FFFFFF
            if imm26 <= 1 or (imm26 & 0x02000000) != 0:
                raise ValueError(
                    f"Invalid ARM64 branch at +0x00 (code0=0x{code0:08x}; must be forward branch with imm26 > 1)"
                )
            target_off = imm26 * 4
            if target_off < len(shim) or target_off + 4 > raw_k:
                raise ValueError(
                    f"ARM64 branch at +0x00 targets 0x{target_off:x}, which overlaps BootShim (0x{len(shim):x}) "
                    f"or exceeds kernel size (0x{raw_k:x})"
                )
            patched_branch = 0x14000000 | (imm26 - 1)
        elif (code1 & 0xFC000000) == 0x14000000:
            imm26 = code1 & 0x03FFFFFF
            if imm26 == 0 or (imm26 & 0x02000000) != 0:
                raise ValueError(
                    f"Invalid ARM64 branch at +0x04 (code1=0x{code1:08x}; must be positive forward branch)"
                )
            target_off = 4 + imm26 * 4
            if target_off < len(shim) or target_off + 4 > raw_k:
                raise ValueError(
                    f"ARM64 branch at +0x04 targets 0x{target_off:x}, which overlaps BootShim (0x{len(shim):x}) "
                    f"or exceeds kernel size (0x{raw_k:x})"
                )
            patched_branch = code1
        else:
            raise ValueError(f"Stock kernel lacks ARM64 entry branch (code0=0x{code0:08x} code1=0x{code1:08x})")
        text_offset, orig_img_sz, flags = struct.unpack_from("<QQQ", khdr, 0x08)
        orig_pe = struct.unpack_from("<I", khdr, 0x3C)[0]
        orig_c01 = code0 | (code1 << 32)
        orig_raw_pe = raw_k | (orig_pe << 32)
        aligned_orig_k = align_up(raw_k, SECTOR_SIZE)
        kernel_body = bytearray(kbase)
        if aligned_orig_k > raw_k:
            kernel_body.extend(b"\x00" * (aligned_orig_k - raw_k))

    new_ksz = kstart + aligned_orig_k + aligned_fd
    aln_new_k = align_up(new_ksz, SECTOR_SIZE)
    total_bytes = SECTOR_SIZE + aln_new_k + aln_rsz
    if total_bytes > MAX_BOOT_SIZE or (part_bytes > 0 and total_bytes > part_bytes):
        raise ValueError(f"Patched boot image ({total_bytes} B) exceeds limit ({part_bytes} B)")

    needed_img_sz = max(orig_img_sz, aligned_orig_k + aligned_fd)
    patched_img_sz = align_up(needed_img_sz, ALIGN_2M)

    kernel_body[kstart:kstart + len(shim)] = shim
    struct.pack_into("<I", kernel_body, kstart + 0x04, patched_branch)
    struct.pack_into("<Q", kernel_body, kstart + 0x08, text_offset)
    struct.pack_into("<Q", kernel_body, kstart + 0x10, patched_img_sz)
    struct.pack_into("<Q", kernel_body, kstart + 0x18, flags)
    struct.pack_into("<Q", kernel_body, kstart + 0x20, fd_base)
    struct.pack_into("<Q", kernel_body, kstart + 0x28, aligned_fd)
    struct.pack_into("<Q", kernel_body, kstart + 0x30, aligned_orig_k)
    struct.pack_into("<Q", kernel_body, kstart + 0x48, orig_img_sz)
    struct.pack_into("<Q", kernel_body, kstart + 0x50, orig_c01)
    struct.pack_into("<Q", kernel_body, kstart + 0x58, orig_raw_pe)
    if not has_lossless_meta:
        # Never fabricate SHKYDB01 lossless metadata when upgrading a legacy dualboot image
        kernel_body[kstart + 0x60:kstart + 0x68] = b"\x00" * 8

    if kstart == 0x14:
        struct.pack_into("<I", kernel_body, 0x10, aligned_orig_k + aligned_fd)

    out_hdr = bytearray(boot_data[:SECTOR_SIZE])
    struct.pack_into("<I", out_hdr, 8, new_ksz)
    if hdr_sz >= BOOT_V4_SIG_OFFSET + 4:
        struct.pack_into("<I", out_hdr, BOOT_V4_SIG_OFFSET, 0)  # Clear stale AVB boot v4 signature_size (+1580); preserve cmdline (+44) & ramdisk_size (+12)

    fd_padded = uefi_fd + b"\x00" * (aligned_fd - len(uefi_fd))
    k_plus_fd = bytes(kernel_body) + fd_padded
    if len(k_plus_fd) < aln_new_k:
        k_plus_fd += b"\x00" * (aln_new_k - len(k_plus_fd))
    out = bytes(out_hdr) + k_plus_fd + ramdisk_padded
    assert len(out) == total_bytes
    return out, was_update


def unpatch_boot_bytes(boot_data: bytes) -> bytes:
    info = inspect_boot_bytes(boot_data)
    if info.get("kind") != "single-slot-dualboot":
        raise ValueError(f"Input is not a single-slot dualboot image (kind={info.get('kind')})")
    if info.get("header_version") != 4 or not (BOOT_V4_HEADER_SIZE <= info.get("header_size", 0) <= SECTOR_SIZE):
        raise ValueError(f"Unsupported Android Boot Image header for unpatch: ver={info.get('header_version')} hdr_sz={info.get('header_size')}")
    if not info.get("has_lossless_meta"):
        raise ValueError("Image lacks SHKYDB01 lossless metadata; cannot unpatch automatically")

    kstart = 0x14 if info["uncompressed_img_wrapper"] else 0
    cur_ksz = info["kernel_size"]
    rsz = info["ramdisk_size"]
    orig_raw_k = info["orig_raw_pe"] & 0xFFFFFFFF
    orig_pe = (info["orig_raw_pe"] >> 32) & 0xFFFFFFFF
    orig_code0 = info["orig_code01"] & 0xFFFFFFFF
    orig_code1 = (info["orig_code01"] >> 32) & 0xFFFFFFFF
    orig_img_sz = info["orig_image_size"]
    if orig_raw_k < MIN_KERNEL_SIZE or kstart + orig_raw_k > cur_ksz:
        raise ValueError(f"Invalid lossless metadata orig_raw_k={orig_raw_k}")
    if SECTOR_SIZE + cur_ksz > len(boot_data) or SECTOR_SIZE + kstart + orig_raw_k > len(boot_data):
        raise ValueError(
            f"Truncated dualboot boot image: file_len={len(boot_data)}, cur_ksz={cur_ksz}, orig_raw_k={orig_raw_k}"
        )
    if orig_code0 == 0x14000000 or orig_code1 == 0x14000000:
        raise ValueError(f"Invalid zero-offset ARM64 self-branch in metadata (code0=0x{orig_code0:08x}, code1=0x{orig_code1:08x})")
    valid_c0 = (orig_code0 & 0xFC000000) == 0x14000000
    valid_c1 = (orig_code1 & 0xFC000000) == 0x14000000
    if not (valid_c0 or valid_c1):
        raise ValueError(
            f"Invalid/fabricated lossless entry instructions (code0=0x{orig_code0:08x}, code1=0x{orig_code1:08x}); "
            "refusing to produce an unbootable kernel"
        )

    ramdisk_padded = b""
    if rsz > 0:
        rd_off = SECTOR_SIZE + align_up(cur_ksz, SECTOR_SIZE)
        if rd_off + rsz > len(boot_data):
            raise ValueError("Truncated ramdisk in dualboot boot image")
        aln_rsz = align_up(rsz, SECTOR_SIZE)
        ramdisk_padded = boot_data[rd_off:rd_off + rsz] + b"\x00" * (aln_rsz - rsz)

    out_hdr = bytearray(boot_data[:SECTOR_SIZE])
    hdr_sz = info["header_size"]
    struct.pack_into("<I", out_hdr, 8, kstart + orig_raw_k)
    if hdr_sz >= BOOT_V4_SIG_OFFSET + 4:
        struct.pack_into("<I", out_hdr, BOOT_V4_SIG_OFFSET, 0)

    kernel = bytearray(boot_data[SECTOR_SIZE:SECTOR_SIZE + kstart + orig_raw_k])
    struct.pack_into("<II", kernel, kstart + 0x00, orig_code0, orig_code1)
    struct.pack_into("<Q", kernel, kstart + 0x10, orig_img_sz)
    struct.pack_into("<QQQ", kernel, kstart + 0x20, 0, 0, 0)
    struct.pack_into("<I", kernel, kstart + 0x3C, orig_pe)
    # Clear dualboot signature & metadata bytes so classifier recognizes stock HyperOS
    kernel[kstart + 0x40:kstart + 0x68] = b"\x00" * 0x28
    if kstart == 0x14:
        struct.pack_into("<I", kernel, 0x10, orig_raw_k)

    k_padded = bytes(kernel)
    rem = len(k_padded) % SECTOR_SIZE
    if rem:
        k_padded += b"\x00" * (SECTOR_SIZE - rem)
    return bytes(out_hdr) + k_padded + ramdisk_padded


def validate_stock_boot_bytes(boot_data: bytes, max_part_bytes: int = MAX_BOOT_SIZE) -> dict:
    """Strictly validate a flashable stock HyperOS Android Boot v4 image."""
    if len(boot_data) < 2 * SECTOR_SIZE or boot_data[:8] != ANDROID_MAGIC:
        raise ValueError("Input is not a valid Android Boot Image (missing ANDROID! magic or too short)")
    if max_part_bytes > 0 and len(boot_data) > max_part_bytes:
        raise ValueError(f"Boot image ({len(boot_data)} B) exceeds target boot partition capacity ({max_part_bytes} B)")

    ksz, rsz = struct.unpack_from("<II", boot_data, 8)
    hdr_sz = struct.unpack_from("<I", boot_data, 20)[0]
    hdr_ver = struct.unpack_from("<I", boot_data, 40)[0]
    if hdr_ver != 4 or not (BOOT_V4_HEADER_SIZE <= hdr_sz <= SECTOR_SIZE):
        raise ValueError(f"Unsupported Android Boot Image header (ver={hdr_ver}, hdr_sz={hdr_sz}; expected v4 >= 1584)")
    sig_sz = struct.unpack_from("<I", boot_data, BOOT_V4_SIG_OFFSET)[0]

    if ksz == 0:
        raise ValueError("Boot image declares zero kernel_size")
    if SECTOR_SIZE + ksz > len(boot_data):
        raise ValueError(f"Truncated kernel payload: declared {ksz} B, file has only {len(boot_data) - SECTOR_SIZE} B")

    aln_k = align_up(ksz, SECTOR_SIZE)
    aln_r = align_up(rsz, SECTOR_SIZE)
    rd_off = SECTOR_SIZE + aln_k
    if rsz > 0 and rd_off + rsz > len(boot_data):
        raise ValueError(f"Truncated ramdisk payload: rd_off={rd_off}, rsz={rsz}, file_len={len(boot_data)}")
    sig_off = rd_off + aln_r
    if sig_sz > 0 and sig_off + sig_sz > len(boot_data):
        raise ValueError(f"Truncated boot signature: sig_off={sig_off}, sig_sz={sig_sz}, file_len={len(boot_data)}")

    kraw = boot_data[SECTOR_SIZE:SECTOR_SIZE + ksz]
    kcomp = "none"
    if kraw[:4] in (b"\x02\x21\x4c\x18", b"\x28\xb5\x2f\xfd"):
        raise ValueError("Unsupported kernel compression (lz4/zstd); expected uncompressed or gzip sheng HyperOS kernel")
    if kraw[:2] == b"\x1f\x8b":
        kcomp = "gzip"
        try:
            kraw = gzip.decompress(kraw)
        except Exception as exc:
            raise ValueError(f"Corrupt gzip kernel payload: {exc}") from exc
    if len(kraw) < MIN_KERNEL_SIZE or len(kraw) > MAX_UNCOMP_KERNEL_SIZE:
        raise ValueError(
            f"Invalid kernel size ({len(kraw)} B; expected {MIN_KERNEL_SIZE}..{MAX_UNCOMP_KERNEL_SIZE} B; "
            "standalone UEFI images are rejected)"
        )

    kstart = 0x14 if kraw[:16] == UNC_SIG else 0
    khdr = kraw[kstart:]
    if len(khdr) < 0x68 or khdr[0x38:0x3C] != ARM64_MAGIC:
        raise ValueError("Kernel payload is not a valid ARM64 Linux Image (missing ARMd magic at +0x38)")
    if khdr[0x40:0x48] == DUALBOOT_SIG:
        raise ValueError(
            "Input is a Single-Slot Dualboot patched image (EDK2-MSM), not a genuine stock HyperOS boot.img. "
            "Provide an original stock HyperOS boot.img from your official ROM package."
        )
    code0, code1 = struct.unpack_from("<II", khdr, 0x00)
    if code0 == 0x14000000 or code1 == 0x14000000:
        raise ValueError(
            f"Kernel contains zero-offset ARM64 self-branch (code0=0x{code0:08x}, code1=0x{code1:08x})"
        )
    valid_c0 = (code0 & 0xFC000000) == 0x14000000
    valid_c1 = (code1 & 0xFC000000) == 0x14000000
    if not (valid_c0 or valid_c1):
        raise ValueError(
            f"Kernel lacks valid non-zero ARM64 entry branch instruction (code0=0x{code0:08x}, code1=0x{code1:08x})"
        )
    # Verify the entry branch target lies inside the kernel image and points to a non-zero ARM64 instruction
    # (rejects non-MZ unpatched images whose entry target inside the shim region was overwritten/zeroed).
    def _check_branch_target(origin: int, insn: int) -> int:
        imm26 = insn & 0x03FFFFFF
        if imm26 & 0x02000000:
            imm26 -= 0x04000000
        target = origin + imm26 * 4
        if target < 0 or target + 4 > len(khdr):
            raise ValueError(f"Kernel entry branch at +{origin:#x} targets out-of-bounds offset {target:#x}")
        target_insn = struct.unpack_from("<I", khdr, target)[0]
        if target_insn == 0:
            raise ValueError(
                f"Kernel entry branch at +{origin:#x} targets zero instruction at +{target:#x} "
                "(likely an unpatched or corrupted kernel image, not an original stock boot.img)"
            )
        return target

    if valid_c0:
        branch_target = _check_branch_target(0, code0)
    else:
        branch_target = _check_branch_target(4, code1)

    # If MZ EFI stub header is declared (standard Xiaomi ARM64 Linux kernel), verify intact PE\0\0 signature
    # so an unpatched/wiped image whose PE header was overwritten by BootShim is rejected.
    if (code0 & 0xFFFF) == 0x5A4D:
        pe_off = struct.unpack_from("<I", khdr, 0x3C)[0]
        if pe_off < 0x40 or pe_off + 4 > len(khdr) or khdr[pe_off:pe_off + 4] != b"PE\x00\x00":
            raise ValueError(
                f"Kernel MZ stub declares pe_off=0x{pe_off:x} but lacks intact PE\\0\\0 signature "
                "(likely an unpatched or corrupted kernel image, not an original stock boot.img)"
            )
    else:
        # Non-MZ ARM64 kernel: if header bytes +0x40..+0x67 are all zero AND the actual branch target
        # (from code0 or code1) lands inside the BootShim overlay window (< MAX_SHIM_SIZE), reject.
        if branch_target < MAX_SHIM_SIZE and khdr[0x40:0x68] == b"\x00" * 0x28:
            raise ValueError(
                f"Non-MZ kernel branches into shim overlay window (+{branch_target:#x}) with cleared +0x40..+0x67 metadata; "
                "refusing potentially unpatched image"
            )

    return {
        "kind": "stock-hyperos",
        "header_version": hdr_ver,
        "header_size": hdr_sz,
        "kernel_size": ksz,
        "uncompressed_kernel_size": len(kraw),
        "ramdisk_size": rsz,
        "signature_size": sig_sz,
        "kernel_compression": kcomp,
        "file_size": len(boot_data),
    }


def run_self_test(shim_path: Path | None) -> None:
    if shim_path and shim_path.is_file():
        shim = shim_path.read_bytes()
    else:
        shim = bytearray(400)
        struct.pack_into("<IIQQQQQQ4sI8sQQQ8s", shim, 0,
                         0x1400001A, 0x14800000, 0, 0x0BADFACE, 0xA,
                         0xA7100000, 0x00300000, 0xDEADBEEF, ARM64_MAGIC, 0,
                         DUALBOOT_SIG, 0, 0, 0, EXT_SIG)
        shim = bytes(shim)

    # Synthetic exact clone of real Xiaomi Pad 6S Pro (sheng) HyperOS boot_b v4 header & kernel header
    raw_k = 5 * 1024 * 1024 + 123  # Unaligned raw size to stress 4K alignment!
    hdr = bytearray(SECTOR_SIZE)
    struct.pack_into("<8sIIII", hdr, 0, ANDROID_MAGIC, raw_k, 0, 0, 1584)
    struct.pack_into("<I", hdr, 40, 4)
    cmdline_sample = b"console=ttyMSM0,115200n8 androidboot.hardware=qcom\x00"
    hdr[44:44 + len(cmdline_sample)] = cmdline_sample
    struct.pack_into("<I", hdr, BOOT_V4_SIG_OFFSET, 0)
    k = bytearray(align_up(raw_k, SECTOR_SIZE))
    struct.pack_into("<IIQQQ", k, 0, 0xFA405A4D, 0x14000400, 0, 0x2E00000, 0xA)
    k[0x38:0x3C] = ARM64_MAGIC
    struct.pack_into("<I", k, 0x3C, 0x40)
    k[0x40:0x44] = b"PE\x00\x00"
    k[0x1000:0x1010] = b"HYPEROS_CODE_OK!"
    k[raw_k - 16:raw_k] = b"HYPEROS_TAIL_OK!"
    stock_boot = bytes(hdr) + bytes(k)

    fd_v1_ba = bytearray(b"\xA5" * 0x300000)
    fd_v1_ba[0:11] = b"UEFI_FD_V1_"
    fd_v1_ba[0x28:0x2C] = b"_FVH"
    fd_v1 = bytes(fd_v1_ba)

    fd_v2_ba = bytearray(b"\x5A" * 0x300000)
    fd_v2_ba[0:11] = b"UEFI_FD_V2_"
    fd_v2_ba[0x28:0x2C] = b"_FVH"
    fd_v2 = bytes(fd_v2_ba)

    # Verify filler FD missing _FVH signature at 0x28 is strictly rejected
    try:
        patch_boot_bytes(stock_boot, shim, b"\xA5" * 0x300000)
        raise AssertionError("Expected ValueError for FD missing _FVH signature")
    except ValueError as exc:
        assert "_FVH" in str(exc)

    assert inspect_boot_bytes(stock_boot)["kind"] == "stock-hyperos"

    # 1. First-time patch stock -> dualboot v1
    assert validate_stock_boot_bytes(stock_boot)["kind"] == "stock-hyperos"
    db_v1, upd1 = patch_boot_bytes(stock_boot, shim, fd_v1)
    assert not upd1
    assert db_v1[44:44 + len(cmdline_sample)] == cmdline_sample  # cmdline at +44 preserved!
    assert struct.unpack_from("<I", db_v1, BOOT_V4_SIG_OFFSET)[0] == 0
    i1 = inspect_boot_bytes(db_v1)
    assert i1["kind"] == "single-slot-dualboot"
    assert i1["code1"] == 0x14000400
    assert i1["orig_image_size"] == 0x2E00000
    assert i1["image_size"] >= max(0x2E00000, align_up(raw_k, SECTOR_SIZE) + 0x300000)
    assert i1["image_size"] % ALIGN_2M == 0
    assert db_v1[SECTOR_SIZE + 0x1000:SECTOR_SIZE + 0x1010] == b"HYPEROS_CODE_OK!"
    assert db_v1[SECTOR_SIZE + raw_k - 16:SECTOR_SIZE + raw_k] == b"HYPEROS_TAIL_OK!"
    fd_off = SECTOR_SIZE + align_up(raw_k, SECTOR_SIZE)
    assert db_v1[fd_off:fd_off + 11] == b"UEFI_FD_V1_"

    # 2. Lossless update dualboot v1 -> dualboot v2
    db_v2, upd2 = patch_boot_bytes(db_v1, shim, fd_v2)
    assert upd2
    i2 = inspect_boot_bytes(db_v2)
    assert i2["kind"] == "single-slot-dualboot"
    assert i2["code1"] == 0x14000400
    assert i2["orig_image_size"] == 0x2E00000
    assert i2["orig_kernel_aligned"] == align_up(raw_k, SECTOR_SIZE)
    assert db_v2[SECTOR_SIZE + raw_k - 16:SECTOR_SIZE + raw_k] == b"HYPEROS_TAIL_OK!"
    assert db_v2[fd_off:fd_off + 11] == b"UEFI_FD_V2_"
    assert len(db_v2) == len(db_v1)

    # 3. Lossless unpatch dualboot v2 -> stock
    restored = unpatch_boot_bytes(db_v2)
    ir = inspect_boot_bytes(restored)
    assert ir["kind"] == "stock-hyperos"
    assert ir["kernel_size"] == raw_k
    assert ir["code0"] == 0xFA405A4D and ir["code1"] == 0x14000400
    assert ir["image_size"] == 0x2E00000
    assert restored[SECTOR_SIZE + raw_k - 16:SECTOR_SIZE + raw_k] == b"HYPEROS_TAIL_OK!"

    # 4. HyperOS 4.0.2.0 (Android 17) style: gzip-compressed kernel + non-zero ramdisk!
    k_h4 = bytearray(k[:raw_k])
    # Fill 128 KiB with pseudo-random bytes so compressed kernel is realistically > 64 KiB
    x = 0x12345678
    for pos in range(0x4000, 0x24000, 4):
        x = (x * 1664525 + 1013904223) & 0xFFFFFFFF
        struct.pack_into("<I", k_h4, pos, x)
    gz_k = gzip.compress(bytes(k_h4), compresslevel=6)
    assert len(gz_k) >= 65536
    rd_raw = b"RAMDISK_HEAD_" + (b"\x3C" * (256 * 1024 - 26)) + b"_RAMDISK_TAIL"
    gz_hdr = bytearray(SECTOR_SIZE)
    struct.pack_into("<8sIIII", gz_hdr, 0, ANDROID_MAGIC, len(gz_k), len(rd_raw), 0, 1584)
    struct.pack_into("<I", gz_hdr, 40, 4)
    gz_k_pad = gz_k + b"\x00" * (align_up(len(gz_k), SECTOR_SIZE) - len(gz_k))
    rd_pad = rd_raw + b"\x00" * (align_up(len(rd_raw), SECTOR_SIZE) - len(rd_raw))
    hos4_boot = bytes(gz_hdr) + gz_k_pad + rd_pad
    ih4 = inspect_boot_bytes(hos4_boot)
    assert ih4["kind"] == "stock-hyperos" and ih4["kernel_compression"] == "gzip" and ih4["ramdisk_size"] == len(rd_raw)

    db4_v1, upd4_1 = patch_boot_bytes(hos4_boot, shim, fd_v1)
    assert not upd4_1
    i4_1 = inspect_boot_bytes(db4_v1)
    assert i4_1["kind"] == "single-slot-dualboot" and i4_1["ramdisk_size"] == len(rd_raw)
    assert db4_v1[SECTOR_SIZE + raw_k - 16:SECTOR_SIZE + raw_k] == b"HYPEROS_TAIL_OK!"
    rd4_off = SECTOR_SIZE + align_up(i4_1["kernel_size"], SECTOR_SIZE)
    assert db4_v1[rd4_off:rd4_off + len(rd_raw)] == rd_raw

    db4_v2, upd4_2 = patch_boot_bytes(db4_v1, shim, fd_v2)
    assert upd4_2 and len(db4_v2) == len(db4_v1)
    assert db4_v2[fd_off:fd_off + 11] == b"UEFI_FD_V2_"
    assert db4_v2[rd4_off:rd4_off + len(rd_raw)] == rd_raw

    restored4 = unpatch_boot_bytes(db4_v2)
    ir4 = inspect_boot_bytes(restored4)
    assert ir4["kind"] == "stock-hyperos" and ir4["ramdisk_size"] == len(rd_raw)
    rd4_unp_off = SECTOR_SIZE + align_up(raw_k, SECTOR_SIZE)
    assert restored4[rd4_unp_off:rd4_unp_off + len(rd_raw)] == rd_raw

    # 5. Reject unsupported compression (lz4) cleanly
    lz4_boot = bytearray(stock_boot)
    lz4_boot[SECTOR_SIZE:SECTOR_SIZE + 4] = b"\x02\x21\x4c\x18"
    try:
        patch_boot_bytes(bytes(lz4_boot), shim, fd_v1)
        raise AssertionError("Should have rejected lz4 compressed kernel!")
    except ValueError as e:
        assert "compression" in str(e).lower()

    # 6. Strict stock boot validation rejects truncated, hdr_sz=1580 missing sig, zero-offset self-branch, unpatched/wiped-PE, and dualboot images
    trunc_boot = bytearray(2 * SECTOR_SIZE)
    struct.pack_into("<8sIIII", trunc_boot, 0, ANDROID_MAGIC, MIN_KERNEL_SIZE, 0, 0, 1584)
    struct.pack_into("<I", trunc_boot, 40, 4)
    bad_hdr1580 = bytearray(stock_boot)
    struct.pack_into("<I", bad_hdr1580, 20, 1580)
    struct.pack_into("<I", bad_hdr1580, BOOT_V4_SIG_OFFSET, 4096)
    bad_self_branch = bytearray(stock_boot)
    struct.pack_into("<II", bad_self_branch, SECTOR_SIZE, 0x14000000, 0x00000000)
    bad_self_branch_c0 = bytearray(stock_boot)
    struct.pack_into("<II", bad_self_branch_c0, SECTOR_SIZE, 0x14000000, 0x14A1FFFF)
    for bad_img in (bytes(trunc_boot), bytes(bad_hdr1580), bytes(bad_self_branch), bytes(bad_self_branch_c0), restored, db_v1, db4_v1):
        try:
            validate_stock_boot_bytes(bad_img)
            raise AssertionError("validate_stock_boot_bytes should have rejected invalid/dualboot/unpatched/truncated image!")
        except ValueError:
            pass
    assert validate_stock_boot_bytes(hos4_boot)["kernel_compression"] == "gzip"
    # Manual unpatch must also reject truncated no-ramdisk dualboot image (P2-5)
    try:
        unpatch_boot_bytes(db_v2[:2 * SECTOR_SIZE])
        raise AssertionError("unpatch_boot_bytes should reject truncated dualboot image!")
    except ValueError:
        pass

    # 7. Upgrading a legacy dualboot image (without SHKYDB01) MUST NOT fabricate SHKYDB01 or allow zero-insn unpatch
    legacy_db = bytearray(db_v1)
    legacy_db[SECTOR_SIZE + 0x60:SECTOR_SIZE + 0x68] = b"\x00" * 8
    upgraded_legacy, upd_leg = patch_boot_bytes(bytes(legacy_db), shim, fd_v2)
    assert upd_leg
    assert not inspect_boot_bytes(upgraded_legacy)["has_lossless_meta"]
    try:
        unpatch_boot_bytes(upgraded_legacy)
        raise AssertionError("unpatch_boot_bytes should have rejected upgraded legacy dualboot without genuine SHKYDB01!")
    except ValueError:
        pass
    # Also reject explicitly forged SHKYDB01 with orig_c01 == 0
    forged_db = bytearray(upgraded_legacy)
    forged_db[SECTOR_SIZE + 0x60:SECTOR_SIZE + 0x68] = EXT_SIG
    try:
        unpatch_boot_bytes(bytes(forged_db))
        raise AssertionError("unpatch_boot_bytes should have rejected zero orig_c01!")
    except ValueError:
        pass

    # 8. Round-6 #7: Reject forward entry branches landing inside BootShim overlay or past raw_k
    shim_overlap_c0 = bytearray(stock_boot)
    struct.pack_into("<II", shim_overlap_c0, SECTOR_SIZE, 0x14000020, 0x00000000)  # target +0x80 < len(shim)
    shim_overlap_c1 = bytearray(stock_boot)
    struct.pack_into("<II", shim_overlap_c1, SECTOR_SIZE, 0xFA405A4D, 0x1400001F)  # target +0x80 < len(shim)
    oob_branch_c1 = bytearray(stock_boot)
    struct.pack_into("<II", oob_branch_c1, SECTOR_SIZE, 0xFA405A4D, 0x14FFFFFF)    # target > raw_k
    for bad_branch_img in (bytes(shim_overlap_c0), bytes(shim_overlap_c1), bytes(oob_branch_c1)):
        try:
            patch_boot_bytes(bad_branch_img, shim, fd_v1)
            raise AssertionError("patch_boot_bytes must reject branch targeting inside BootShim or past raw_k!")
        except ValueError:
            pass

    print("[PASS] patch_dualboot.py self-test: HyperOS 3 + HyperOS 4 (gzip+ramdisk) + strict stock validation + legacy safety ALL PASSED!")


def main() -> int:
    ap = argparse.ArgumentParser(description="Single-slot Multi-OS boot.img patcher for Xiaomi Pad 6S Pro (sheng)")
    ap.add_argument("--self-test", action="store_true", help="Run built-in round-trip self-test")
    ap.add_argument("--shim", type=Path, default=None, help="BootShim.Dualboot.bin (optional for --self-test)")
    sub = ap.add_subparsers(dest="cmd")

    p_ins = sub.add_parser("inspect", help="Inspect a boot.img file")
    p_ins.add_argument("boot", type=Path)

    p_pat = sub.add_parser("patch", help="Patch stock HyperOS boot.img or update existing dualboot boot.img")
    p_pat.add_argument("--boot", type=Path, required=True)
    p_pat.add_argument("--shim", type=Path, required=True)
    p_pat.add_argument("--fd", type=Path, required=True)
    p_pat.add_argument("--out", type=Path, required=True)

    p_unp = sub.add_parser("unpatch", help="Restore a single-slot dualboot boot.img back to stock HyperOS header")
    p_unp.add_argument("--boot", type=Path, required=True)
    p_unp.add_argument("--out", type=Path, required=True)

    p_prep = sub.add_parser(
        "prepare-stock",
        help="Strictly validate a genuine stock HyperOS boot.img for restore-android",
    )
    p_prep.add_argument("--boot", type=Path, required=True)
    p_prep.add_argument("--max-part-bytes", type=int, default=MAX_BOOT_SIZE, help="Target boot partition capacity in bytes")
    p_prep.add_argument("--resolved-out", type=Path, default=None, help="Optional UTF-8 file to receive the resolved stock boot.img path")

    args = ap.parse_args()
    if args.self_test:
        run_self_test(args.shim)
        return 0
    if args.cmd == "inspect":
        info = inspect_boot_bytes(args.boot.read_bytes())
        for k, v in info.items():
            print(f"  {k}: {hex(v) if isinstance(v, int) and not isinstance(v, bool) and k not in ('header_version', 'header_size') else v}")
        return 0
    if args.cmd == "patch":
        out, was_upd = patch_boot_bytes(args.boot.read_bytes(), args.shim.read_bytes(), args.fd.read_bytes())
        args.out.write_bytes(out)
        print(f"[OK] {'Updated' if was_upd else 'Patched'} single-slot dualboot image: {args.out} ({len(out):,} bytes)")
        return 0
    if args.cmd == "unpatch":
        out = unpatch_boot_bytes(args.boot.read_bytes())
        args.out.write_bytes(out)
        print(f"[OK] Reconstructed non-dualboot image (header/branch restored; original PE bytes overwritten by shim are NOT recovered): {args.out} ({len(out):,} bytes)")
        print("[WARN] For full stock Android restoration, always flash an original official HyperOS boot.img from your ROM package.")
        return 0
    if args.cmd == "prepare-stock":
        src = args.boot.resolve()
        if not src.is_file():
            print(f"[ERROR] Stock boot image not found: {src}", file=sys.stderr)
            return 1
        try:
            info = validate_stock_boot_bytes(src.read_bytes(), max_part_bytes=args.max_part_bytes)
        except ValueError as exc:
            print(f"[ERROR] Invalid --stock-boot image ({src}): {exc}", file=sys.stderr)
            return 1
        print(
            f"[OK] Validated stock HyperOS boot image: {src} "
            f"(ver={info['header_version']}, ksz={info['kernel_size']}, "
            f"uncomp_k={info['uncompressed_kernel_size']}, rsz={info['ramdisk_size']}, "
            f"comp={info['kernel_compression']}, size={info['file_size']} B)"
        )
        if args.resolved_out is not None:
            args.resolved_out.parent.mkdir(parents=True, exist_ok=True)
            args.resolved_out.write_text(str(src) + "\n", encoding="utf-8")
        return 0
    ap.print_help()
    return 1


if __name__ == "__main__":
    sys.exit(main())
