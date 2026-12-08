/*
 * WinShengUefiCore.h - Pure portable C logic for safe in-place UEFI & Single-Slot
 * Multi-OS (edk2-msm BootShim.Dualboot) patching, detection, and validation on
 * Xiaomi Pad 6S Pro 12.4 (sheng, SM8550).
 *
 * Shared between WinShengUefiFlash.c (ARM64 WinPE PE executable) and
 * tests/test_uefi_flash_host.c (macOS/Linux ASan+UBSan host unit tests).
 */
#ifndef WINSHENG_UEFI_CORE_H
#define WINSHENG_UEFI_CORE_H

#include <stdint.h>

#define WINSHENG_SECTOR_SIZE            4096U
#define WINSHENG_UEFI_MIN_KERNEL_SIZE   (64U * 1024U)
#define WINSHENG_UEFI_MAX_KERNEL_SIZE   (4U * 1024U * 1024U)
#define WINSHENG_UEFI_MAX_IMAGE_SIZE    (8U * 1024U * 1024U)

#define WINSHENG_DUALBOOT_MIN_SHIM_SIZE 112U
#define WINSHENG_DUALBOOT_MAX_SHIM_SIZE 512U
#define WINSHENG_DUALBOOT_MIN_FD_SIZE   (64U * 1024U)
#define WINSHENG_DUALBOOT_MAX_FD_SIZE   (16U * 1024U * 1024U)
#define WINSHENG_DUALBOOT_MAX_BOOT_SIZE (128U * 1024U * 1024U)

#define WINSHENG_SLOT_NONE (-1)
#define WINSHENG_SLOT_A    0
#define WINSHENG_SLOT_B    1

#define WINSHENG_BOOT_OTHER    0
#define WINSHENG_BOOT_UEFI     1
#define WINSHENG_BOOT_HYPEROS  2
#define WINSHENG_BOOT_DUALBOOT 3

#define WINSHENG_ACTION_SKIP             0
#define WINSHENG_ACTION_UEFI_RAW         1
#define WINSHENG_ACTION_DUALBOOT         2
#define WINSHENG_ACTION_MIGRATE_DUALBOOT 3 /* Legacy 2-slot -> Single-slot: patch inactive HyperOS slot + bridge active UEFI slot */

#define WINSHENG_PATCH_OK                 0
#define WINSHENG_PATCH_ERR_ARGS           1
#define WINSHENG_PATCH_ERR_BOOT_HDR       2
#define WINSHENG_PATCH_ERR_COMPRESSED     3
#define WINSHENG_PATCH_ERR_BAD_ARM64      4
#define WINSHENG_PATCH_ERR_BAD_SHIM       5
#define WINSHENG_PATCH_ERR_BAD_FD         6
#define WINSHENG_PATCH_ERR_NO_SPACE       7

typedef struct {
    int      found;
    uint64_t first_lba;
    uint64_t last_lba;
    uint64_t attrs;
} WinShengBootSlotEntry;

typedef struct {
    WinShengBootSlotEntry slot_a;
    WinShengBootSlotEntry slot_b;
    uint64_t              gpt_pelba_used;
} WinShengGptBootSlots;

typedef struct {
    int      action;      /* WINSHENG_ACTION_* */
    int      target_slot; /* WINSHENG_SLOT_A / _B / _NONE */
} WinShengUpdatePlan;

static inline uint32_t ws_rd32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static inline uint64_t ws_rd64(const uint8_t *p) {
    return (uint64_t)ws_rd32(p) | ((uint64_t)ws_rd32(p + 4) << 32);
}

static inline void ws_wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static inline void ws_wr64(uint8_t *p, uint64_t v) {
    ws_wr32(p, (uint32_t)(v & 0xFFFFFFFFU));
    ws_wr32(p + 4, (uint32_t)(v >> 32));
}

static inline uint64_t ws_align_up_u64(uint64_t v, uint64_t align) {
    return (v + (align - 1ULL)) & ~(align - 1ULL);
}

static inline void ws_memcpy(uint8_t *dst, const uint8_t *src, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) dst[i] = src[i];
}

static inline void ws_memset(uint8_t *dst, uint8_t v, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) dst[i] = v;
}

