#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../tools/WinShengUefiCore.h"

static void wr32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static void wr64_le(uint8_t *p, uint64_t v) {
    wr32_le(p, (uint32_t)(v & 0xFFFFFFFFU));
    wr32_le(p + 4, (uint32_t)(v >> 32));
}

static void make_boot_hdr(uint8_t *sec4k, uint32_t ksz, uint32_t rsz, uint32_t hdr_sz, uint32_t ver) {
    memset(sec4k, 0, WINSHENG_SECTOR_SIZE);
    memcpy(sec4k, "ANDROID!", 8);
    wr32_le(sec4k + 8, ksz);
    wr32_le(sec4k + 12, rsz);
    wr32_le(sec4k + 20, hdr_sz);
    wr32_le(sec4k + 40, ver);
}

static void write_utf16(uint8_t *dst, const char *s) {
    memset(dst, 0, 72);
    for (size_t i = 0; s[i] && i < 36; i++) {
        dst[i * 2] = (uint8_t)s[i];
        dst[i * 2 + 1] = 0;
    }
}

static void make_synthetic_lun4_gpt(uint8_t *buf6, uint64_t hdr_pelba) {
    memset(buf6, 0, 6 * WINSHENG_SECTOR_SIZE);
    uint8_t *entries = buf6 + 2 * WINSHENG_SECTOR_SIZE;

    /* Entry 0: boot_a (allocated non-zero TypeGUID) */
    entries[0 * 128 + 0] = 0xA2;
    wr64_le(entries + 0 * 128 + 32, 81542ULL);
    wr64_le(entries + 0 * 128 + 40, 130693ULL);
    wr64_le(entries + 0 * 128 + 48, 0x007F000000000000ULL);
    write_utf16(entries + 0 * 128 + 56, "boot_a");

    /* Entry 1: boot_b (allocated non-zero TypeGUID) */
    entries[1 * 128 + 0] = 0xA2;
    wr64_le(entries + 1 * 128 + 32, 292115ULL);
    wr64_le(entries + 1 * 128 + 40, 341266ULL);
    wr64_le(entries + 1 * 128 + 48, 0x003A000000000000ULL);
    write_utf16(entries + 1 * 128 + 56, "boot_b");

    uint32_t npe = 96;
    uint32_t pecrc = ws_crc32_ieee(entries, npe * 128);
    uint8_t *hdr = buf6 + WINSHENG_SECTOR_SIZE;
    memcpy(hdr, "EFI PART", 8);
    wr32_le(hdr + 12, 92);
    wr64_le(hdr + 40, 6ULL);
    wr64_le(hdr + 48, 1048575ULL);
    wr64_le(hdr + 72, hdr_pelba);
    wr32_le(hdr + 80, npe);
    wr32_le(hdr + 84, 128);
    wr32_le(hdr + 88, pecrc);
    wr32_le(hdr + 16, 0);
    wr32_le(hdr + 16, ws_crc32_ieee(hdr, 92));
}

static void test_header_classification(void) {
    uint8_t sec[WINSHENG_SECTOR_SIZE];
    uint32_t ksz = 0, ver = 0;

    /* Real UEFI-sheng.img parameters */
    make_boot_hdr(sec, 785062, 0, 1584, 4);
    assert(winsheng_is_uefi_boot_hdr(sec, &ksz, &ver) == 1);
    assert(ksz == 785062 && ver == 4);
    assert(winsheng_is_android_boot_hdr(sec, NULL) == 0);

    /* Real HyperOS 3 boot_b parameters (47.5 MiB kernel, rsz=0) */
    make_boot_hdr(sec, 47577600, 0, 1584, 4);
    assert(winsheng_is_uefi_boot_hdr(sec, NULL, NULL) == 0);
    assert(winsheng_is_android_boot_hdr(sec, &ksz) == 1);
    assert(ksz == 47577600);

    /* Real HyperOS 4.0.2.0 (Android 17) boot parameters (21.7 MB gzip kernel + 61.2 MB ramdisk) */
    make_boot_hdr(sec, 21738202, 61256358, 1584, 4);
    assert(winsheng_is_uefi_boot_hdr(sec, NULL, NULL) == 0);
    assert(winsheng_is_android_boot_hdr(sec, &ksz) == 1);
    assert(ksz == 21738202);

    /* Ramdisk non-zero -> NOT UEFI, IS Android even if gzipped kernel < 4 MiB */
    make_boot_hdr(sec, 785062, 4096, 1584, 4);
    assert(winsheng_is_uefi_boot_hdr(sec, NULL, NULL) == 0);
    assert(winsheng_is_android_boot_hdr(sec, NULL) == 1);

    /* Corrupt magic -> neither */
    memset(sec, 0xFF, sizeof(sec));
    assert(winsheng_is_uefi_boot_hdr(sec, NULL, NULL) == 0);
    assert(winsheng_is_android_boot_hdr(sec, NULL) == 0);
    printf("[PASS] test_header_classification\n");
}

