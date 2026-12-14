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

#define WINSHENG_DUALBOOT_MIN_SHIM_SIZE     112U
#define WINSHENG_DUALBOOT_MAX_SHIM_SIZE     512U
#define WINSHENG_DUALBOOT_MIN_FD_SIZE       (64U * 1024U)
#define WINSHENG_DUALBOOT_MAX_FD_SIZE       (16U * 1024U * 1024U)
#define WINSHENG_DUALBOOT_MAX_BOOT_SIZE     (192U * 1024U * 1024U)
#define WINSHENG_DUALBOOT_MAX_KERNEL_UNCOMP (128U * 1024U * 1024U)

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

static inline void ws_memmove(uint8_t *dst, const uint8_t *src, uint64_t n) {
    if (dst == src || n == 0ULL) return;
    if (dst < src) {
        for (uint64_t i = 0; i < n; i++) dst[i] = src[i];
    } else {
        for (uint64_t i = n; i > 0; i--) dst[i - 1] = src[i - 1];
    }
}

static inline void ws_memset(uint8_t *dst, uint8_t v, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) dst[i] = v;
}

/* ============================================================================
 * Minimal Zero-Dependency RFC 1952 (GZIP) + RFC 1951 (DEFLATE) Decompressor
 * Keeps stack frames < 2 KiB for /NODEFAULTLIB ARM64 WinPE safety (no __chkstk).
 * ========================================================================== */
#define WS_INF_MAXBITS   15
#define WS_INF_MAXLCODES 286
#define WS_INF_MAXDCODES 30
#define WS_INF_MAXCODES  (WS_INF_MAXLCODES + WS_INF_MAXDCODES)
#define WS_INF_FIXLCODES 288

typedef struct {
    const uint8_t *in;
    uint64_t       in_len;
    uint64_t       in_pos;
    uint8_t       *out;
    uint64_t       out_cap;
    uint64_t       out_pos;
    uint32_t       bitbuf;
    int            bitcnt;
} WsInfStream;

typedef struct {
    int16_t count[WS_INF_MAXBITS + 1];
    int16_t symbol[WS_INF_FIXLCODES];
} WsInfHuff;

typedef struct {
    WsInfHuff lencode;
    WsInfHuff distcode;
    int16_t   lengths[WS_INF_MAXCODES];
} WsInfTables;

static inline int ws_inf_bits(WsInfStream *s, int need) {
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->in_pos >= s->in_len) return -1;
        val |= ((uint32_t)s->in[s->in_pos++]) << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need;
    s->bitcnt -= need;
    return (int)(val & ((1U << need) - 1U));
}

static inline int ws_inf_construct(WsInfHuff *h, const int16_t *length, int n) {
    int offs[WS_INF_MAXBITS + 1];
    for (int len = 0; len <= WS_INF_MAXBITS; len++) h->count[len] = 0;
    for (int sym = 0; sym < n; sym++) {
        if (length[sym] < 0 || length[sym] > WS_INF_MAXBITS) return -1;
        h->count[length[sym]]++;
    }
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len <= WS_INF_MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return left;
    }
    offs[1] = 0;
    for (int len = 1; len < WS_INF_MAXBITS; len++) {
        offs[len + 1] = offs[len] + h->count[len];
    }
    for (int sym = 0; sym < n; sym++) {
        if (length[sym] != 0) {
            h->symbol[offs[length[sym]]++] = (int16_t)sym;
        }
    }
    return left;
}