static inline uint32_t ws_crc32_ieee(const uint8_t *data, uint32_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

static inline int ws_memeq(const uint8_t *a, const uint8_t *b, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        if (a[i] != b[i]) return 0;
    }
    return 1;
}

static inline int ws_utf16_eq_ascii(const uint8_t *utf16_72, const char *ascii) {
    uint32_t i = 0;
    while (ascii[i] != '\0') {
        if (i >= 36U) return 0;
        uint16_t ch = (uint16_t)utf16_72[i * 2U] | ((uint16_t)utf16_72[i * 2U + 1U] << 8);
        if (ch != (uint16_t)(uint8_t)ascii[i]) return 0;
        i++;
    }
    if (i < 36U) {
        uint16_t term = (uint16_t)utf16_72[i * 2U] | ((uint16_t)utf16_72[i * 2U + 1U] << 8);
        if (term != 0U) return 0;
    }
    return 1;
}

/*
 * Check whether kernel page 1 starts with a single-slot BootShim.Dualboot header
 * ("ARM\x64" at +0x38 and "EDK2-MSM" at +0x40, optionally after 20-byte UNCOMPRESSED_IMG).
 */
static inline int winsheng_is_dualboot_kernel_page(const uint8_t *kpage4k, uint32_t *out_kstart) {
    static const uint8_t kArm64[4] = {'A', 'R', 'M', 0x64};
    static const uint8_t kSig[8]   = {'E', 'D', 'K', '2', '-', 'M', 'S', 'M'};
    static const uint8_t kUnc[16]  = {'U','N','C','O','M','P','R','E','S','S','E','D','_','I','M','G'};
    if (!kpage4k) return 0;
    uint32_t ks = ws_memeq(kpage4k, kUnc, 16) ? 0x14U : 0U;
    if (out_kstart) *out_kstart = ks;
    return ws_memeq(kpage4k + ks + 0x38U, kArm64, 4) &&
           ws_memeq(kpage4k + ks + 0x40U, kSig, 8);
}

/*
 * Check whether a 4096-byte boot partition sector 0 contains a standalone Sharky/WinSheng
 * UEFI Android boot v4 image (kernel_size ~770 KiB, ramdisk_size == 0).
 */
static inline int winsheng_is_uefi_boot_hdr(
    const uint8_t *sec4k,
    uint32_t *out_ksz,
    uint32_t *out_ver
) {
    static const uint8_t kMagic[8] = {'A', 'N', 'D', 'R', 'O', 'I', 'D', '!'};
    uint32_t ksz = ws_rd32(sec4k + 8);
    uint32_t rsz = ws_rd32(sec4k + 12);
    uint32_t hdr_sz = ws_rd32(sec4k + 20);
    uint32_t hdr_ver = ws_rd32(sec4k + 40);
    if (out_ksz) *out_ksz = ksz;
    if (out_ver) *out_ver = hdr_ver;
    if (!ws_memeq(sec4k, kMagic, 8)) return 0;
    if (hdr_ver != 4U) return 0;
    if (rsz != 0U) return 0;
    if (hdr_sz < 1580U || hdr_sz > WINSHENG_SECTOR_SIZE) return 0;
    if (ksz < WINSHENG_UEFI_MIN_KERNEL_SIZE || ksz >= WINSHENG_UEFI_MAX_KERNEL_SIZE) return 0;
    return 1;
}

static inline int winsheng_is_android_boot_hdr(const uint8_t *sec4k, uint32_t *out_ksz) {
    static const uint8_t kMagic[8] = {'A', 'N', 'D', 'R', 'O', 'I', 'D', '!'};
    uint32_t ksz = ws_rd32(sec4k + 8);
    if (out_ksz) *out_ksz = ksz;
    if (!ws_memeq(sec4k, kMagic, 8)) return 0;
    return (ksz >= WINSHENG_UEFI_MAX_KERNEL_SIZE) ? 1 : 0;
}

/*
 * Classify a boot partition from Page 0 (v4 header) and Page 1 (first 4 KiB of kernel).
 */