static void test_slot_selection_matrix(void) {
    uint64_t a_act = 0x007F000000000000ULL;
    uint64_t b_inact = 0x003A000000000000ULL;
    uint64_t a_inact = 0x003A000000000000ULL;
    uint64_t b_act = 0x007F000000000000ULL;

    /* Case 1: boot_a=UEFI, boot_b=HyperOS (even if HyperOS is currently active!) -> MUST pick boot_a */
    assert(winsheng_choose_uefi_target_slot(1, 0, a_act, b_inact, 0) == WINSHENG_SLOT_A);
    assert(winsheng_choose_uefi_target_slot(1, 0, a_inact, b_act, 0) == WINSHENG_SLOT_A);

    /* Case 2: boot_a=HyperOS, boot_b=UEFI (even if HyperOS is active!) -> MUST pick boot_b */
    assert(winsheng_choose_uefi_target_slot(0, 1, a_act, b_inact, 0) == WINSHENG_SLOT_B);
    assert(winsheng_choose_uefi_target_slot(0, 1, a_inact, b_act, 0) == WINSHENG_SLOT_B);

    /* Case 3: Both slots UEFI -> pick active slot */
    assert(winsheng_choose_uefi_target_slot(1, 1, a_act, b_inact, 0) == WINSHENG_SLOT_A);
    assert(winsheng_choose_uefi_target_slot(1, 1, a_inact, b_act, 0) == WINSHENG_SLOT_B);

    /* Case 4: Neither slot UEFI in dual-boot -> MUST return NONE (never clobber HyperOS!) */
    assert(winsheng_choose_uefi_target_slot(0, 0, a_act, b_inact, 0) == WINSHENG_SLOT_NONE);
    assert(winsheng_choose_uefi_target_slot(0, 0, a_inact, b_act, 0) == WINSHENG_SLOT_NONE);

    /* Case 5: Neither slot UEFI in single-boot -> pick active slot */
    assert(winsheng_choose_uefi_target_slot(0, 0, a_act, b_inact, 1) == WINSHENG_SLOT_A);
    assert(winsheng_choose_uefi_target_slot(0, 0, a_inact, b_act, 1) == WINSHENG_SLOT_B);
    printf("[PASS] test_slot_selection_matrix\n");
}

static void test_gpt_parsing_and_pelba_drift(void) {
    uint8_t gpt[6 * WINSHENG_SECTOR_SIZE];
    WinShengGptBootSlots slots;

    /* Normal pelba=2 */
    make_synthetic_lun4_gpt(gpt, 2);
    assert(winsheng_find_boot_slots_in_gpt(gpt, sizeof(gpt), &slots) == 1);
    assert(slots.gpt_pelba_used == 2);
    assert(slots.slot_a.first_lba == 81542ULL && slots.slot_a.last_lba == 130693ULL);
    assert(slots.slot_b.first_lba == 292115ULL && slots.slot_b.last_lba == 341266ULL);

    /* partmgr.sys mutated pelba=3 without moving entries out of LBA 2 */
    make_synthetic_lun4_gpt(gpt, 3);
    assert(winsheng_find_boot_slots_in_gpt(gpt, sizeof(gpt), &slots) == 1);
    assert(slots.gpt_pelba_used == 2);
    assert(slots.slot_a.first_lba == 81542ULL && slots.slot_b.first_lba == 292115ULL);

    /* Corrupted header CRC32 must be rejected */
    gpt[WINSHENG_SECTOR_SIZE + 16] ^= 0xFF;
    assert(winsheng_find_boot_slots_in_gpt(gpt, sizeof(gpt), &slots) == 0);

    /* Unallocated (zero TypeGUID) entry must be rejected */
    make_synthetic_lun4_gpt(gpt, 2);
    memset(gpt + 2 * WINSHENG_SECTOR_SIZE, 0, 16);
    uint32_t pecrc2 = ws_crc32_ieee(gpt + 2 * WINSHENG_SECTOR_SIZE, 96 * 128);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 88, pecrc2);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, 0);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, ws_crc32_ieee(gpt + WINSHENG_SECTOR_SIZE, 92));
    assert(winsheng_find_boot_slots_in_gpt(gpt, sizeof(gpt), &slots) == 0);

    /* P0-R3-02: first_usable == 0 and boot_a starting at LBA 0 must be rejected */
    make_synthetic_lun4_gpt(gpt, 2);
    wr64_le(gpt + 2 * WINSHENG_SECTOR_SIZE + 0 * 128 + 32, 0ULL);
    wr64_le(gpt + WINSHENG_SECTOR_SIZE + 40, 0ULL);
    pecrc2 = ws_crc32_ieee(gpt + 2 * WINSHENG_SECTOR_SIZE, 96 * 128);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 88, pecrc2);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, 0);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, ws_crc32_ieee(gpt + WINSHENG_SECTOR_SIZE, 92));
    assert(winsheng_find_boot_slots_in_gpt(gpt, sizeof(gpt), &slots) == 0);

    /* P0-R3-02: Duplicate allocated boot_a must be rejected */
    make_synthetic_lun4_gpt(gpt, 2);
    uint8_t *dup_ent = gpt + 2 * WINSHENG_SECTOR_SIZE + 2 * 128;
    dup_ent[0] = 0xA2;
    wr64_le(dup_ent + 32, 400000ULL);
    wr64_le(dup_ent + 40, 449151ULL);
    wr64_le(dup_ent + 48, 0x007F000000000000ULL);
    write_utf16(dup_ent + 56, "boot_a");
    pecrc2 = ws_crc32_ieee(gpt + 2 * WINSHENG_SECTOR_SIZE, 96 * 128);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 88, pecrc2);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, 0);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, ws_crc32_ieee(gpt + WINSHENG_SECTOR_SIZE, 92));
    assert(winsheng_find_boot_slots_in_gpt(gpt, sizeof(gpt), &slots) == 0);

    /* P0-R3-02: Overlapping boot_a and boot_b must be rejected */
    make_synthetic_lun4_gpt(gpt, 2);
    wr64_le(gpt + 2 * WINSHENG_SECTOR_SIZE + 1 * 128 + 32, 130693ULL);
    wr64_le(gpt + 2 * WINSHENG_SECTOR_SIZE + 1 * 128 + 40, 179844ULL);
    pecrc2 = ws_crc32_ieee(gpt + 2 * WINSHENG_SECTOR_SIZE, 96 * 128);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 88, pecrc2);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, 0);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, ws_crc32_ieee(gpt + WINSHENG_SECTOR_SIZE, 92));
    assert(winsheng_find_boot_slots_in_gpt(gpt, sizeof(gpt), &slots) == 0);

    /* P0-R4-01: Third allocated partition overlapping boot_a must be rejected */
    make_synthetic_lun4_gpt(gpt, 2);
    uint8_t *third_ent = gpt + 2 * WINSHENG_SECTOR_SIZE + 2 * 128;
    third_ent[0] = 0xB3;
    wr64_le(third_ent + 32, 100000ULL);
    wr64_le(third_ent + 40, 150000ULL);
    write_utf16(third_ent + 56, "vendor_boot_a");
    pecrc2 = ws_crc32_ieee(gpt + 2 * WINSHENG_SECTOR_SIZE, 96 * 128);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 88, pecrc2);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, 0);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, ws_crc32_ieee(gpt + WINSHENG_SECTOR_SIZE, 92));
    assert(winsheng_find_boot_slots_in_gpt(gpt, sizeof(gpt), &slots) == 0);

    /* P0-R4-01: Duplicate allocated boot_b below first_usable must be rejected */
    make_synthetic_lun4_gpt(gpt, 2);
    uint8_t *bad_dup_b = gpt + 2 * WINSHENG_SECTOR_SIZE + 2 * 128;
    bad_dup_b[0] = 0xA2;
    wr64_le(bad_dup_b + 32, 3ULL);
    wr64_le(bad_dup_b + 40, 5ULL);
    write_utf16(bad_dup_b + 56, "boot_b");
    pecrc2 = ws_crc32_ieee(gpt + 2 * WINSHENG_SECTOR_SIZE, 96 * 128);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 88, pecrc2);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, 0);
    wr32_le(gpt + WINSHENG_SECTOR_SIZE + 16, ws_crc32_ieee(gpt + WINSHENG_SECTOR_SIZE, 92));
    assert(winsheng_find_boot_slots_in_gpt(gpt, sizeof(gpt), &slots) == 0);
    printf("[PASS] test_gpt_parsing_and_pelba_drift\n");
}