static inline int ws_inf_decode(WsInfStream *s, const WsInfHuff *h) {
    int code = 0, first = 0, index = 0;
    uint32_t bitbuf = s->bitbuf;
    int bitcnt = s->bitcnt;
    for (int len = 1; len <= WS_INF_MAXBITS; len++) {
        if (bitcnt == 0) {
            if (s->in_pos >= s->in_len) return -1;
            bitbuf = s->in[s->in_pos++];
            bitcnt = 8;
        }
        code |= (int)(bitbuf & 1U);
        bitbuf >>= 1;
        bitcnt--;
        int cnt = h->count[len];
        if (code - cnt < first) {
            s->bitbuf = bitbuf;
            s->bitcnt = bitcnt;
            return h->symbol[index + (code - first)];
        }
        index += cnt;
        first += cnt;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static inline int ws_inf_codes(WsInfStream *s, const WsInfHuff *lencode, const WsInfHuff *distcode) {
    static const int16_t kLens[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const int16_t kLext[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const int16_t kDists[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
        8193, 12289, 16385, 24577
    };
    static const int16_t kDext[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };
    for (;;) {
        int sym = ws_inf_decode(s, lencode);
        if (sym < 0) return -1;
        if (sym < 256) {
            if (s->out_pos >= s->out_cap) return -2;
            s->out[s->out_pos++] = (uint8_t)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            int ex = kLext[sym] ? ws_inf_bits(s, kLext[sym]) : 0;
            if (ex < 0) return -1;
            uint64_t len = (uint64_t)(kLens[sym] + ex);
            int dsym = ws_inf_decode(s, distcode);
            if (dsym < 0 || dsym >= 30) return -1;
            int dex = kDext[dsym] ? ws_inf_bits(s, kDext[dsym]) : 0;
            if (dex < 0) return -1;
            uint64_t dist = (uint64_t)(kDists[dsym] + dex);
            if (dist == 0ULL || dist > s->out_pos) return -1;
            if (s->out_pos + len > s->out_cap) return -2;
            uint8_t *dst = s->out + s->out_pos;
            const uint8_t *src = dst - dist;
            for (uint64_t i = 0; i < len; i++) dst[i] = src[i];
            s->out_pos += len;
        }
    }
}

static inline int ws_inf_stored(WsInfStream *s) {
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->in_pos + 4ULL > s->in_len) return -1;
    uint16_t len  = (uint16_t)(s->in[s->in_pos] | ((uint16_t)s->in[s->in_pos + 1] << 8));
    uint16_t nlen = (uint16_t)(s->in[s->in_pos + 2] | ((uint16_t)s->in[s->in_pos + 3] << 8));
    s->in_pos += 4ULL;
    if ((uint16_t)(len ^ 0xFFFFU) != nlen) return -1;
    if (s->in_pos + len > s->in_len) return -1;
    if (s->out_pos + len > s->out_cap) return -2;
    ws_memcpy(s->out + s->out_pos, s->in + s->in_pos, len);
    s->in_pos += len;
    s->out_pos += len;
    return 0;
}

static inline int ws_inf_fixed(WsInfStream *s, WsInfTables *t) {
    int i = 0;
    for (; i < 144; i++) t->lengths[i] = 8;
    for (; i < 256; i++) t->lengths[i] = 9;
    for (; i < 280; i++) t->lengths[i] = 7;
    for (; i < WS_INF_FIXLCODES; i++) t->lengths[i] = 8;
    if (ws_inf_construct(&t->lencode, t->lengths, WS_INF_FIXLCODES) != 0) return -1;
    for (i = 0; i < WS_INF_MAXDCODES; i++) t->lengths[i] = 5;
    if (ws_inf_construct(&t->distcode, t->lengths, WS_INF_MAXDCODES) < 0) return -1;
    return ws_inf_codes(s, &t->lencode, &t->distcode);
}

static inline int ws_inf_dynamic(WsInfStream *s, WsInfTables *t) {
    static const int16_t kOrder[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    int nlen = ws_inf_bits(s, 5);
    int ndist = ws_inf_bits(s, 5);
    int ncode = ws_inf_bits(s, 4);
    if (nlen < 0 || ndist < 0 || ncode < 0) return -1;
    nlen += 257;
    ndist += 1;
    ncode += 4;
    if (nlen > WS_INF_MAXLCODES || ndist > WS_INF_MAXDCODES) return -1;
    for (int i = 0; i < ncode; i++) {
        int v = ws_inf_bits(s, 3);
        if (v < 0) return -1;
        t->lengths[kOrder[i]] = (int16_t)v;
    }
    for (int i = ncode; i < 19; i++) t->lengths[kOrder[i]] = 0;
    if (ws_inf_construct(&t->lencode, t->lengths, 19) != 0) return -1;

    int idx = 0;
    while (idx < nlen + ndist) {
        int sym = ws_inf_decode(s, &t->lencode);
        if (sym < 0) return -1;
        if (sym < 16) {
            t->lengths[idx++] = (int16_t)sym;
        } else {
            int16_t rep_val = 0;
            int rep_len = 0;
            if (sym == 16) {
                if (idx == 0) return -1;
                rep_val = t->lengths[idx - 1];
                int ex = ws_inf_bits(s, 2);
                if (ex < 0) return -1;
                rep_len = 3 + ex;
            } else if (sym == 17) {
                int ex = ws_inf_bits(s, 3);
                if (ex < 0) return -1;
                rep_len = 3 + ex;
            } else {
                int ex = ws_inf_bits(s, 7);
                if (ex < 0) return -1;
                rep_len = 11 + ex;
            }
            if (idx + rep_len > nlen + ndist) return -1;
            while (rep_len--) t->lengths[idx++] = rep_val;
        }
    }
    if (t->lengths[256] == 0) return -1;
    int err = ws_inf_construct(&t->lencode, t->lengths, nlen);
    if (err < 0 || (err > 0 && nlen - t->lencode.count[0] != 1)) return -1;
    err = ws_inf_construct(&t->distcode, t->lengths + nlen, ndist);
    if (err < 0 || (err > 0 && ndist - t->distcode.count[0] != 1)) return -1;
    return ws_inf_codes(s, &t->lencode, &t->distcode);
}

/*
 * Decompress an RFC 1952 gzip stream in `in[0..in_len)` into `out[0..out_cap)`.
 * Returns 0 on success (with CRC32 + ISIZE verified), -2 if out_cap too small, -1 on corrupt stream.
 */
static inline int ws_gunzip(
    const uint8_t *in,
    uint64_t       in_len,
    uint8_t       *out,
    uint64_t       out_cap,
    uint64_t      *out_len
) {
    if (!in || !out || !out_len || in_len < 18ULL) return -1;
    if (in[0] != 0x1FU || in[1] != 0x8BU || in[2] != 0x08U) return -1;
    uint8_t flg = in[3];
    if ((flg & 0xE0U) != 0U) return -1;
    uint64_t pos = 10ULL;
    if (flg & 0x04U) { /* FEXTRA */
        if (pos + 2ULL > in_len) return -1;
        uint16_t xlen = (uint16_t)(in[pos] | ((uint16_t)in[pos + 1] << 8));
        pos += 2ULL + xlen;
        if (pos > in_len) return -1;
    }
    if (flg & 0x08U) { /* FNAME */
        while (pos < in_len && in[pos] != 0U) pos++;
        if (pos >= in_len) return -1;
        pos++;
    }
    if (flg & 0x10U) { /* FCOMMENT */
        while (pos < in_len && in[pos] != 0U) pos++;
        if (pos >= in_len) return -1;
        pos++;
    }
    if (flg & 0x02U) { /* FHCRC */
        if (pos + 2ULL > in_len) return -1;
        pos += 2ULL;
    }
    if (pos + 8ULL > in_len) return -1;

    WsInfStream st;
    st.in      = in;
    st.in_len  = in_len - 8ULL; /* reserve 8-byte trailer */
    st.in_pos  = pos;
    st.out     = out;
    st.out_cap = out_cap;
    st.out_pos = 0ULL;
    st.bitbuf  = 0U;
    st.bitcnt  = 0;

    WsInfTables tbl;
    int last = 0;
    do {
        last = ws_inf_bits(&st, 1);
        int type = ws_inf_bits(&st, 2);
        if (last < 0 || type < 0) return -1;
        int rc = -1;
        if (type == 0) rc = ws_inf_stored(&st);
        else if (type == 1) rc = ws_inf_fixed(&st, &tbl);
        else if (type == 2) rc = ws_inf_dynamic(&st, &tbl);
        else return -1;
        if (rc != 0) return rc;
    } while (!last);

    /* Align to next byte boundary and read 8-byte gzip trailer (CRC32 + ISIZE) */
    uint64_t tr_pos = st.in_pos;
    if (st.bitcnt >= 8) {
        tr_pos -= (uint64_t)(st.bitcnt / 8);
    }
    if (tr_pos + 8ULL > in_len) return -1;
    uint32_t expect_crc   = ws_rd32(in + tr_pos);
    uint32_t expect_isize = ws_rd32(in + tr_pos + 4ULL);
    if ((uint32_t)(st.out_pos & 0xFFFFFFFFULL) != expect_isize) return -1;

    /* Compute IEEE CRC32 in chunks (ws_crc32_ieee takes uint32_t len; out_pos <= 128 MiB) */
    uint32_t crc = 0xFFFFFFFFU;
    for (uint64_t i = 0; i < st.out_pos; i++) {
        crc ^= out[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    if (~crc != expect_crc) return -1;

    *out_len = st.out_pos;
    return 0;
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
    if (hdr_sz < 1584U || hdr_sz > WINSHENG_SECTOR_SIZE) return 0;
    if (ksz < WINSHENG_UEFI_MIN_KERNEL_SIZE || ksz >= WINSHENG_UEFI_MAX_KERNEL_SIZE) return 0;
    return 1;
}

static inline int winsheng_is_android_boot_hdr(const uint8_t *sec4k, uint32_t *out_ksz) {
    static const uint8_t kMagic[8] = {'A', 'N', 'D', 'R', 'O', 'I', 'D', '!'};
    uint32_t ksz = ws_rd32(sec4k + 8);
    uint32_t rsz = ws_rd32(sec4k + 12);
    if (out_ksz) *out_ksz = ksz;
    if (!ws_memeq(sec4k, kMagic, 8)) return 0;
    return (ksz >= WINSHENG_UEFI_MAX_KERNEL_SIZE || (rsz > 0U && ksz >= WINSHENG_UEFI_MIN_KERNEL_SIZE)) ? 1 : 0;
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
    if ((code0 & 0xFC000000U) != 0x14000000U || (code0 & 0x03FFFFFFU) == 0U) return 0;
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
    if (cur_bytes < 2ULL * WINSHENG_SECTOR_SIZE || cur_bytes > work_cap) {
        return WINSHENG_PATCH_ERR_BOOT_HDR;
    }
    if (!ws_memeq(work_buf, kMagic, 8)) {
        return WINSHENG_PATCH_ERR_BOOT_HDR;
    }
    uint32_t hdr_ver = ws_rd32(work_buf + 40U);
    uint32_t cur_ksz = ws_rd32(work_buf + 8U);
    uint32_t rsz     = ws_rd32(work_buf + 12U);
    uint32_t hdr_sz  = ws_rd32(work_buf + 20U);
    if (hdr_ver != 4U || hdr_sz < 1584U || hdr_sz > WINSHENG_SECTOR_SIZE) {
        return WINSHENG_PATCH_ERR_BOOT_HDR;
    }
    int is_gzip_hdr = (cur_ksz >= 18U &&
                       WINSHENG_SECTOR_SIZE + 2ULL <= cur_bytes &&
                       work_buf[WINSHENG_SECTOR_SIZE] == 0x1FU &&
                       work_buf[WINSHENG_SECTOR_SIZE + 1U] == 0x8BU);
    if (!is_gzip_hdr && cur_ksz < WINSHENG_UEFI_MAX_KERNEL_SIZE) {
        return WINSHENG_PATCH_ERR_BOOT_HDR;
    }
    uint64_t aln_cur_k = ws_align_up_u64((uint64_t)cur_ksz, WINSHENG_SECTOR_SIZE);
    uint64_t aln_rsz   = ws_align_up_u64((uint64_t)rsz, WINSHENG_SECTOR_SIZE);
    if (rsz == 0U) {
        if (WINSHENG_SECTOR_SIZE + (uint64_t)cur_ksz > cur_bytes) {
            return WINSHENG_PATCH_ERR_BOOT_HDR;
        }
    } else {
        if (WINSHENG_SECTOR_SIZE + aln_cur_k + (uint64_t)rsz > cur_bytes) {
            return WINSHENG_PATCH_ERR_BOOT_HDR;
        }
    }

    uint64_t shim_fd_base = 0, shim_fd_size = 0;
    if (!winsheng_validate_dualboot_shim(shim, shim_len, &shim_fd_base, &shim_fd_size)) {
        return WINSHENG_PATCH_ERR_BAD_SHIM;
    }
    if (fd_len < WINSHENG_DUALBOOT_MIN_FD_SIZE || fd_len > WINSHENG_DUALBOOT_MAX_FD_SIZE) {
        return WINSHENG_PATCH_ERR_BAD_FD;
    }
    /* Match verify_release_package.py: require EFI Firmware Volume Header signature "_FVH" at offset 0x28 */
    if (uefi_fd[0x28] != '_' || uefi_fd[0x29] != 'F' || uefi_fd[0x2A] != 'V' || uefi_fd[0x2B] != 'H') {
        return WINSHENG_PATCH_ERR_BAD_FD;
    }
    uint32_t aligned_fd = (uint32_t)ws_align_up_u64((uint64_t)fd_len, WINSHENG_SECTOR_SIZE);
    /* Shim _StackSize is updated to exact 4K-aligned fd_len so BootShim copies the full FD */

    /* If ramdisk is present (e.g. HyperOS 4.0.2.0 / Android 17), park it safely at the top
     * of work_buf so kernel decompression/patching never overwrites it, then re-append at end! */
    uint8_t *rd_saved = (uint8_t *)0;
    if (rsz > 0U) {
        if (WINSHENG_SECTOR_SIZE + aln_cur_k + aln_rsz > work_cap) {
            return WINSHENG_PATCH_ERR_NO_SPACE;
        }
        rd_saved = work_buf + work_cap - aln_rsz;
        ws_memmove(rd_saved, work_buf + WINSHENG_SECTOR_SIZE + aln_cur_k, (uint64_t)rsz);
        if (aln_rsz > (uint64_t)rsz) {
            ws_memset(rd_saved + rsz, 0, aln_rsz - (uint64_t)rsz);
        }
    }

    uint8_t *kbase = work_buf + WINSHENG_SECTOR_SIZE;
    /* Reject unsupported compression (lz4 02 21 4C 18, zstd 28 B5 2F FD) */
    if ((kbase[0] == 0x02U && kbase[1] == 0x21U && kbase[2] == 0x4CU && kbase[3] == 0x18U) ||
        (kbase[0] == 0x28U && kbase[1] == 0xB5U && kbase[2] == 0x2FU && kbase[3] == 0xFDU)) {
        return WINSHENG_PATCH_ERR_COMPRESSED;
    }

    /* Auto-decompress gzip-compressed ARM64 kernel (1F 8B 08, e.g. HyperOS 4.0.2.0 / Android 17) */
    if (kbase[0] == 0x1FU && kbase[1] == 0x8BU) {
        if (WINSHENG_SECTOR_SIZE + aln_cur_k + aln_rsz >= work_cap) {
            return WINSHENG_PATCH_ERR_NO_SPACE;
        }
        uint64_t avail_below_rd = work_cap - aln_rsz - WINSHENG_SECTOR_SIZE;
        if (aln_cur_k >= avail_below_rd) {
            return WINSHENG_PATCH_ERR_NO_SPACE;
        }
        uint8_t *comp_saved = work_buf + work_cap - aln_rsz - aln_cur_k;
        ws_memmove(comp_saved, kbase, (uint64_t)cur_ksz);
        uint64_t max_uncomp = (uint64_t)(comp_saved - kbase);
        if (max_uncomp > WINSHENG_DUALBOOT_MAX_KERNEL_UNCOMP) {
            max_uncomp = WINSHENG_DUALBOOT_MAX_KERNEL_UNCOMP;
        }
        uint64_t uncomp_len = 0ULL;
        int grc = ws_gunzip(comp_saved, (uint64_t)cur_ksz, kbase, max_uncomp, &uncomp_len);
        if (grc == -2) {
            return WINSHENG_PATCH_ERR_NO_SPACE;
        }
        if (grc != 0 || uncomp_len < WINSHENG_UEFI_MAX_KERNEL_SIZE ||
            uncomp_len > WINSHENG_DUALBOOT_MAX_KERNEL_UNCOMP) {
            return WINSHENG_PATCH_ERR_COMPRESSED;
        }
        cur_ksz = (uint32_t)uncomp_len;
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
    int      was_update        = 0;
    int      has_lossless_meta = 0;

    if (winsheng_is_dualboot_kernel_page(kbase, (void *)0)) {
        /* Lossless re-update of an already-patched single-slot Dualboot kernel */
        was_update     = 1;
        patched_branch = ws_rd32(khdr + 0x04U);
        text_offset    = ws_rd64(khdr + 0x08U);
        flags          = ws_rd64(khdr + 0x18U);
        aligned_orig_k = ws_rd64(khdr + 0x30U);
        uint32_t upd_imm26 = patched_branch & 0x03FFFFFFU;
        if ((patched_branch & 0xFC000000U) != 0x14000000U || upd_imm26 == 0U || (upd_imm26 & 0x02000000U) != 0U) {
            return WINSHENG_PATCH_ERR_BAD_ARM64;
        }
        if (aligned_orig_k < WINSHENG_UEFI_MAX_KERNEL_SIZE ||
            kstart + aligned_orig_k > (uint64_t)cur_ksz) {
            return WINSHENG_PATCH_ERR_BOOT_HDR;
        }
        uint64_t upd_target = 4ULL + (uint64_t)upd_imm26 * 4ULL;
        if (upd_target < (uint64_t)shim_len || upd_target + 4ULL > aligned_orig_k) {
            return WINSHENG_PATCH_ERR_BAD_ARM64;
        }
        if (ws_memeq(khdr + 0x60U, kExt, 8)) {
            has_lossless_meta = 1;
            orig_img_sz = ws_rd64(khdr + 0x48U);
            orig_c01    = ws_rd64(khdr + 0x50U);
            orig_raw_pe = ws_rd64(khdr + 0x58U);
        } else {
            has_lossless_meta = 0;
            orig_img_sz = ws_rd64(khdr + 0x10U);
            orig_c01    = 0ULL;
            orig_raw_pe = aligned_orig_k & 0xFFFFFFFFULL;
        }
    } else {
        /* First-time patch of a stock HyperOS ARM64 kernel */
        was_update = 0;
        has_lossless_meta = 1;
        uint32_t raw_k = cur_ksz - kstart;
        uint32_t code0 = ws_rd32(khdr + 0x00U);
        uint32_t code1 = ws_rd32(khdr + 0x04U);
        if ((code0 & 0xFC000000U) == 0x14000000U) {
            /* Standard ARM64 B <entry> at +0x00 -> shifts by +4 bytes to +0x04 -> imm26 - 1 */
            uint32_t imm26 = code0 & 0x03FFFFFFU;
            if (imm26 <= 1U || (imm26 & 0x02000000U) != 0U) return WINSHENG_PATCH_ERR_BAD_ARM64;
            uint64_t target_off = (uint64_t)imm26 * 4ULL;
            if (target_off < (uint64_t)shim_len || target_off + 4ULL > (uint64_t)raw_k) {
                return WINSHENG_PATCH_ERR_BAD_ARM64;
            }
            patched_branch = 0x14000000U | (imm26 - 1U);
        } else if ((code1 & 0xFC000000U) == 0x14000000U) {
            /* Real Xiaomi sheng stock kernel: MZ stub at +0x00, forward B <entry> at +0x04 */
            uint32_t imm26 = code1 & 0x03FFFFFFU;
            if (imm26 == 0U || (imm26 & 0x02000000U) != 0U) return WINSHENG_PATCH_ERR_BAD_ARM64;
            uint64_t target_off = 4ULL + (uint64_t)imm26 * 4ULL;
            if (target_off < (uint64_t)shim_len || target_off + 4ULL > (uint64_t)raw_k) {
                return WINSHENG_PATCH_ERR_BAD_ARM64;
            }
            patched_branch = code1;
        } else {
            return WINSHENG_PATCH_ERR_BAD_ARM64;
        }
        text_offset = ws_rd64(khdr + 0x08U);
        orig_img_sz = ws_rd64(khdr + 0x10U);
        flags       = ws_rd64(khdr + 0x18U);
        uint32_t orig_pe = ws_rd32(khdr + 0x3CU);
        orig_c01    = (uint64_t)code0 | ((uint64_t)code1 << 32);
        orig_raw_pe = (uint64_t)raw_k | ((uint64_t)orig_pe << 32);
        aligned_orig_k = ws_align_up_u64((uint64_t)raw_k, WINSHENG_SECTOR_SIZE);
    }

    uint64_t new_ksz_u64 = (uint64_t)kstart + aligned_orig_k + (uint64_t)aligned_fd;
    uint64_t aln_new_k   = ws_align_up_u64(new_ksz_u64, WINSHENG_SECTOR_SIZE);
    uint64_t total_bytes = WINSHENG_SECTOR_SIZE + aln_new_k + aln_rsz;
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
    if (!has_lossless_meta) {
        ws_memset(khdr + 0x60U, 0, 8U);
    }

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

    /* Zero any trailing padding up to 4K-aligned kernel end */
    if (aln_new_k > new_ksz_u64) {
        ws_memset(work_buf + WINSHENG_SECTOR_SIZE + new_ksz_u64, 0,
                  aln_new_k - new_ksz_u64);
    }

    /* Re-append preserved ramdisk right after 4K-aligned kernel+FD (HyperOS 4 / Android 17) */
    if (rsz > 0U && rd_saved != (uint8_t *)0) {
        ws_memmove(work_buf + WINSHENG_SECTOR_SIZE + aln_new_k, rd_saved, aln_rsz);
    }

    /* Update Android Boot Image v4 header kernel_size (+8), preserve cmdline (+44) & ramdisk_size (+12), clear signature_size (+1580) */
    ws_wr32(work_buf + 8U, (uint32_t)new_ksz_u64);
    if (hdr_sz >= 1584U) {
        ws_wr32(work_buf + 1580U, 0U);
    }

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
    uint32_t hcrc  = ws_rd32(hdr + 16);
    uint64_t fl_u  = ws_rd64(hdr + 40);
    uint64_t ll_u  = ws_rd64(hdr + 48);
    uint64_t pelba = ws_rd64(hdr + 72);
    uint32_t npe   = ws_rd32(hdr + 80);
    uint32_t pesz  = ws_rd32(hdr + 84);
    uint32_t pecrc = ws_rd32(hdr + 88);
    if (hsz != 92U || pesz != 128U || npe == 0U || npe > 128U || fl_u < 6ULL || fl_u > ll_u) return 0;
    /* Guard against 64-bit byte-offset multiplication overflow in callers (ll_u + 1) * 4096 */
    if (ll_u >= (UINT64_MAX / (uint64_t)WINSHENG_SECTOR_SIZE) - 1ULL) return 0;

    uint8_t htmp[92];
    for (uint32_t i = 0; i < 92U; i++) htmp[i] = hdr[i];
    htmp[16] = 0; htmp[17] = 0; htmp[18] = 0; htmp[19] = 0;
    if (ws_crc32_ieee(htmp, 92U) != hcrc) return 0;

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

    uint64_t entries_end_lba = use_lba + (arr_bytes + WINSHENG_SECTOR_SIZE - 1U) / WINSHENG_SECTOR_SIZE;
    if (fl_u < entries_end_lba) return 0;

    out->gpt_pelba_used = use_lba;
    const uint8_t *entries = gpt_buf + use_lba * WINSHENG_SECTOR_SIZE;
    int count_a = 0, count_b = 0;
    uint32_t idx_a = 0xFFFFFFFFU, idx_b = 0xFFFFFFFFU;
    for (uint32_t i = 0; i < npe; i++) {
        const uint8_t *e = entries + i * pesz;
        int type_nonzero = 0;
        for (int b = 0; b < 16; b++) {
            if (e[b] != 0) { type_nonzero = 1; break; }
        }
        if (!type_nonzero) continue;
        uint64_t flba = ws_rd64(e + 32);
        uint64_t llba = ws_rd64(e + 40);
        uint64_t attrs = ws_rd64(e + 48);
        /* Fail closed on ANY malformed allocated partition entry (never skip corrupt bounds or duplicates). */
        if (flba < fl_u || llba < flba || llba > ll_u) return 0;
        if (ws_utf16_eq_ascii(e + 56, "boot_a")) {
            count_a++;
            idx_a = i;
            out->slot_a.found = 1;
            out->slot_a.first_lba = flba;
            out->slot_a.last_lba = llba;
            out->slot_a.attrs = attrs;
        } else if (ws_utf16_eq_ascii(e + 56, "boot_b")) {
            count_b++;
            idx_b = i;
            out->slot_b.found = 1;
            out->slot_b.first_lba = flba;
            out->slot_b.last_lba = llba;
            out->slot_b.attrs = attrs;
        }
    }
    if (count_a != 1 || count_b != 1) return 0;
    /* boot_a and boot_b must be strictly disjoint from each other AND from EVERY other allocated partition! */
    for (uint32_t i = 0; i < npe; i++) {
        const uint8_t *e = entries + i * pesz;
        int type_nonzero = 0;
        for (int b = 0; b < 16; b++) {
            if (e[b] != 0) { type_nonzero = 1; break; }
        }
        if (!type_nonzero) continue;
        uint64_t flba = ws_rd64(e + 32);
        uint64_t llba = ws_rd64(e + 40);
        if (i != idx_a && !(llba < out->slot_a.first_lba || flba > out->slot_a.last_lba)) {
            return 0;
        }
        if (i != idx_b && !(llba < out->slot_b.first_lba || flba > out->slot_b.last_lba)) {
            return 0;
        }
    }
    return 1;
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
 *     - If one slot is HYPEROS/DUALBOOT and the other is legacy UEFI (regardless of active slot)
 *                                          -> MIGRATE_DUALBOOT: patch/update the HyperOS/DUALBOOT slot
 *                                             AND flash bridge UEFI to the legacy UEFI slot so next boot
 *                                             always lands on the Single-Slot Multi-OS Dualboot slot!
 *     - Else if either slot is DUALBOOT    -> update that DUALBOOT slot in-place (active if both).
 *     - Else if active slot is HYPEROS     -> patch active slot in-place (fresh single-slot install!).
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

    if (req_dualboot) {
        /* If one slot is already DUALBOOT and the other is legacy UEFI, update DUALBOOT AND
         * bridge the legacy UEFI slot regardless of which slot is currently active! */
        if (kind_a == WINSHENG_BOOT_DUALBOOT && kind_b == WINSHENG_BOOT_UEFI) {
            p.action = WINSHENG_ACTION_MIGRATE_DUALBOOT; p.target_slot = WINSHENG_SLOT_A; return p;
        }
        if (kind_b == WINSHENG_BOOT_DUALBOOT && kind_a == WINSHENG_BOOT_UEFI) {
            p.action = WINSHENG_ACTION_MIGRATE_DUALBOOT; p.target_slot = WINSHENG_SLOT_B; return p;
        }
        if (kind_a == WINSHENG_BOOT_DUALBOOT && kind_b != WINSHENG_BOOT_DUALBOOT) {
            p.action = WINSHENG_ACTION_DUALBOOT; p.target_slot = WINSHENG_SLOT_A; return p;
        }
        if (kind_b == WINSHENG_BOOT_DUALBOOT && kind_a != WINSHENG_BOOT_DUALBOOT) {
            p.action = WINSHENG_ACTION_DUALBOOT; p.target_slot = WINSHENG_SLOT_B; return p;
        }
        if (kind_a == WINSHENG_BOOT_DUALBOOT && kind_b == WINSHENG_BOOT_DUALBOOT) {
            p.action = WINSHENG_ACTION_DUALBOOT; p.target_slot = active; return p;
        }
        /* Legacy 2-slot migration (one slot is HYPEROS, the other is legacy UEFI):
         * ALWAYS migrate the HyperOS slot AND bridge the legacy UEFI slot regardless of
         * whether current active slot is A or B! */
        if (kind_a == WINSHENG_BOOT_UEFI && kind_b == WINSHENG_BOOT_HYPEROS) {
            p.action = WINSHENG_ACTION_MIGRATE_DUALBOOT; p.target_slot = WINSHENG_SLOT_B; return p;
        }
        if (kind_a == WINSHENG_BOOT_HYPEROS && kind_b == WINSHENG_BOOT_UEFI) {
            p.action = WINSHENG_ACTION_MIGRATE_DUALBOOT; p.target_slot = WINSHENG_SLOT_A; return p;
        }
        int act_kind = (active == WINSHENG_SLOT_A) ? kind_a : kind_b;
        if (act_kind == WINSHENG_BOOT_HYPEROS) {
            p.action = WINSHENG_ACTION_DUALBOOT; p.target_slot = active; return p;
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
