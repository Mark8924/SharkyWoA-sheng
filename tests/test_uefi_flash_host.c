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

    /* Entry 0: boot_a */
    wr64_le(entries + 0 * 128 + 32, 81542ULL);
    wr64_le(entries + 0 * 128 + 40, 130693ULL);
    wr64_le(entries + 0 * 128 + 48, 0x007F000000000000ULL);
    write_utf16(entries + 0 * 128 + 56, "boot_a");

    /* Entry 1: boot_b */
    wr64_le(entries + 1 * 128 + 32, 292115ULL);
    wr64_le(entries + 1 * 128 + 40, 341266ULL);
    wr64_le(entries + 1 * 128 + 48, 0x003A000000000000ULL);
    write_utf16(entries + 1 * 128 + 56, "boot_b");

    uint32_t npe = 96;
    uint32_t pecrc = ws_crc32_ieee(entries, npe * 128);
    uint8_t *hdr = buf6 + WINSHENG_SECTOR_SIZE;
    memcpy(hdr, "EFI PART", 8);
    wr32_le(hdr + 12, 92);
    wr64_le(hdr + 72, hdr_pelba);
    wr32_le(hdr + 80, npe);
    wr32_le(hdr + 84, 128);
    wr32_le(hdr + 88, pecrc);
}

static void test_header_classification(void) {
    uint8_t sec[WINSHENG_SECTOR_SIZE];
    uint32_t ksz = 0, ver = 0;

    /* Real UEFI-sheng.img parameters */
    make_boot_hdr(sec, 785062, 0, 1584, 4);
    assert(winsheng_is_uefi_boot_hdr(sec, &ksz, &ver) == 1);
    assert(ksz == 785062 && ver == 4);
    assert(winsheng_is_android_boot_hdr(sec, NULL) == 0);

    /* Real HyperOS boot_b parameters (47.5 MiB kernel) */
    make_boot_hdr(sec, 47577600, 0, 1584, 4);
    assert(winsheng_is_uefi_boot_hdr(sec, NULL, NULL) == 0);
    assert(winsheng_is_android_boot_hdr(sec, &ksz) == 1);
    assert(ksz == 47577600);

    /* Ramdisk non-zero -> NOT UEFI */
    make_boot_hdr(sec, 785062, 4096, 1584, 4);
    assert(winsheng_is_uefi_boot_hdr(sec, NULL, NULL) == 0);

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
    printf("[PASS] test_gpt_parsing_and_pelba_drift\n");
}

static void test_real_uefi_images(void) {
    const char *paths[2] = {
        "dist/UEFI-sheng.img",
        "dist/UEFI-sheng-12gb.img"
    };
    for (int i = 0; i < 2; i++) {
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
    memset(fd2, 0x5A, fd_sz);
    memcpy(fd2, "FD_V2_MARKER", 12);

    make_boot_hdr(work, raw_k, 0, 1584, 4);
    wr32_le(work + 44, 4096); /* Simulate AVB signature_size that must be cleared */
    uint8_t *k = work + WINSHENG_SECTOR_SIZE;
    wr32_le(k + 0x00, 0xFA405A4DU);
    wr32_le(k + 0x04, 0x14A1FFFFU);
    wr64_le(k + 0x08, 0ULL);
    wr64_le(k + 0x10, 0x2E00000ULL);
    wr64_le(k + 0x18, 0x0AULL);
    memcpy(k + 0x38, "ARM\x64", 4);
    wr32_le(k + 0x3C, 0x40U);
    memcpy(k + 0x40, "PE\0\0", 4);
    memcpy(k + 0x1000, "HYPEROS_BODY_OK!", 16);
    memcpy(k + raw_k - 16, "HYPEROS_TAIL_OK!", 16);

    assert(winsheng_classify_boot_slot(work, k, NULL, NULL) == WINSHENG_BOOT_HYPEROS);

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
    assert(ws_rd32(work + 44) == 0U); /* stale sig_sz cleared */
    assert(winsheng_classify_boot_slot(work, k, NULL, NULL) == WINSHENG_BOOT_DUALBOOT);
    assert(ws_rd32(k + 0x04) == 0x14A1FFFFU);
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
    assert(ws_rd32(k + 0x04) == 0x14A1FFFFU);
    assert(ws_rd64(k + 0x30) == aln_k);
    assert(ws_rd64(k + 0x48) == 0x2E00000ULL);
    assert(memcmp(k + raw_k - 16, "HYPEROS_TAIL_OK!", 16) == 0);
    assert(memcmp(k + aln_k, "FD_V2_MARKER", 12) == 0);

    /* 2c. Compressed kernel rejection (gzip magic 1F 8B) */
    k[0] = 0x1FU; k[1] = 0x8BU;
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
    /* --dualboot when active slot is legacy UEFI-only & inactive is stock HyperOS -> MIGRATE_DUALBOOT on inactive! */
    p = winsheng_plan_update(WINSHENG_BOOT_UEFI, WINSHENG_BOOT_HYPEROS, a_act, b_in, 1, 0, 0);
    assert(p.action == WINSHENG_ACTION_MIGRATE_DUALBOOT && p.target_slot == WINSHENG_SLOT_B);
    p = winsheng_plan_update(WINSHENG_BOOT_HYPEROS, WINSHENG_BOOT_UEFI, a_in, b_act, 1, 0, 0);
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
    printf("[PASS] test_dualboot_patching_and_planning (stock->v1->v2, code0/code1, gzip reject, planner)\n");
}

int main(void) {
    test_header_classification();
    test_slot_selection_matrix();
    test_gpt_parsing_and_pelba_drift();
    test_real_uefi_images();
    test_dualboot_patching_and_planning();
    printf("ALL 5 WinShengUefiFlash HOST SUITES PASSED!\n");
    return 0;
}