static void test_real_uefi_images(void) {
    const char *paths[3] = {
        "dist/UEFI-sheng.img",
        "dist/UEFI-sheng-12gb.img",
        "dist/UEFI-sheng-16gb.img"
    };
    for (int i = 0; i < 3; i++) {
        FILE *f = fopen(paths[i], "rb");
        if (!f) {
            printf("[SKIP] real image %s not present (gitignored dist/)\n", paths[i]);
            continue;
        }
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *buf = (uint8_t *)malloc((size_t)sz);
        assert(buf != NULL);
        assert(fread(buf, 1, (size_t)sz, f) == (size_t)sz);
        fclose(f);

        uint32_t ksz = 0;
        assert(winsheng_validate_uefi_image(buf, (uint64_t)sz, 192ULL * 1024 * 1024, &ksz) == 1);
        /* Truncated image must fail */
        assert(winsheng_validate_uefi_image(buf, (uint64_t)sz - 4096, 192ULL * 1024 * 1024, NULL) == 0);
        /* Partition too small must fail */
        assert(winsheng_validate_uefi_image(buf, (uint64_t)sz, 65536, NULL) == 0);
        printf("[PASS] real image %s validated (size=%ld, ksz=%u)\n", paths[i], sz, ksz);
        free(buf);
    }
}