static inline int winsheng_classify_boot_slot(
    const uint8_t *page0_4k,
    const uint8_t *page1_4k,
    uint32_t *out_ksz,
    uint32_t *out_ver
) {
    static const uint8_t kMagic[8] = {'A', 'N', 'D', 'R', 'O', 'I', 'D', '!'};
    if (!page0_4k) return WINSHENG_BOOT_OTHER;
    uint32_t ksz = ws_rd32(page0_4k + 8);
    uint32_t ver = ws_rd32(page0_4k + 40);
    if (out_ksz) *out_ksz = ksz;
    if (out_ver) *out_ver = ver;
    if (!ws_memeq(page0_4k, kMagic, 8)) return WINSHENG_BOOT_OTHER;
    if (ksz > 0U && page1_4k && winsheng_is_dualboot_kernel_page(page1_4k, (void *)0)) {
        return WINSHENG_BOOT_DUALBOOT;
    }
    if (winsheng_is_uefi_boot_hdr(page0_4k, (void *)0, (void *)0)) {
        return WINSHENG_BOOT_UEFI;
    }
    if (winsheng_is_android_boot_hdr(page0_4k, (void *)0)) {
        return WINSHENG_BOOT_HYPEROS;
    }
    return WINSHENG_BOOT_OTHER;
}

/*
 * Validate candidate standalone UEFI image buffer before writing to UFS boot_a/boot_b.
 */
static inline int winsheng_validate_uefi_image(
    const uint8_t *img,
    uint64_t img_size,
    uint64_t part_bytes,
    uint32_t *out_ksz
) {
    if (!img) return 0;
    if (img_size < WINSHENG_SECTOR_SIZE || img_size > WINSHENG_UEFI_MAX_IMAGE_SIZE) return 0;
    if (part_bytes > 0 && img_size > part_bytes) return 0;
    uint32_t ksz = 0, ver = 0;
    if (!winsheng_is_uefi_boot_hdr(img, &ksz, &ver)) return 0;
    uint64_t aligned_k = ws_align_up_u64((uint64_t)ksz, WINSHENG_SECTOR_SIZE);
    if (WINSHENG_SECTOR_SIZE + aligned_k > img_size) return 0;
    if (out_ksz) *out_ksz = ksz;
    return 1;
}

/*
 * Validate BootShim.Dualboot.bin before patching a stock HyperOS or Dualboot kernel.
 */
static inline int winsheng_validate_dualboot_shim(
    const uint8_t *shim,
    uint32_t shim_len,
    uint64_t *out_fd_base,
    uint64_t *out_fd_size
) {
    static const uint8_t kArm64[4] = {'A', 'R', 'M', 0x64};
    static const uint8_t kSig[8]   = {'E', 'D', 'K', '2', '-', 'M', 'S', 'M'};
    static const uint8_t kExt[8]   = {'S', 'H', 'K', 'Y', 'D', 'B', '0', '1'};
    if (!shim) return 0;
    if (shim_len < WINSHENG_DUALBOOT_MIN_SHIM_SIZE ||
        shim_len > WINSHENG_DUALBOOT_MAX_SHIM_SIZE ||
        (shim_len & 3U) != 0U) {
        return 0;
    }
    uint32_t code0 = ws_rd32(shim + 0x00U);
    if ((code0 & 0xFC000000U) != 0x14000000U) return 0;
    if (!ws_memeq(shim + 0x38U, kArm64, 4)) return 0;
    if (!ws_memeq(shim + 0x40U, kSig, 8)) return 0;
    if (!ws_memeq(shim + 0x60U, kExt, 8)) return 0;
    uint64_t fd_base = ws_rd64(shim + 0x20U);
    uint64_t fd_size = ws_rd64(shim + 0x28U);
    if (fd_base == 0ULL || fd_size < WINSHENG_DUALBOOT_MIN_FD_SIZE ||
        fd_size > WINSHENG_DUALBOOT_MAX_FD_SIZE) {
        return 0;
    }
    if (out_fd_base) *out_fd_base = fd_base;
    if (out_fd_size) *out_fd_size = fd_size;
    return 1;
}