static void test_dualboot_patching_and_planning(void) {
    /* 1. Build valid BootShim.Dualboot.bin (400B) matching BootShim/BootShim.Dualboot.S */
    uint8_t shim[400];
    memset(shim, 0, sizeof(shim));
    wr32_le(shim + 0x00, 0x1400001AU); /* b _Start (+0x68) */
    wr32_le(shim + 0x04, 0x14800000U); /* placeholder _KernelStart */
    wr64_le(shim + 0x10, 0x0BADFACEULL);
    wr64_le(shim + 0x18, 0x0AULL);
    wr64_le(shim + 0x20, 0xA7100000ULL); /* FD_BASE */
    wr64_le(shim + 0x28, 0x00300000ULL); /* FD_SIZE */
    wr64_le(shim + 0x30, 0xDEADBEEFULL);
    memcpy(shim + 0x38, "ARM\x64", 4);
    memcpy(shim + 0x40, "EDK2-MSM", 8);
    memcpy(shim + 0x60, "SHKYDB01", 8);

    uint64_t fb = 0, fs = 0;
    assert(winsheng_validate_dualboot_shim(shim, sizeof(shim), &fb, &fs) == 1);
    assert(fb == 0xA7100000ULL && fs == 0x00300000ULL);

    /* 2. Synthetic exact clone of real Xiaomi Pad 6S Pro (sheng) stock HyperOS boot_b:
     *    v4 header, unaligned raw kernel >4 MiB, code0="MZ"(0xFA405A4D), code1=0x14A1FFFF,
     *    image_size=0x2E00000, flags=0xA, "ARMd" at +0x38, pe_off=0x40. */
    uint32_t raw_k = 5U * 1024U * 1024U + 123U;
    uint64_t aln_k = ws_align_up_u64(raw_k, WINSHENG_SECTOR_SIZE);
    uint32_t fd_sz = 0x00300000U;
    uint64_t cap = WINSHENG_SECTOR_SIZE + aln_k + fd_sz + 4U * WINSHENG_SECTOR_SIZE;
    uint8_t *work = (uint8_t *)calloc(1, (size_t)cap);
    uint8_t *fd1  = (uint8_t *)malloc(fd_sz);
    uint8_t *fd2  = (uint8_t *)malloc(fd_sz);
    assert(work && fd1 && fd2);
    memset(fd1, 0xA5, fd_sz);
    memcpy(fd1, "FD_V1_MARKER", 12);
    memcpy(fd1 + 0x28, "_FVH", 4);
    memset(fd2, 0x5A, fd_sz);
    memcpy(fd2, "FD_V2_MARKER", 12);
    memcpy(fd2 + 0x28, "_FVH", 4);

    make_boot_hdr(work, raw_k, 0, 1584, 4);
    memcpy(work + 44, "console=ttyMSM0", 16); /* Verify v4 cmdline (+44) is preserved */
    wr32_le(work + 1580, 4096); /* Simulate AVB v4 signature_size (+1580) that must be cleared */
    uint8_t *k = work + WINSHENG_SECTOR_SIZE;
    wr32_le(k + 0x00, 0xFA405A4DU);
    wr32_le(k + 0x04, 0x14080000U); /* b +0x200000 (inside 4 MiB test kernel, past shim) */
    wr64_le(k + 0x08, 0ULL);
    wr64_le(k + 0x10, 0x2E00000ULL);
    wr64_le(k + 0x18, 0x0AULL);
    memcpy(k + 0x38, "ARM\x64", 4);
    wr32_le(k + 0x3C, 0x40U);
    memcpy(k + 0x40, "PE\0\0", 4);
    memcpy(k + 0x1000, "HYPEROS_BODY_OK!", 16);
    memcpy(k + raw_k - 16, "HYPEROS_TAIL_OK!", 16);

    assert(winsheng_classify_boot_slot(work, k, NULL, NULL) == WINSHENG_BOOT_HYPEROS);

    /* 2a0. P2-R4-02: Filler FD missing _FVH signature at 0x28 must be rejected */
    uint8_t *bad_fd = (uint8_t *)calloc(1, fd_sz);
    assert(bad_fd != NULL);
    {
        uint64_t tmp_tot = 0; uint32_t tmp_ksz = 0; int tmp_upd = 0;
        int brc = winsheng_patch_dualboot_inplace(
            work, cap, WINSHENG_SECTOR_SIZE + aln_k, 192ULL * 1024 * 1024,
            shim, sizeof(shim), bad_fd, fd_sz,
            &tmp_tot, &tmp_ksz, &tmp_upd);
        assert(brc == WINSHENG_PATCH_ERR_BAD_FD);
    }
    free(bad_fd);

    /* 2a. Fresh patch: stock HyperOS -> Dualboot v1 */
    uint64_t out_tot1 = 0;
    uint32_t out_ksz1 = 0;
    int was_upd1 = -1;
    uint64_t cur_bytes = WINSHENG_SECTOR_SIZE + aln_k;
    int rc = winsheng_patch_dualboot_inplace(
        work, cap, cur_bytes, 192ULL * 1024 * 1024,
        shim, sizeof(shim), fd1, fd_sz,
        &out_tot1, &out_ksz1, &was_upd1);
    assert(rc == WINSHENG_PATCH_OK && was_upd1 == 0);
    assert(out_ksz1 == (uint32_t)(aln_k + fd_sz));
    assert(out_tot1 == WINSHENG_SECTOR_SIZE + aln_k + fd_sz);
    assert(memcmp(work + 44, "console=ttyMSM0", 16) == 0); /* v4 cmdline preserved */
    assert(ws_rd32(work + 1580) == 0U); /* stale v4 sig_sz (+1580) cleared */
    assert(winsheng_classify_boot_slot(work, k, NULL, NULL) == WINSHENG_BOOT_DUALBOOT);
    assert(ws_rd32(k + 0x04) == 0x14080000U);
    assert(ws_rd64(k + 0x10) == 0x2E00000ULL); /* max(46 MiB, 8 MiB) aligned 2M = 46 MiB */
    assert(ws_rd64(k + 0x18) == 0x0AULL);
    assert(ws_rd64(k + 0x20) == 0xA7100000ULL);
    assert(ws_rd64(k + 0x28) == (uint64_t)fd_sz);
    assert(ws_rd64(k + 0x30) == aln_k);
    assert(ws_rd64(k + 0x48) == 0x2E00000ULL);
    assert(memcmp(k + 0x1000, "HYPEROS_BODY_OK!", 16) == 0);
    assert(memcmp(k + raw_k - 16, "HYPEROS_TAIL_OK!", 16) == 0);
    assert(memcmp(k + aln_k, "FD_V1_MARKER", 12) == 0);

    /* 2b. Lossless re-update: Dualboot v1 -> Dualboot v2 */
    uint64_t out_tot2 = 0;
    uint32_t out_ksz2 = 0;
    int was_upd2 = -1;
    rc = winsheng_patch_dualboot_inplace(
        work, cap, out_tot1, 192ULL * 1024 * 1024,
        shim, sizeof(shim), fd2, fd_sz,
        &out_tot2, &out_ksz2, &was_upd2);
    assert(rc == WINSHENG_PATCH_OK && was_upd2 == 1);
    assert(out_tot2 == out_tot1 && out_ksz2 == out_ksz1);
    assert(ws_rd32(k + 0x04) == 0x14080000U);
    assert(ws_rd64(k + 0x30) == aln_k);
    assert(ws_rd64(k + 0x48) == 0x2E00000ULL);
    assert(memcmp(k + raw_k - 16, "HYPEROS_TAIL_OK!", 16) == 0);
    assert(memcmp(k + aln_k, "FD_V2_MARKER", 12) == 0);

    /* 2c. Unsupported/corrupt compressed kernel rejection (corrupt gzip, lz4, zstd) */
    k[0] = 0x1FU; k[1] = 0x8BU; k[2] = 0x00U;
    rc = winsheng_patch_dualboot_inplace(
        work, cap, out_tot2, 192ULL * 1024 * 1024,
        shim, sizeof(shim), fd2, fd_sz,
        &out_tot2, &out_ksz2, &was_upd2);
    assert(rc == WINSHENG_PATCH_ERR_COMPRESSED);

    k[0] = 0x02U; k[1] = 0x21U; k[2] = 0x4CU; k[3] = 0x18U; /* LZ4 */
    rc = winsheng_patch_dualboot_inplace(
        work, cap, out_tot2, 192ULL * 1024 * 1024,
        shim, sizeof(shim), fd2, fd_sz,
        &out_tot2, &out_ksz2, &was_upd2);
    assert(rc == WINSHENG_PATCH_ERR_COMPRESSED);

    k[0] = 0x28U; k[1] = 0xB5U; k[2] = 0x2FU; k[3] = 0xFDU; /* Zstd */
    rc = winsheng_patch_dualboot_inplace(
        work, cap, out_tot2, 192ULL * 1024 * 1024,
        shim, sizeof(shim), fd2, fd_sz,
        &out_tot2, &out_ksz2, &was_upd2);
    assert(rc == WINSHENG_PATCH_ERR_COMPRESSED);

    /* 2d. Standard ARM64 branch at code0 (+0x00) -> imm26 decremented by 1 at +0x04 */
    memset(work, 0, (size_t)cap);
    make_boot_hdr(work, raw_k, 0, 1584, 4);
    wr32_le(k + 0x00, 0x14000400U); /* b +0x1000 from +0x00 */
    wr32_le(k + 0x04, 0U);
    wr64_le(k + 0x10, 0x00500000ULL); /* Smaller than aln_k + fd_sz -> must grow! */
    memcpy(k + 0x38, "ARM\x64", 4);
    rc = winsheng_patch_dualboot_inplace(
        work, cap, cur_bytes, 192ULL * 1024 * 1024,
        shim, sizeof(shim), fd1, fd_sz,
        &out_tot1, &out_ksz1, &was_upd1);
    assert(rc == WINSHENG_PATCH_OK && was_upd1 == 0);
    assert(ws_rd32(k + 0x04) == 0x140003FFU); /* b +0xFFC from +0x04 == exact same +0x1000 target! */
    assert(ws_rd64(k + 0x10) >= aln_k + fd_sz && (ws_rd64(k + 0x10) % (2ULL * 1024 * 1024)) == 0);

    /* 2e. Round-6 #7: Reject forward entry branches landing inside BootShim overlay or past raw_k */
    memset(work, 0, (size_t)cap);
    make_boot_hdr(work, raw_k, 0, 1584, 4);
    wr32_le(k + 0x00, 0x14000020U); /* target +0x80 < sizeof(shim)=400 -> must reject! */
    memcpy(k + 0x38, "ARM\x64", 4);
    rc = winsheng_patch_dualboot_inplace(
        work, cap, cur_bytes, 192ULL * 1024 * 1024,
        shim, sizeof(shim), fd1, fd_sz,
        &out_tot1, &out_ksz1, &was_upd1);
    assert(rc == WINSHENG_PATCH_ERR_BAD_ARM64);

    wr32_le(k + 0x00, 0xFA405A4DU);
    wr32_le(k + 0x04, 0x1400001FU); /* target +0x80 < sizeof(shim)=400 -> must reject! */
    rc = winsheng_patch_dualboot_inplace(
        work, cap, cur_bytes, 192ULL * 1024 * 1024,
        shim, sizeof(shim), fd1, fd_sz,
        &out_tot1, &out_ksz1, &was_upd1);
    assert(rc == WINSHENG_PATCH_ERR_BAD_ARM64);

    wr32_le(k + 0x04, 0x14FFFFFFU); /* target > raw_k -> must reject! */
    rc = winsheng_patch_dualboot_inplace(
        work, cap, cur_bytes, 192ULL * 1024 * 1024,
        shim, sizeof(shim), fd1, fd_sz,
        &out_tot1, &out_ksz1, &was_upd1);
    assert(rc == WINSHENG_PATCH_ERR_BAD_ARM64);

    /* 3. Unified planner truth table (--dualboot and --auto) */
    uint64_t a_act = 0x007F000000000000ULL, b_in = 0x003A000000000000ULL;
    uint64_t a_in  = 0x003A000000000000ULL, b_act = 0x007F000000000000ULL;
    WinShengUpdatePlan p;

    /* --dualboot on stock HyperOS active A -> patches A */
    p = winsheng_plan_update(WINSHENG_BOOT_HYPEROS, WINSHENG_BOOT_HYPEROS, a_act, b_in, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_DUALBOOT && p.target_slot == WINSHENG_SLOT_A);
    /* --dualboot on stock HyperOS active B -> patches B */
    p = winsheng_plan_update(WINSHENG_BOOT_HYPEROS, WINSHENG_BOOT_HYPEROS, a_in, b_act, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_DUALBOOT && p.target_slot == WINSHENG_SLOT_B);
    /* --dualboot on existing Dualboot slot B -> updates B */
    p = winsheng_plan_update(WINSHENG_BOOT_HYPEROS, WINSHENG_BOOT_DUALBOOT, a_act, b_in, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_DUALBOOT && p.target_slot == WINSHENG_SLOT_B);
    /* --dualboot on legacy 2-slot (UEFI + HYPEROS): MUST MIGRATE_DUALBOOT regardless of active slot! */
    p = winsheng_plan_update(WINSHENG_BOOT_UEFI, WINSHENG_BOOT_HYPEROS, a_act, b_in, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_MIGRATE_DUALBOOT && p.target_slot == WINSHENG_SLOT_B);
    p = winsheng_plan_update(WINSHENG_BOOT_UEFI, WINSHENG_BOOT_HYPEROS, a_in, b_act, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_MIGRATE_DUALBOOT && p.target_slot == WINSHENG_SLOT_B);
    p = winsheng_plan_update(WINSHENG_BOOT_HYPEROS, WINSHENG_BOOT_UEFI, a_in, b_act, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_MIGRATE_DUALBOOT && p.target_slot == WINSHENG_SLOT_A);
    p = winsheng_plan_update(WINSHENG_BOOT_HYPEROS, WINSHENG_BOOT_UEFI, a_act, b_in, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_MIGRATE_DUALBOOT && p.target_slot == WINSHENG_SLOT_A);
    /* --dualboot when one slot is already DUALBOOT and other is still legacy UEFI -> STILL bridge legacy UEFI! */
    p = winsheng_plan_update(WINSHENG_BOOT_UEFI, WINSHENG_BOOT_DUALBOOT, a_act, b_in, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_MIGRATE_DUALBOOT && p.target_slot == WINSHENG_SLOT_B);
    p = winsheng_plan_update(WINSHENG_BOOT_UEFI, WINSHENG_BOOT_DUALBOOT, a_in, b_act, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_MIGRATE_DUALBOOT && p.target_slot == WINSHENG_SLOT_B);
    p = winsheng_plan_update(WINSHENG_BOOT_DUALBOOT, WINSHENG_BOOT_UEFI, a_act, b_in, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_MIGRATE_DUALBOOT && p.target_slot == WINSHENG_SLOT_A);
    p = winsheng_plan_update(WINSHENG_BOOT_DUALBOOT, WINSHENG_BOOT_UEFI, a_in, b_act, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_MIGRATE_DUALBOOT && p.target_slot == WINSHENG_SLOT_A);
    /* --dualboot when neither slot holds HyperOS/Dualboot -> safely SKIPS */
    p = winsheng_plan_update(WINSHENG_BOOT_UEFI, WINSHENG_BOOT_UEFI, a_act, b_in, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_SKIP);

    /* --auto on single-slot Dualboot -> updates Dualboot in-place */
    p = winsheng_plan_update(WINSHENG_BOOT_DUALBOOT, WINSHENG_BOOT_HYPEROS, a_act, b_in, 0, 1, 0);
    assert(p.action == WINSHENG_ACTION_DUALBOOT && p.target_slot == WINSHENG_SLOT_A);
    /* --auto on legacy dual-slot UEFI -> updates legacy UEFI in-place */
    p = winsheng_plan_update(WINSHENG_BOOT_UEFI, WINSHENG_BOOT_HYPEROS, a_act, b_in, 0, 1, 0);
    assert(p.action == WINSHENG_ACTION_UEFI_RAW && p.target_slot == WINSHENG_SLOT_A);
    /* --auto when neither slot has UEFI/Dualboot (temp-boot user) -> safely SKIPS */
    p = winsheng_plan_update(WINSHENG_BOOT_HYPEROS, WINSHENG_BOOT_HYPEROS, a_act, b_in, 0, 1, 0);
    assert(p.action == WINSHENG_ACTION_SKIP);

    free(work);
    free(fd1);
    free(fd2);
    printf("[PASS] test_dualboot_patching_and_planning (HyperOS 3 stock->v1->v2, code0/code1, lz4/zstd reject, slot-agnostic planner)\n");
}

static size_t make_gzip_stored(const uint8_t *src, size_t src_len, uint8_t *dst) {
    /* RFC 1952 header (10 bytes, no flags) + RFC 1951 stored blocks (BTYPE=0) + CRC32 + ISIZE */
    size_t pos = 0;
    dst[pos++] = 0x1FU; dst[pos++] = 0x8BU; dst[pos++] = 0x08U; dst[pos++] = 0x00U;
    dst[pos++] = 0x00U; dst[pos++] = 0x00U; dst[pos++] = 0x00U; dst[pos++] = 0x00U;
    dst[pos++] = 0x00U; dst[pos++] = 0xFFU;
    size_t off = 0;
    while (off < src_len || src_len == 0) {
        size_t chunk = src_len - off;
        if (chunk > 65535U) chunk = 65535U;
        uint8_t bfinal = (off + chunk >= src_len) ? 1U : 0U;
        dst[pos++] = bfinal; /* BFINAL | (BTYPE=0 << 1) */
        uint16_t len16 = (uint16_t)chunk;
        uint16_t nlen16 = (uint16_t)(~len16);
        dst[pos++] = (uint8_t)(len16 & 0xFFU);
        dst[pos++] = (uint8_t)(len16 >> 8);
        dst[pos++] = (uint8_t)(nlen16 & 0xFFU);
        dst[pos++] = (uint8_t)(nlen16 >> 8);
        if (chunk > 0) {
            memcpy(dst + pos, src + off, chunk);
            pos += chunk;
            off += chunk;
        }
        if (bfinal) break;
    }
    uint32_t crc = ws_crc32_ieee(src, src_len);
    wr32_le(dst + pos, crc); pos += 4;
    wr32_le(dst + pos, (uint32_t)(src_len & 0xFFFFFFFFU)); pos += 4;
    return pos;
}