/*
 * Patch a stock HyperOS Android boot v4 image (OR losslessly re-patch an already-patched
 * BootShim.Dualboot image) in a caller-allocated buffer `work_buf` of capacity `work_cap`.
 *
 * Precondition:
 *   - `work_buf[0 .. cur_total_bytes)` contains the existing boot image read from UFS
 *     (Page 0 v4 header + Page 1.. kernel payload).
 *   - `work_cap >= out_total_bytes` (must hold Page 0 + aligned_orig_ksz + aligned_fd_len).
 *
 * Postcondition on WINSHENG_PATCH_OK:
 *   - `work_buf[0 .. *out_total_bytes)` is a complete, 4K-aligned Android boot v4
 *     single-slot multi-OS image preserving the stock HyperOS kernel and appending `uefi_fd`.
 */
static inline int winsheng_patch_dualboot_inplace(
    uint8_t       *work_buf,
    uint64_t       work_cap,
    uint64_t       cur_bytes,
    uint64_t       part_bytes,
    const uint8_t *shim,
    uint32_t       shim_len,
    const uint8_t *uefi_fd,
    uint32_t       fd_len,
    uint64_t      *out_total_bytes,
    uint32_t      *out_new_ksz,
    int           *out_was_update
) {
    static const uint8_t kMagic[8] = {'A', 'N', 'D', 'R', 'O', 'I', 'D', '!'};
    static const uint8_t kArm64[4] = {'A', 'R', 'M', 0x64};
    static const uint8_t kExt[8]   = {'S', 'H', 'K', 'Y', 'D', 'B', '0', '1'};
    static const uint8_t kUnc[16]  = {'U','N','C','O','M','P','R','E','S','S','E','D','_','I','M','G'};

    if (!work_buf || !shim || !uefi_fd || !out_total_bytes || !out_new_ksz) {
        return WINSHENG_PATCH_ERR_ARGS;
    }
    if (cur_bytes < 2ULL * WINSHENG_SECTOR_SIZE) {
        return WINSHENG_PATCH_ERR_BOOT_HDR;
    }
    if (!ws_memeq(work_buf, kMagic, 8)) {
        return WINSHENG_PATCH_ERR_BOOT_HDR;
    }
    uint32_t hdr_ver = ws_rd32(work_buf + 40U);
    uint32_t cur_ksz = ws_rd32(work_buf + 8U);
    uint32_t rsz     = ws_rd32(work_buf + 12U);
    uint32_t hdr_sz  = ws_rd32(work_buf + 20U);
    if (hdr_ver != 4U || rsz != 0U || hdr_sz < 1580U || hdr_sz > WINSHENG_SECTOR_SIZE) {
        return WINSHENG_PATCH_ERR_BOOT_HDR;
    }
    if (cur_ksz < WINSHENG_UEFI_MAX_KERNEL_SIZE ||
        WINSHENG_SECTOR_SIZE + (uint64_t)cur_ksz > cur_bytes) {
        return WINSHENG_PATCH_ERR_BOOT_HDR;
    }

    uint64_t shim_fd_base = 0, shim_fd_size = 0;
    if (!winsheng_validate_dualboot_shim(shim, shim_len, &shim_fd_base, &shim_fd_size)) {
        return WINSHENG_PATCH_ERR_BAD_SHIM;
    }
    if (fd_len < WINSHENG_DUALBOOT_MIN_FD_SIZE || fd_len > WINSHENG_DUALBOOT_MAX_FD_SIZE) {
        return WINSHENG_PATCH_ERR_BAD_FD;
    }
    uint32_t aligned_fd = (uint32_t)ws_align_up_u64((uint64_t)fd_len, WINSHENG_SECTOR_SIZE);
    /* Shim _StackSize is updated to exact 4K-aligned fd_len so BootShim copies the full FD */

    uint8_t *kbase = work_buf + WINSHENG_SECTOR_SIZE;
    /* Reject compressed kernels (gzip 1F 8B, lz4 02 21 4C 18, zstd 28 B5 2F FD) */
    if ((kbase[0] == 0x1FU && kbase[1] == 0x8BU) ||
        (kbase[0] == 0x02U && kbase[1] == 0x21U && kbase[2] == 0x4CU && kbase[3] == 0x18U) ||
        (kbase[0] == 0x28U && kbase[1] == 0xB5U && kbase[2] == 0x2FU && kbase[3] == 0xFDU)) {
        return WINSHENG_PATCH_ERR_COMPRESSED;
    }

    uint32_t kstart = ws_memeq(kbase, kUnc, 16) ? 0x14U : 0U;
    uint8_t *khdr = kbase + kstart;
    if (!ws_memeq(khdr + 0x38U, kArm64, 4)) {
        return WINSHENG_PATCH_ERR_BAD_ARM64;
    }

    uint32_t patched_branch = 0U;
    uint64_t text_offset    = 0ULL;
    uint64_t orig_img_sz    = 0ULL;
    uint64_t flags          = 0ULL;
    uint64_t orig_c01       = 0ULL;
    uint64_t orig_raw_pe    = 0ULL;
    uint64_t aligned_orig_k = 0ULL;
    int      was_update     = 0;

    if (winsheng_is_dualboot_kernel_page(kbase, (void *)0)) {
        /* Lossless re-update of an already-patched single-slot Dualboot kernel */
        was_update     = 1;
        patched_branch = ws_rd32(khdr + 0x04U);
        text_offset    = ws_rd64(khdr + 0x08U);
        flags          = ws_rd64(khdr + 0x18U);
        aligned_orig_k = ws_rd64(khdr + 0x30U);
        if ((patched_branch & 0xFC000000U) != 0x14000000U) {
            return WINSHENG_PATCH_ERR_BAD_ARM64;
        }
        if (aligned_orig_k < WINSHENG_UEFI_MAX_KERNEL_SIZE ||
            kstart + aligned_orig_k > (uint64_t)cur_ksz) {
            return WINSHENG_PATCH_ERR_BOOT_HDR;
        }
        if (ws_memeq(khdr + 0x60U, kExt, 8)) {
            orig_img_sz = ws_rd64(khdr + 0x48U);
            orig_c01    = ws_rd64(khdr + 0x50U);
            orig_raw_pe = ws_rd64(khdr + 0x58U);
        } else {
            orig_img_sz = ws_rd64(khdr + 0x10U);
            orig_c01    = 0ULL;
            orig_raw_pe = aligned_orig_k & 0xFFFFFFFFULL;
        }
    } else {
        /* First-time patch of a stock HyperOS ARM64 kernel */
        was_update = 0;
        uint32_t code0 = ws_rd32(khdr + 0x00U);
        uint32_t code1 = ws_rd32(khdr + 0x04U);
        if ((code1 & 0xFC000000U) == 0x14000000U) {
            /* Real Xiaomi sheng stock kernel: MZ stub at +0x00, B <entry> at +0x04 */
            patched_branch = code1;
        } else if ((code0 & 0xFC000000U) == 0x14000000U) {
            /* Standard ARM64 B <entry> at +0x00 -> shifts by +4 bytes to +0x04 -> imm26 - 1 */
            uint32_t imm26 = code0 & 0x03FFFFFFU;
            if (imm26 == 0U) return WINSHENG_PATCH_ERR_BAD_ARM64;
            patched_branch = 0x14000000U | ((imm26 - 1U) & 0x03FFFFFFU);
        } else {
            return WINSHENG_PATCH_ERR_BAD_ARM64;
        }
        text_offset = ws_rd64(khdr + 0x08U);
        orig_img_sz = ws_rd64(khdr + 0x10U);
        flags       = ws_rd64(khdr + 0x18U);
        uint32_t orig_pe = ws_rd32(khdr + 0x3CU);
        uint32_t raw_k   = cur_ksz - kstart;
        orig_c01    = (uint64_t)code0 | ((uint64_t)code1 << 32);
        orig_raw_pe = (uint64_t)raw_k | ((uint64_t)orig_pe << 32);
        aligned_orig_k = ws_align_up_u64((uint64_t)raw_k, WINSHENG_SECTOR_SIZE);
    }

    uint64_t new_ksz_u64 = (uint64_t)kstart + aligned_orig_k + (uint64_t)aligned_fd;
    uint64_t total_bytes = WINSHENG_SECTOR_SIZE + ws_align_up_u64(new_ksz_u64, WINSHENG_SECTOR_SIZE);
    if (total_bytes > work_cap || total_bytes > WINSHENG_DUALBOOT_MAX_BOOT_SIZE) {
        return WINSHENG_PATCH_ERR_NO_SPACE;
    }
    if (part_bytes > 0ULL && total_bytes > part_bytes) {
        return WINSHENG_PATCH_ERR_NO_SPACE;
    }

    /* Zero any alignment gap between original raw kernel end and aligned_orig_k */
    if (!was_update) {
        uint64_t raw_end = (uint64_t)kstart + (uint64_t)(cur_ksz - kstart);
        uint64_t aln_end = (uint64_t)kstart + aligned_orig_k;
        if (aln_end > raw_end) {
            ws_memset(kbase + raw_end, 0, aln_end - raw_end);
        }
    }

    /* Overlay BootShim.Dualboot.bin at kernel start and patch dynamic header fields */
    ws_memcpy(khdr, shim, shim_len);
    ws_wr32(khdr + 0x04U, patched_branch);
    ws_wr64(khdr + 0x08U, text_offset);
    uint64_t needed_img_sz = aligned_orig_k + (uint64_t)aligned_fd;
    if (orig_img_sz > needed_img_sz) needed_img_sz = orig_img_sz;
    uint64_t patched_img_sz = ws_align_up_u64(needed_img_sz, 2ULL * 1024ULL * 1024ULL);
    ws_wr64(khdr + 0x10U, patched_img_sz);
    ws_wr64(khdr + 0x18U, flags);
    ws_wr64(khdr + 0x20U, shim_fd_base);
    ws_wr64(khdr + 0x28U, (uint64_t)aligned_fd);
    ws_wr64(khdr + 0x30U, aligned_orig_k);
    ws_wr64(khdr + 0x48U, orig_img_sz);
    ws_wr64(khdr + 0x50U, orig_c01);
    ws_wr64(khdr + 0x58U, orig_raw_pe);

    /* Append SILICIUM_UEFI.fd right at khdr + aligned_orig_k and zero-pad to 4K */
    uint8_t *fd_dst = khdr + aligned_orig_k;
    ws_memcpy(fd_dst, uefi_fd, fd_len);
    if (aligned_fd > fd_len) {
        ws_memset(fd_dst + fd_len, 0, aligned_fd - fd_len);
    }

    /* Update UNCOMPRESSED_IMG length if wrapped */
    if (kstart == 0x14U) {
        ws_wr32(kbase + 0x10U, (uint32_t)(aligned_orig_k + (uint64_t)aligned_fd));
    }

    /* Zero any trailing padding up to total_bytes */
    if (total_bytes > WINSHENG_SECTOR_SIZE + new_ksz_u64) {
        ws_memset(work_buf + WINSHENG_SECTOR_SIZE + new_ksz_u64, 0,
                  total_bytes - (WINSHENG_SECTOR_SIZE + new_ksz_u64));
    }

    /* Update Android Boot Image v4 header kernel_size (+8) and clear stale signature_size (+44) */
    ws_wr32(work_buf + 8U, (uint32_t)new_ksz_u64);
    ws_wr32(work_buf + 44U, 0U);

    *out_total_bytes = total_bytes;
    *out_new_ksz     = (uint32_t)new_ksz_u64;
    if (out_was_update) *out_was_update = was_update;
    return WINSHENG_PATCH_OK;
}

/*
 * Parse a 4K-sector GPT buffer (6 sectors = 24 KiB: LBA 0..5) for boot_a and boot_b.
 * Resilient against Win11 26H2 partmgr pelba!=2 drift by verifying CRC at LBA 2.
 */
static inline int winsheng_find_boot_slots_in_gpt(
    const uint8_t *gpt_buf,
    uint32_t gpt_buf_len,
    WinShengGptBootSlots *out
) {
    static const uint8_t kEfiPart[8] = {'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'};
    if (!gpt_buf || !out || gpt_buf_len < 6U * WINSHENG_SECTOR_SIZE) return 0;
    out->slot_a.found = 0;
    out->slot_a.first_lba = 0;
    out->slot_a.last_lba = 0;
    out->slot_a.attrs = 0;
    out->slot_b.found = 0;
    out->slot_b.first_lba = 0;
    out->slot_b.last_lba = 0;
    out->slot_b.attrs = 0;
    out->gpt_pelba_used = 0;

    const uint8_t *hdr = gpt_buf + WINSHENG_SECTOR_SIZE;
    if (!ws_memeq(hdr, kEfiPart, 8)) return 0;

    uint32_t hsz   = ws_rd32(hdr + 12);
    uint64_t pelba = ws_rd64(hdr + 72);
    uint32_t npe   = ws_rd32(hdr + 80);
    uint32_t pesz  = ws_rd32(hdr + 84);
    uint32_t pecrc = ws_rd32(hdr + 88);
    if (hsz != 92U || pesz != 128U || npe == 0U || npe > 128U) return 0;

    uint32_t arr_bytes = npe * pesz;
    if (arr_bytes > 4U * WINSHENG_SECTOR_SIZE) return 0;

    uint64_t use_lba = pelba;
    if (use_lba < 2U || (use_lba * WINSHENG_SECTOR_SIZE + arr_bytes) > gpt_buf_len ||
        ws_crc32_ieee(gpt_buf + use_lba * WINSHENG_SECTOR_SIZE, arr_bytes) != pecrc) {
        if (ws_crc32_ieee(gpt_buf + 2U * WINSHENG_SECTOR_SIZE, arr_bytes) != pecrc) {
            return 0;
        }
        use_lba = 2U;
    }

    out->gpt_pelba_used = use_lba;
    const uint8_t *entries = gpt_buf + use_lba * WINSHENG_SECTOR_SIZE;
    for (uint32_t i = 0; i < npe; i++) {
        const uint8_t *e = entries + i * pesz;
        uint64_t flba = ws_rd64(e + 32);
        uint64_t llba = ws_rd64(e + 40);
        uint64_t attrs = ws_rd64(e + 48);
        if (flba == 0U || llba < flba) continue;
        if (ws_utf16_eq_ascii(e + 56, "boot_a")) {
            out->slot_a.found = 1;
            out->slot_a.first_lba = flba;
            out->slot_a.last_lba = llba;
            out->slot_a.attrs = attrs;
        } else if (ws_utf16_eq_ascii(e + 56, "boot_b")) {
            out->slot_b.found = 1;
            out->slot_b.first_lba = flba;
            out->slot_b.last_lba = llba;
            out->slot_b.attrs = attrs;
        }
    }
    return (out->slot_a.found && out->slot_b.found) ? 1 : 0;
}