static void test_ws_gunzip_and_hyperos4_patch(void) {
    /* 1. Fixed Huffman (BTYPE=1) gzip vector */
    static const uint8_t gz_fixed[71] = {
        0x1F, 0x8B, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xF3, 0xA8, 0x2C, 0x48, 0x2D, 0xF2,
        0x0F, 0xD6, 0x35, 0xD1, 0x75, 0xCB, 0xAC, 0x48, 0x4D, 0xD1, 0xF5, 0x28, 0x4D, 0x4B, 0xCB, 0x4D,
        0xCC, 0xD3, 0x0D, 0x49, 0x2D, 0x2E, 0xD1, 0x0D, 0x48, 0xAC, 0xCC, 0xC9, 0x4F, 0x4C, 0xD1, 0x35,
        0x30, 0x34, 0x32, 0x36, 0x31, 0x35, 0x33, 0xB7, 0xB0, 0x54, 0xF4, 0x20, 0x51, 0x3D, 0x00, 0x76,
        0xB4, 0xD0, 0x12, 0x60, 0x00, 0x00, 0x00
    };
    const char *exp_fixed =
        "HyperOS-4-Fixed-Huffman-Test-Payload-0123456789!"
        "HyperOS-4-Fixed-Huffman-Test-Payload-0123456789!";
    uint8_t out_small[4096];
    uint64_t out_len = 0;
    assert(ws_gunzip(gz_fixed, sizeof(gz_fixed), out_small, sizeof(out_small), &out_len) == 0);
    assert(out_len == strlen(exp_fixed));
    assert(memcmp(out_small, exp_fixed, (size_t)out_len) == 0);

    /* 2. Dynamic Huffman (BTYPE=2) + FNAME("Image") gzip vector -> 3000 bytes */
    static const uint8_t gz_dyn[228] = {
        0x1F, 0x8B, 0x08, 0x08, 0x00, 0x00, 0x00, 0x00, 0x02, 0xFF, 0x49, 0x6D, 0x61, 0x67, 0x65, 0x00,
        0xED, 0xD0, 0xC7, 0x15, 0x82, 0x00, 0x14, 0x44, 0x51, 0x0C, 0x04, 0x15, 0x50, 0x30, 0x12, 0xCD,
        0x39, 0xE7, 0xAC, 0x87, 0x02, 0xDC, 0x58, 0x83, 0xFD, 0xD7, 0xA0, 0x33, 0x0D, 0xD8, 0xC0, 0xDF,
        0xBC, 0xF5, 0x3D, 0x2F, 0x79, 0xBF, 0x3E, 0x6A, 0x21, 0xF9, 0xD5, 0x35, 0xD0, 0xA6, 0x8A, 0xCE,
        0xD2, 0xE8, 0xB9, 0x89, 0x6A, 0x21, 0x5A, 0xF6, 0xD0, 0x56, 0x0D, 0x9D, 0x97, 0xD1, 0x4B, 0x09,
        0xD5, 0x2D, 0xB4, 0x92, 0x47, 0xDB, 0x3A, 0xBA, 0xC8, 0xA2, 0xD7, 0x14, 0x6A, 0xC4, 0x68, 0x35,
        0x40, 0x3B, 0x0D, 0x74, 0x59, 0x45, 0x6F, 0x2E, 0x9A, 0x2B, 0xA2, 0x35, 0x13, 0xED, 0xE6, 0xD0,
        0x95, 0x86, 0xDE, 0x33, 0x68, 0x5E, 0x41, 0xEB, 0x11, 0xDA, 0xF3, 0xD1, 0x75, 0x1D, 0x7D, 0x54,
        0xD0, 0x82, 0x83, 0x36, 0x6C, 0xB4, 0x4F, 0xFF, 0x86, 0xFE, 0x27, 0xFD, 0x26, 0xFD, 0x1E, 0xFD,
        0x03, 0xFA, 0xB7, 0xF4, 0x2B, 0xF4, 0x5B, 0xF4, 0xFB, 0xF4, 0x0F, 0xE9, 0xDF, 0xD1, 0x9F, 0xA2,
        0xDF, 0xA6, 0x3F, 0xA0, 0x7F, 0x44, 0xFF, 0x9E, 0xFE, 0x34, 0xFD, 0x45, 0xFA, 0x43, 0xFA, 0xC7,
        0xF4, 0x1F, 0xE8, 0xCF, 0xD0, 0x5F, 0xA2, 0x3F, 0xA2, 0x7F, 0x42, 0xFF, 0x91, 0xFE, 0x2C, 0xFD,
        0x0E, 0xFD, 0x31, 0xFD, 0x53, 0xFA, 0x4F, 0xF4, 0xCB, 0x7F, 0xF9, 0x2F, 0xFF, 0xE5, 0xBF, 0xFC,
        0x97, 0xFF, 0xF2, 0x5F, 0xFE, 0xCB, 0x7F, 0xF9, 0xFF, 0xEF, 0xFF, 0x17, 0x16, 0xDF, 0xFB, 0x14,
        0xB8, 0x0B, 0x00, 0x00
    };
    uint8_t exp_dyn[3000];
    for (int i = 0; i < 500; i++) {
        memcpy(exp_dyn + i * 6, "ARMd", 4);
        exp_dyn[i * 6 + 4] = (uint8_t)((i * 13 + 5) & 0x3F);
        exp_dyn[i * 6 + 5] = (uint8_t)((i * 29 + 11) & 0x1F);
    }
    assert(ws_gunzip(gz_dyn, sizeof(gz_dyn), out_small, sizeof(out_small), &out_len) == 0);
    assert(out_len == sizeof(exp_dyn));
    assert(memcmp(out_small, exp_dyn, sizeof(exp_dyn)) == 0);

    /* 3. Output overflow (-2) and corrupt CRC32 (-1) rejection */
    assert(ws_gunzip(gz_dyn, sizeof(gz_dyn), out_small, 1000, &out_len) == -2);
    uint8_t bad_gz[sizeof(gz_dyn)];
    memcpy(bad_gz, gz_dyn, sizeof(gz_dyn));
    bad_gz[sizeof(bad_gz) - 6] ^= 0xFFU; /* corrupt CRC32 */
    assert(ws_gunzip(bad_gz, sizeof(bad_gz), out_small, sizeof(out_small), &out_len) == -1);

    /* 4. Full HyperOS 4.0.2.0 (Android 17) end-to-end: gzip-compressed 5 MiB ARM64 kernel + 256 KiB ramdisk */
    uint8_t shim[400];
    memset(shim, 0, sizeof(shim));
    wr32_le(shim + 0x00, 0x1400001AU);
    wr32_le(shim + 0x04, 0x14800000U);
    wr64_le(shim + 0x10, 0x0BADFACEULL);
    wr64_le(shim + 0x18, 0x0AULL);
    wr64_le(shim + 0x20, 0xA7100000ULL);
    wr64_le(shim + 0x28, 0x00300000ULL);
    wr64_le(shim + 0x30, 0xDEADBEEFULL);
    memcpy(shim + 0x38, "ARM\x64", 4);
    memcpy(shim + 0x40, "EDK2-MSM", 8);
    memcpy(shim + 0x60, "SHKYDB01", 8);

    uint32_t raw_k = 5U * 1024U * 1024U + 333U;
    uint32_t rsz   = 256U * 1024U + 77U;
    uint32_t fd_sz = 0x00300000U;
    uint64_t aln_raw_k = ws_align_up_u64(raw_k, WINSHENG_SECTOR_SIZE);
    uint64_t aln_rsz   = ws_align_up_u64(rsz, WINSHENG_SECTOR_SIZE);

    uint8_t *raw_kernel = (uint8_t *)calloc(1, raw_k);
    uint8_t *ramdisk    = (uint8_t *)malloc(rsz);
    uint8_t *gz_kernel  = (uint8_t *)malloc(raw_k + 65536U);
    uint8_t *fd1        = (uint8_t *)malloc(fd_sz);
    uint8_t *fd2        = (uint8_t *)malloc(fd_sz);
    assert(raw_kernel && ramdisk && gz_kernel && fd1 && fd2);

    wr32_le(raw_kernel + 0x00, 0xFA405A4DU);
    wr32_le(raw_kernel + 0x04, 0x14080000U); /* b +0x200000 (inside 5 MiB test kernel, past shim) */
    wr64_le(raw_kernel + 0x08, 0ULL);
    wr64_le(raw_kernel + 0x10, 0x2E00000ULL);
    wr64_le(raw_kernel + 0x18, 0x0AULL);
    memcpy(raw_kernel + 0x38, "ARM\x64", 4);
    wr32_le(raw_kernel + 0x3C, 0x40U);
    memcpy(raw_kernel + 0x40, "PE\0\0", 4);
    memcpy(raw_kernel + 0x2000, "HYPEROS4_KERNEL_BODY!", 21);
    memcpy(raw_kernel + raw_k - 21, "HYPEROS4_KERNEL_TAIL!", 21);

    for (uint32_t i = 0; i < rsz; i++) ramdisk[i] = (uint8_t)((i * 31U + 7U) & 0xFFU);
    memcpy(ramdisk, "HYPEROS4_RAMDISK_HEAD", 21);
    memcpy(ramdisk + rsz - 21, "HYPEROS4_RAMDISK_TAIL", 21);

    memset(fd1, 0xA5, fd_sz); memcpy(fd1, "FD_H4_V1", 8); memcpy(fd1 + 0x28, "_FVH", 4);
    memset(fd2, 0x5A, fd_sz); memcpy(fd2, "FD_H4_V2", 8); memcpy(fd2 + 0x28, "_FVH", 4);

    size_t gz_len = make_gzip_stored(raw_kernel, raw_k, gz_kernel);
    uint64_t aln_gz_k = ws_align_up_u64((uint64_t)gz_len, WINSHENG_SECTOR_SIZE);
    uint64_t cur_bytes = WINSHENG_SECTOR_SIZE + aln_gz_k + aln_rsz;
    uint64_t part_cap = 32ULL * 1024ULL * 1024ULL;
    uint64_t work_cap = part_cap + aln_gz_k;

    uint8_t *work = (uint8_t *)calloc(1, (size_t)work_cap);
    assert(work != NULL);
    make_boot_hdr(work, (uint32_t)gz_len, rsz, 1584, 4);
    memcpy(work + 44, "console=ttyMSM0", 16); /* v4 cmdline (+44) */
    wr32_le(work + 1580, 4096); /* stale AVB v4 sig_size (+1580) */
    memcpy(work + WINSHENG_SECTOR_SIZE, gz_kernel, gz_len);
    memcpy(work + WINSHENG_SECTOR_SIZE + aln_gz_k, ramdisk, rsz);

    assert(winsheng_classify_boot_slot(work, work + WINSHENG_SECTOR_SIZE, NULL, NULL) == WINSHENG_BOOT_HYPEROS);

    /* 4a. Stock HyperOS 4 (gzip + ramdisk) -> Dualboot v1 */
    uint64_t out_tot1 = 0;
    uint32_t out_ksz1 = 0;
    int was_upd1 = -1;
    int rc = winsheng_patch_dualboot_inplace(
        work, work_cap, cur_bytes, part_cap,
        shim, sizeof(shim), fd1, fd_sz,
        &out_tot1, &out_ksz1, &was_upd1);
    assert(rc == WINSHENG_PATCH_OK && was_upd1 == 0);
    assert(out_ksz1 == (uint32_t)(aln_raw_k + fd_sz));
    assert(out_tot1 == WINSHENG_SECTOR_SIZE + aln_raw_k + fd_sz + aln_rsz);
    assert(ws_rd32(work + 8) == out_ksz1);
    assert(ws_rd32(work + 12) == rsz);  /* ramdisk_size preserved! */
    assert(memcmp(work + 44, "console=ttyMSM0", 16) == 0); /* cmdline preserved! */
    assert(ws_rd32(work + 1580) == 0U); /* v4 sig_size (+1580) cleared! */
    uint8_t *k = work + WINSHENG_SECTOR_SIZE;
    assert(winsheng_classify_boot_slot(work, k, NULL, NULL) == WINSHENG_BOOT_DUALBOOT);
    assert(ws_rd32(k + 0x04) == 0x14080000U);
    assert(memcmp(k + 0x2000, "HYPEROS4_KERNEL_BODY!", 21) == 0);
    assert(memcmp(k + raw_k - 21, "HYPEROS4_KERNEL_TAIL!", 21) == 0);
    assert(memcmp(k + aln_raw_k, "FD_H4_V1", 8) == 0);
    uint8_t *rd_out1 = work + WINSHENG_SECTOR_SIZE + aln_raw_k + fd_sz;
    assert(memcmp(rd_out1, ramdisk, rsz) == 0);

    /* 4b. Lossless re-update: Dualboot v1 (with ramdisk) -> Dualboot v2 (with ramdisk) */
    uint64_t out_tot2 = 0;
    uint32_t out_ksz2 = 0;
    int was_upd2 = -1;
    rc = winsheng_patch_dualboot_inplace(
        work, work_cap, out_tot1, part_cap,
        shim, sizeof(shim), fd2, fd_sz,
        &out_tot2, &out_ksz2, &was_upd2);
    assert(rc == WINSHENG_PATCH_OK && was_upd2 == 1);
    assert(out_tot2 == out_tot1 && out_ksz2 == out_ksz1);
    assert(ws_rd32(work + 12) == rsz);
    assert(memcmp(k + raw_k - 21, "HYPEROS4_KERNEL_TAIL!", 21) == 0);
    assert(memcmp(k + aln_raw_k, "FD_H4_V2", 8) == 0);
    assert(memcmp(work + WINSHENG_SECTOR_SIZE + aln_raw_k + fd_sz, ramdisk, rsz) == 0);

    free(work);
    free(raw_kernel);
    free(ramdisk);
    free(gz_kernel);
    free(fd1);
    free(fd2);
    printf("[PASS] test_ws_gunzip_and_hyperos4_patch (BTYPE=0/1/2, FNAME, CRC32 reject, HyperOS 4 gzip+ramdisk stock->v1->v2)\n");
}

int main(void) {
    test_header_classification();
    test_slot_selection_matrix();
    test_gpt_parsing_and_pelba_drift();
    test_real_uefi_images();
    test_dualboot_patching_and_planning();
    test_ws_gunzip_and_hyperos4_patch();
    printf("ALL 6 WinShengUefiFlash HOST SUITES PASSED!\n");
    return 0;
}