static inline int ws_pick_active_slot(uint64_t a_attrs, uint64_t b_attrs) {
    int a_act = ((a_attrs >> 50) & 1ULL) ? 1 : 0;
    int b_act = ((b_attrs >> 50) & 1ULL) ? 1 : 0;
    if (a_act && !b_act) return WINSHENG_SLOT_A;
    if (b_act && !a_act) return WINSHENG_SLOT_B;
    uint64_t a_pri = (a_attrs >> 48) & 3ULL;
    uint64_t b_pri = (b_attrs >> 48) & 3ULL;
    if (b_pri > a_pri) return WINSHENG_SLOT_B;
    return WINSHENG_SLOT_A;
}

/*
 * Legacy UEFI-only slot chooser (kept for backward compatibility).
 */
static inline int winsheng_choose_uefi_target_slot(
    int a_is_uefi,
    int b_is_uefi,
    uint64_t a_attrs,
    uint64_t b_attrs,
    int single_boot
) {
    if (a_is_uefi && !b_is_uefi) return WINSHENG_SLOT_A;
    if (!a_is_uefi && b_is_uefi) return WINSHENG_SLOT_B;
    if (a_is_uefi && b_is_uefi)  return ws_pick_active_slot(a_attrs, b_attrs);
    if (single_boot)             return ws_pick_active_slot(a_attrs, b_attrs);
    return WINSHENG_SLOT_NONE;
}

/*
 * Unified planner for WinShengUefiFlash:
 *   req_dualboot == 1 (--dualboot):
 *     - If either slot is already DUALBOOT -> update that DUALBOOT slot in-place (active if both).
 *     - Else if active slot is HYPEROS     -> patch active slot in-place (fresh single-slot install!).
 *     - Else if active slot is legacy UEFI & inactive slot is HYPEROS
 *                                          -> MIGRATE_DUALBOOT: patch inactive HyperOS slot (preserving its
 *                                             matching vendor_boot/init_boot/system slot!) and update active
 *                                             legacy UEFI slot with bridge UEFI-sheng.img so next boot auto-switches!
 *   req_auto == 1 (--auto, default for update-drivers):
 *     - If either slot is DUALBOOT         -> update DUALBOOT slot in-place!
 *     - Else if either slot is legacy UEFI -> update legacy UEFI slot in-place with raw UEFI img!
 *     - Else if single_boot                -> update active slot with raw UEFI img!
 *     - Else                               -> SKIP (never clobber stock HyperOS!).
 */
static inline WinShengUpdatePlan winsheng_plan_update(
    int kind_a,
    int kind_b,
    uint64_t a_attrs,
    uint64_t b_attrs,
    int req_dualboot,
    int req_auto,
    int single_boot
) {
    WinShengUpdatePlan p = { WINSHENG_ACTION_SKIP, WINSHENG_SLOT_NONE };
    int active = ws_pick_active_slot(a_attrs, b_attrs);
    int inactive = (active == WINSHENG_SLOT_A) ? WINSHENG_SLOT_B : WINSHENG_SLOT_A;

    if (req_dualboot) {
        if (kind_a == WINSHENG_BOOT_DUALBOOT && kind_b != WINSHENG_BOOT_DUALBOOT) {
            p.action = WINSHENG_ACTION_DUALBOOT; p.target_slot = WINSHENG_SLOT_A; return p;
        }
        if (kind_b == WINSHENG_BOOT_DUALBOOT && kind_a != WINSHENG_BOOT_DUALBOOT) {
            p.action = WINSHENG_ACTION_DUALBOOT; p.target_slot = WINSHENG_SLOT_B; return p;
        }
        if (kind_a == WINSHENG_BOOT_DUALBOOT && kind_b == WINSHENG_BOOT_DUALBOOT) {
            p.action = WINSHENG_ACTION_DUALBOOT; p.target_slot = active; return p;
        }
        int act_kind   = (active == WINSHENG_SLOT_A) ? kind_a : kind_b;
        int inact_kind = (active == WINSHENG_SLOT_A) ? kind_b : kind_a;
        if (act_kind == WINSHENG_BOOT_HYPEROS) {
            p.action = WINSHENG_ACTION_DUALBOOT; p.target_slot = active; return p;
        }
        if (act_kind == WINSHENG_BOOT_UEFI && inact_kind == WINSHENG_BOOT_HYPEROS) {
            p.action = WINSHENG_ACTION_MIGRATE_DUALBOOT; p.target_slot = inactive; return p;
        }
        return p;
    }

    if (req_auto) {
        if (kind_a == WINSHENG_BOOT_DUALBOOT && kind_b != WINSHENG_BOOT_DUALBOOT) {
            p.action = WINSHENG_ACTION_DUALBOOT; p.target_slot = WINSHENG_SLOT_A; return p;
        }
        if (kind_b == WINSHENG_BOOT_DUALBOOT && kind_a != WINSHENG_BOOT_DUALBOOT) {
            p.action = WINSHENG_ACTION_DUALBOOT; p.target_slot = WINSHENG_SLOT_B; return p;
        }
        if (kind_a == WINSHENG_BOOT_DUALBOOT && kind_b == WINSHENG_BOOT_DUALBOOT) {
            p.action = WINSHENG_ACTION_DUALBOOT; p.target_slot = active; return p;
        }
        int uefi_slot = winsheng_choose_uefi_target_slot(
            kind_a == WINSHENG_BOOT_UEFI, kind_b == WINSHENG_BOOT_UEFI,
            a_attrs, b_attrs, single_boot);
        if (uefi_slot != WINSHENG_SLOT_NONE) {
            p.action = WINSHENG_ACTION_UEFI_RAW; p.target_slot = uefi_slot; return p;
        }
        return p;
    }

    /* Legacy raw UEFI mode */
    int uefi_slot = winsheng_choose_uefi_target_slot(
        kind_a == WINSHENG_BOOT_UEFI, kind_b == WINSHENG_BOOT_UEFI,
        a_attrs, b_attrs, single_boot);
    if (uefi_slot != WINSHENG_SLOT_NONE) {
        p.action = WINSHENG_ACTION_UEFI_RAW; p.target_slot = uefi_slot;
    }
    return p;
}

#endif /* WINSHENG_UEFI_CORE_H */
