/*
 * WinShengUefiFlash.c - Native ARM64 PE tool for WinPE on Xiaomi Pad 6S Pro (sheng).
 *
 * Safely installs or updates either:
 *   1. Single-Slot Multi-OS (BootShim.Dualboot.bin + SILICIUM_UEFI.fd) by patching
 *      the active stock HyperOS or existing Dualboot boot_<slot> in-place on UFS LUN 4
 *      while preserving the stock HyperOS kernel and 100% byte-for-byte readback verifying.
 *   2. Legacy Dual-Slot UEFI-only (UEFI-sheng.img) in-place on the existing UEFI slot
 *      without EVER overwriting stock HyperOS.
 *
 * Usage:
 *   WinShengUefiFlash.exe <UEFI-sheng.img> [--single] [--dry-run]
 *   WinShengUefiFlash.exe --dualboot <BootShim.Dualboot.bin> <SILICIUM_UEFI.fd> [--uefi-bridge <UEFI-sheng.img>] [--dry-run]
 *   WinShengUefiFlash.exe --auto <UEFI-sheng.img> <BootShim.Dualboot.bin> <SILICIUM_UEFI.fd> [--single] [--dry-run]
 *
 * Exit codes:
 *   0 = Target slot patched/updated and 100% readback-verified (or dry-run succeeded)
 *   2 = Safely skipped (e.g. neither slot holds UEFI/Dualboot in --auto dual-boot mode)
 *   1 = Error (bad args, corrupt input, compressed kernel, UFS I/O or readback mismatch)
 */
#include <stdint.h>
#include "WinShengUefiCore.h"

typedef void *HANDLE;
typedef uint32_t DWORD;
typedef int BOOL;
typedef uint16_t WCHAR;
typedef int64_t LARGE_INTEGER;
typedef uintptr_t SIZE_T;

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define GENERIC_READ  0x80000000U
#define GENERIC_WRITE 0x40000000U
#define FILE_SHARE_READ  0x00000001U
#define FILE_SHARE_WRITE 0x00000002U
#define OPEN_EXISTING 3U
#define FILE_ATTRIBUTE_NORMAL   0x00000080U
#define FILE_FLAG_WRITE_THROUGH 0x80000000U
#define FILE_FLAG_NO_BUFFERING  0x20000000U
#define FILE_BEGIN 0U
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define MEM_COMMIT  0x00001000U
#define MEM_RESERVE 0x00002000U
#define MEM_RELEASE 0x00008000U
#define PAGE_READWRITE 0x04U
#define IOCTL_STORAGE_QUERY_PROPERTY 0x002D1400U
#define IOCTL_DISK_GET_LENGTH_INFO   0x0007405CU
#define BUS_TYPE_UFS                 19U

typedef struct _STORAGE_PROPERTY_QUERY_MIN {
    DWORD PropertyId;
    DWORD QueryType;
    uint8_t AdditionalParameters[4];
} STORAGE_PROPERTY_QUERY_MIN;

__declspec(dllimport) BOOL __stdcall DeviceIoControl(
    HANDLE hDevice, DWORD dwIoControlCode,
    void *lpInBuffer, DWORD nInBufferSize,
    void *lpOutBuffer, DWORD nOutBufferSize,
    DWORD *lpBytesReturned, void *lpOverlapped);

__declspec(dllimport) HANDLE __stdcall CreateFileW(
    const WCHAR *lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
    void *lpSecurityAttributes, DWORD dwCreationDisposition,
    DWORD dwFlagsAndAttributes, HANDLE hTemplateFile);
__declspec(dllimport) BOOL __stdcall ReadFile(
    HANDLE hFile, void *lpBuffer, DWORD nNumberOfBytesToRead,
    DWORD *lpNumberOfBytesRead, void *lpOverlapped);
__declspec(dllimport) BOOL __stdcall WriteFile(
    HANDLE hFile, const void *lpBuffer, DWORD nNumberOfBytesToWrite,
    DWORD *lpNumberOfBytesWritten, void *lpOverlapped);
__declspec(dllimport) BOOL __stdcall SetFilePointerEx(
    HANDLE hFile, LARGE_INTEGER liDistanceToMove,
    LARGE_INTEGER *lpNewFilePointer, DWORD dwMoveMethod);
__declspec(dllimport) BOOL __stdcall GetFileSizeEx(
    HANDLE hFile, LARGE_INTEGER *lpFileSize);
__declspec(dllimport) BOOL __stdcall FlushFileBuffers(HANDLE hFile);
__declspec(dllimport) BOOL __stdcall CloseHandle(HANDLE hObject);
__declspec(dllimport) HANDLE __stdcall GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) DWORD __stdcall GetLastError(void);
__declspec(dllimport) const WCHAR * __stdcall GetCommandLineW(void);
__declspec(dllimport) void * __stdcall VirtualAlloc(
    void *lpAddress, SIZE_T dwSize, DWORD flAllocationType, DWORD flProtect);
__declspec(dllimport) BOOL __stdcall VirtualFree(
    void *lpAddress, SIZE_T dwSize, DWORD dwFreeType);
__declspec(dllimport) void __stdcall ExitProcess(DWORD uExitCode);

static HANDLE g_stdout = INVALID_HANDLE_VALUE;

static void print_str(const char *s) {
    DWORD len = 0;
    while (s[len]) len++;
    if (g_stdout != INVALID_HANDLE_VALUE && len) {
        DWORD w = 0;
        WriteFile(g_stdout, s, len, &w, (void *)0);
    }
}

static void print_u64(uint64_t v) {
    char tmp[32];
    int n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        while (v > 0) {
            tmp[n++] = (char)('0' + (v % 10));
            v /= 10;
        }
    }
    char out[32];
    for (int i = 0; i < n; i++) out[i] = tmp[n - 1 - i];
    out[n] = 0;
    print_str(out);
}

static void print_hex64(uint64_t v) {
    static const char hx[] = "0123456789abcdef";
    char out[19];
    out[0] = '0'; out[1] = 'x';
    for (int i = 0; i < 16; i++) out[2 + i] = hx[(v >> (60 - i * 4)) & 0xF];
    out[18] = 0;
    print_str(out);
}

static int next_arg(const WCHAR **p, WCHAR *out, int cap) {
    const WCHAR *s = *p;
    while (*s == L' ' || *s == L'\t') s++;
    if (*s == 0) {
        *p = s;
        return 0;
    }
    int n = 0;
    int in_quote = 0;
    while (*s != 0) {
        if (*s == L'"') {
            in_quote = !in_quote;
            s++;
            continue;
        }
        if (!in_quote && (*s == L' ' || *s == L'\t')) break;
        if (n + 1 < cap) out[n++] = *s;
        s++;
    }
    out[n] = 0;
    *p = s;
    return 1;
}

static int w_eq_ascii(const WCHAR *w, const char *a) {
    int i = 0;
    while (a[i] != 0) {
        if (w[i] != (WCHAR)(uint8_t)a[i]) return 0;
        i++;
    }
    return (w[i] == 0) ? 1 : 0;
}

static void w_copy(WCHAR *dst, const WCHAR *src, int cap) {
    int i = 0;
    while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

__declspec(align(4096)) static uint8_t g_gpt_buf[6 * WINSHENG_SECTOR_SIZE];
__declspec(align(4096)) static uint8_t g_hdr_a[2 * WINSHENG_SECTOR_SIZE];
__declspec(align(4096)) static uint8_t g_hdr_b[2 * WINSHENG_SECTOR_SIZE];

static int read_all_bytes(HANDLE h, uint64_t byte_offset, uint8_t *buf, uint64_t len) {
    LARGE_INTEGER off = (LARGE_INTEGER)byte_offset;
    if (!SetFilePointerEx(h, off, (void *)0, FILE_BEGIN)) return 0;
    uint64_t done = 0;
    while (done < len) {
        uint64_t rem = len - done;
        DWORD chunk = (rem > (1024ULL * 1024ULL)) ? (1024U * 1024U) : (DWORD)rem;
        DWORD got = 0;
        if (!ReadFile(h, buf + done, chunk, &got, (void *)0) || got != chunk) return 0;
        done += got;
    }
    return 1;
}

static int write_all_bytes(HANDLE h, uint64_t byte_offset, const uint8_t *buf, uint64_t len) {
    LARGE_INTEGER off = (LARGE_INTEGER)byte_offset;
    if (!SetFilePointerEx(h, off, (void *)0, FILE_BEGIN)) return 0;
    uint64_t done = 0;
    while (done < len) {
        uint64_t rem = len - done;
        DWORD chunk = (rem > (1024ULL * 1024ULL)) ? (1024U * 1024U) : (DWORD)rem;
        DWORD put = 0;
        if (!WriteFile(h, buf + done, chunk, &put, (void *)0) || put != chunk) return 0;
        done += put;
    }
    if (!FlushFileBuffers(h)) return 0;
    return 1;
}

static int query_disk_length_bytes(HANDLE h, uint64_t *out_bytes) {
    LARGE_INTEGER len = 0;
    DWORD ret = 0;
    if (!DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, (void *)0, 0U, &len, sizeof(len), &ret, (void *)0)) {
        return 0;
    }
    if (ret < sizeof(len) || len <= 0) return 0;
    *out_bytes = (uint64_t)len;
    return 1;
}

static int validate_gpt_fits_disk(const uint8_t *gpt_buf, const WinShengGptBootSlots *s, uint64_t disk_bytes) {
    uint64_t disk_lbas = disk_bytes / (uint64_t)WINSHENG_SECTOR_SIZE;
    if (disk_lbas < 16ULL) return 0;
    uint64_t ll_u = ws_rd64(gpt_buf + WINSHENG_SECTOR_SIZE + 48);
    if (ll_u >= disk_lbas) return 0;
    if (s->slot_a.last_lba >= disk_lbas || s->slot_b.last_lba >= disk_lbas) return 0;
    if ((s->slot_a.last_lba + 1ULL) * (uint64_t)WINSHENG_SECTOR_SIZE > disk_bytes) return 0;
    if ((s->slot_b.last_lba + 1ULL) * (uint64_t)WINSHENG_SECTOR_SIZE > disk_bytes) return 0;
    return 1;
}

static uint8_t *load_file_alloc(const WCHAR *path, uint32_t min_sz, uint32_t max_sz, uint32_t *out_sz, uint32_t *out_aligned) {
    HANDLE hf = CreateFileW(
        path, GENERIC_READ, FILE_SHARE_READ,
        (void *)0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, (void *)0);
    if (hf == INVALID_HANDLE_VALUE) {
        print_str("[ERROR] Cannot open input file, err=");
        print_u64(GetLastError());
        print_str("\r\n");
        return (uint8_t *)0;
    }
    LARGE_INTEGER fsz = 0;
    if (!GetFileSizeEx(hf, &fsz) || (uint64_t)fsz < (uint64_t)min_sz || (uint64_t)fsz > (uint64_t)max_sz) {
        print_str("[ERROR] Invalid input file size: ");
        print_u64((uint64_t)fsz);
        print_str("\r\n");
        CloseHandle(hf);
        return (uint8_t *)0;
    }
    uint32_t sz = (uint32_t)fsz;
    uint32_t aligned = (uint32_t)ws_align_up_u64((uint64_t)sz, WINSHENG_SECTOR_SIZE);
    uint8_t *buf = (uint8_t *)VirtualAlloc((void *)0, aligned, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) {
        print_str("[ERROR] VirtualAlloc failed\r\n");
        CloseHandle(hf);
        return (uint8_t *)0;
    }
    DWORD got = 0;
    if (!ReadFile(hf, buf, sz, &got, (void *)0) || got != sz) {
        print_str("[ERROR] ReadFile failed, err=");
        print_u64(GetLastError());
        print_str("\r\n");
        VirtualFree(buf, 0, MEM_RELEASE);
        CloseHandle(hf);
        return (uint8_t *)0;
    }
    CloseHandle(hf);
    if (out_sz) *out_sz = sz;
    if (out_aligned) *out_aligned = aligned;
    return buf;
}

static void log_slot_info(const char *name, const WinShengBootSlotEntry *e, const uint8_t *hdr2p, int kind) {
    uint32_t ksz = ws_rd32(hdr2p + 8);
    uint32_t rsz = ws_rd32(hdr2p + 12);
    uint32_t ver = ws_rd32(hdr2p + 40);
    int is_gz = (ksz >= 2U && hdr2p[WINSHENG_SECTOR_SIZE] == 0x1FU && hdr2p[WINSHENG_SECTOR_SIZE + 1] == 0x8BU);
    print_str("[UEFI]   ");
    print_str(name);
    print_str(": lba=");
    print_u64(e->first_lba);
    print_str("..");
    print_u64(e->last_lba);
    print_str(" attrs=");
    print_hex64(e->attrs);
    print_str(" ksz=");
    print_u64(ksz);
    if (rsz > 0U) {
        print_str(" rsz=");
        print_u64(rsz);
    }
    if (is_gz) {
        print_str(" (gzip)");
    }
    print_str(" ver=");
    print_u64(ver);
    if (kind == WINSHENG_BOOT_DUALBOOT) print_str(" -> [SINGLE-SLOT DUALBOOT]\r\n");
    else if (kind == WINSHENG_BOOT_UEFI) print_str(" -> [LEGACY UEFI]\r\n");
    else if (kind == WINSHENG_BOOT_HYPEROS) print_str(" -> [HyperOS/Android]\r\n");
    else print_str(" -> [OTHER]\r\n");
}

static int flash_and_verify(HANDLE hd, const char *tname, uint64_t byte_off, const uint8_t *buf, uint64_t total_bytes) {
    uint8_t *verify_buf = (uint8_t *)VirtualAlloc((void *)0, (SIZE_T)total_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!verify_buf) {
        print_str("[ERROR] VirtualAlloc(verify_buf) failed\r\n");
        return 0;
    }
    print_str("[UEFI] Flashing ");
    print_str(tname);
    print_str(" in-place (");
    print_u64(total_bytes);
    print_str(" bytes)...\r\n");
    if (!write_all_bytes(hd, byte_off, buf, total_bytes)) {
        print_str("[ERROR] Raw UFS write failed, err=");
        print_u64(GetLastError());
        print_str("\r\n");
        VirtualFree(verify_buf, 0, MEM_RELEASE);
        return 0;
    }
    if (!read_all_bytes(hd, byte_off, verify_buf, total_bytes)) {
        print_str("[ERROR] Raw UFS readback failed, err=");
        print_u64(GetLastError());
        print_str("\r\n");
        VirtualFree(verify_buf, 0, MEM_RELEASE);
        return 0;
    }
    for (uint64_t i = 0; i < total_bytes; i++) {
        if (verify_buf[i] != buf[i]) {
            print_str("[ERROR] Readback mismatch at byte offset ");
            print_u64(i);
            print_str("!\r\n");
            VirtualFree(verify_buf, 0, MEM_RELEASE);
            return 0;
        }
    }
    VirtualFree(verify_buf, 0, MEM_RELEASE);
    return 1;
}

static int is_drive_bus_ufs(HANDLE h) {
    STORAGE_PROPERTY_QUERY_MIN q;
    q.PropertyId = 0U; /* StorageDeviceProperty */
    q.QueryType  = 0U; /* PropertyStandardQuery */
    q.AdditionalParameters[0] = 0;
    q.AdditionalParameters[1] = 0;
    q.AdditionalParameters[2] = 0;
    q.AdditionalParameters[3] = 0;
    uint8_t out[512];
    for (unsigned i = 0; i < sizeof(out); i++) out[i] = 0;
    DWORD ret = 0;
    if (!DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), out, sizeof(out), &ret, (void *)0)) {
        return 0;
    }
    if (ret < 32U) return 0;
    return (ws_rd32(out + 28) == BUS_TYPE_UFS) ? 1 : 0;
}

static void format_phys_drive(WCHAR *dpath, uint32_t idx) {
    const char *pfx = "\\\\.\\PhysicalDrive";
    int pos = 0;
    while (pfx[pos]) { dpath[pos] = (WCHAR)pfx[pos]; pos++; }
    if (idx >= 10U) {
        dpath[pos++] = (WCHAR)(L'0' + (idx / 10U));
    }
    dpath[pos++] = (WCHAR)(L'0' + (idx % 10U));
    dpath[pos] = 0;
}

void mainCRTStartup(void) {
    g_stdout = GetStdHandle(STD_OUTPUT_HANDLE);
    print_str("=== WinShengUefiFlash: Single-Slot Dualboot & Safe UEFI Boot Updater ===\r\n");

    const WCHAR *cmd = GetCommandLineW();
    static WCHAR tok[512];
    static WCHAR uefi_img_path[512];
    static WCHAR shim_path[512];
    static WCHAR fd_path[512];
    uefi_img_path[0] = 0;
    shim_path[0] = 0;
    fd_path[0] = 0;

    int req_dualboot = 0;
    int req_auto = 0;
    int single_boot = 0;
    int dry_run = 0;

    /* Skip argv[0] */
    next_arg(&cmd, tok, 512);
    while (next_arg(&cmd, tok, 512)) {
        if (w_eq_ascii(tok, "--dualboot")) {
            req_dualboot = 1;
            if (next_arg(&cmd, tok, 512)) w_copy(shim_path, tok, 512);
            if (next_arg(&cmd, tok, 512)) w_copy(fd_path, tok, 512);
        } else if (w_eq_ascii(tok, "--auto")) {
            req_auto = 1;
            if (next_arg(&cmd, tok, 512)) w_copy(uefi_img_path, tok, 512);
            if (next_arg(&cmd, tok, 512)) w_copy(shim_path, tok, 512);
            if (next_arg(&cmd, tok, 512)) w_copy(fd_path, tok, 512);
        } else if (w_eq_ascii(tok, "--uefi-bridge")) {
            if (next_arg(&cmd, tok, 512)) w_copy(uefi_img_path, tok, 512);
        } else if (w_eq_ascii(tok, "--single")) {
            single_boot = 1;
        } else if (w_eq_ascii(tok, "--dry-run")) {
            dry_run = 1;
        } else if (uefi_img_path[0] == 0) {
            w_copy(uefi_img_path, tok, 512);
        }
    }

    if ((req_dualboot && (shim_path[0] == 0 || fd_path[0] == 0)) ||
        (req_auto && (uefi_img_path[0] == 0 || shim_path[0] == 0 || fd_path[0] == 0)) ||
        (!req_dualboot && !req_auto && uefi_img_path[0] == 0)) {
        print_str("[ERROR] Usage:\r\n");
        print_str("  WinShengUefiFlash.exe <UEFI-sheng.img> [--single] [--dry-run]\r\n");
        print_str("  WinShengUefiFlash.exe --dualboot <BootShim.Dualboot.bin> <SILICIUM_UEFI.fd> [--dry-run]\r\n");
        print_str("  WinShengUefiFlash.exe --auto <UEFI-sheng.img> <BootShim.Dualboot.bin> <SILICIUM_UEFI.fd> [--single] [--dry-run]\r\n");
        ExitProcess(1U);
    }

    /* 1. Locate UNIQUE internal UFS LUN containing boot_a & boot_b (scan 0..15 READ-ONLY first) */
    HANDLE hd = INVALID_HANDLE_VALUE;
    WinShengGptBootSlots slots;
    uint32_t found_disk = 99U;
    int match_count = 0;
    DWORD access = dry_run ? GENERIC_READ : (GENERIC_READ | GENERIC_WRITE);

    for (uint32_t idx = 0; idx < 16U; idx++) {
        WCHAR dpath[32];
        format_phys_drive(dpath, idx);

        HANDLE h = CreateFileW(
            dpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            (void *)0, OPEN_EXISTING,
            FILE_FLAG_NO_BUFFERING,
            (void *)0);
        if (h == INVALID_HANDLE_VALUE) continue;

        int is_ufs = is_drive_bus_ufs(h);
        uint64_t disk_bytes = 0ULL;
        DWORD got = 0;
        if (is_ufs && query_disk_length_bytes(h, &disk_bytes) &&
            ReadFile(h, g_gpt_buf, sizeof(g_gpt_buf), &got, (void *)0) && got == sizeof(g_gpt_buf)) {
            WinShengGptBootSlots cand;
            if (winsheng_find_boot_slots_in_gpt(g_gpt_buf, sizeof(g_gpt_buf), &cand) &&
                validate_gpt_fits_disk(g_gpt_buf, &cand, disk_bytes)) {
                slots = cand;
                found_disk = idx;
                match_count++;
            }
        }
        CloseHandle(h);
    }

    if (match_count != 1) {
        if (match_count == 0) {
            print_str("[ERROR] Could not locate internal UFS LUN containing boot_a & boot_b!\r\n");
        } else {
            print_str("[ERROR] Ambiguous UFS LUNs containing boot_a & boot_b (multiple matches); refusing to write!\r\n");
        }
        ExitProcess(1U);
    }

    {
        WCHAR dpath[32];
        format_phys_drive(dpath, found_disk);
        hd = CreateFileW(
            dpath, access, FILE_SHARE_READ | FILE_SHARE_WRITE,
            (void *)0, OPEN_EXISTING,
            FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH,
            (void *)0);
        if (hd == INVALID_HANDLE_VALUE) {
            print_str("[ERROR] Failed opening UFS PhysicalDrive");
            print_u64(found_disk);
            print_str(", err=");
            print_u64(GetLastError());
            print_str("\r\n");
            ExitProcess(1U);
        }
        DWORD got = 0;
        uint64_t disk_bytes = 0ULL;
        if (!is_drive_bus_ufs(hd) || !query_disk_length_bytes(hd, &disk_bytes) ||
            !ReadFile(hd, g_gpt_buf, sizeof(g_gpt_buf), &got, (void *)0) ||
            got != sizeof(g_gpt_buf) || !winsheng_find_boot_slots_in_gpt(g_gpt_buf, sizeof(g_gpt_buf), &slots) ||
            !validate_gpt_fits_disk(g_gpt_buf, &slots, disk_bytes)) {
            print_str("[ERROR] UFS target verification failed after open!\r\n");
            CloseHandle(hd);
            ExitProcess(1U);
        }
    }
    print_str("[UEFI] Found boot_a & boot_b on PhysicalDrive");
    print_u64(found_disk);
    print_str(" (gpt_pelba_used=");
    print_u64(slots.gpt_pelba_used);
    print_str(")\r\n");

    /* 2. Inspect Page 0 + Page 1 of boot_a and boot_b */
    if (!read_all_bytes(hd, slots.slot_a.first_lba * (uint64_t)WINSHENG_SECTOR_SIZE, g_hdr_a, sizeof(g_hdr_a)) ||
        !read_all_bytes(hd, slots.slot_b.first_lba * (uint64_t)WINSHENG_SECTOR_SIZE, g_hdr_b, sizeof(g_hdr_b))) {
        print_str("[ERROR] Failed reading boot_a/boot_b headers, err=");
        print_u64(GetLastError());
        print_str("\r\n");
        CloseHandle(hd);
        ExitProcess(1U);
    }

    int kind_a = winsheng_classify_boot_slot(g_hdr_a, g_hdr_a + WINSHENG_SECTOR_SIZE, (void *)0, (void *)0);
    int kind_b = winsheng_classify_boot_slot(g_hdr_b, g_hdr_b + WINSHENG_SECTOR_SIZE, (void *)0, (void *)0);
    log_slot_info("boot_a", &slots.slot_a, g_hdr_a, kind_a);
    log_slot_info("boot_b", &slots.slot_b, g_hdr_b, kind_b);

    WinShengUpdatePlan plan = winsheng_plan_update(
        kind_a, kind_b, slots.slot_a.attrs, slots.slot_b.attrs,
        req_dualboot, req_auto, single_boot);

    if (plan.action == WINSHENG_ACTION_SKIP || plan.target_slot == WINSHENG_SLOT_NONE) {
        print_str("[INFO] No eligible boot slot to modify safely (HyperOS preserved). Skipping.\r\n");
        CloseHandle(hd);
        ExitProcess(2U);
    }

    const WinShengBootSlotEntry *te = (plan.target_slot == WINSHENG_SLOT_A) ? &slots.slot_a : &slots.slot_b;
    const uint8_t *thdr = (plan.target_slot == WINSHENG_SLOT_A) ? g_hdr_a : g_hdr_b;
    const char *tname = (plan.target_slot == WINSHENG_SLOT_A) ? "boot_a" : "boot_b";
    uint64_t part_bytes = (te->last_lba - te->first_lba + 1ULL) * (uint64_t)WINSHENG_SECTOR_SIZE;
    uint64_t byte_off = te->first_lba * (uint64_t)WINSHENG_SECTOR_SIZE;

    if (plan.action == WINSHENG_ACTION_DUALBOOT || plan.action == WINSHENG_ACTION_MIGRATE_DUALBOOT) {
        int is_migrate = (plan.action == WINSHENG_ACTION_MIGRATE_DUALBOOT);
        if (is_migrate) {
            print_str("[UEFI] Legacy 2-slot detected -> migrating stock HyperOS on ");
            print_str(tname);
            print_str(" into Single-Slot Multi-OS Dualboot!\r\n");
        }
        uint32_t shim_sz = 0, fd_sz = 0;
        uint8_t *shim_buf = load_file_alloc(shim_path, WINSHENG_DUALBOOT_MIN_SHIM_SIZE, WINSHENG_DUALBOOT_MAX_SHIM_SIZE, &shim_sz, (void *)0);
        uint8_t *fd_buf = load_file_alloc(fd_path, WINSHENG_DUALBOOT_MIN_FD_SIZE, WINSHENG_DUALBOOT_MAX_FD_SIZE, &fd_sz, (void *)0);
        if (!shim_buf || !fd_buf) {
            CloseHandle(hd);
            ExitProcess(1U);
        }
        uint64_t fd_base = 0, fd_cap = 0;
        if (!winsheng_validate_dualboot_shim(shim_buf, shim_sz, &fd_base, &fd_cap)) {
            print_str("[ERROR] Invalid BootShim.Dualboot.bin!\r\n");
            CloseHandle(hd);
            ExitProcess(1U);
        }

        uint32_t cur_ksz = ws_rd32(thdr + 8U);
        uint32_t cur_rsz = ws_rd32(thdr + 12U);
        uint64_t aln_cur_k = ws_align_up_u64((uint64_t)cur_ksz, WINSHENG_SECTOR_SIZE);
        uint64_t aln_cur_r = ws_align_up_u64((uint64_t)cur_rsz, WINSHENG_SECTOR_SIZE);
        uint64_t cur_read_bytes = WINSHENG_SECTOR_SIZE + aln_cur_k + aln_cur_r;
        int is_gzip = (cur_ksz >= 2U &&
                       thdr[WINSHENG_SECTOR_SIZE] == 0x1FU &&
                       thdr[WINSHENG_SECTOR_SIZE + 1] == 0x8BU);
        uint64_t max_part_cap = (part_bytes > 0ULL && part_bytes < WINSHENG_DUALBOOT_MAX_BOOT_SIZE)
                              ? part_bytes : (uint64_t)WINSHENG_DUALBOOT_MAX_BOOT_SIZE;
        uint64_t work_cap = cur_read_bytes + ws_align_up_u64((uint64_t)fd_sz, WINSHENG_SECTOR_SIZE) + 2ULL * WINSHENG_SECTOR_SIZE;
        if (is_gzip) {
            /* Reserve full partition capacity + compressed scratch tail so gzip decompression +
             * ramdisk relocation never overlap in work_buf (final output still <= part_bytes). */
            work_cap = max_part_cap + aln_cur_k;
        } else if (cur_rsz > 0U && work_cap < max_part_cap) {
            work_cap = max_part_cap;
        }
        if (cur_read_bytes > part_bytes || cur_read_bytes > WINSHENG_DUALBOOT_MAX_BOOT_SIZE) {
            print_str("[ERROR] Existing boot image size exceeds safe dualboot patching limits!\r\n");
            CloseHandle(hd);
            ExitProcess(1U);
        }
        uint8_t *work_buf = (uint8_t *)VirtualAlloc((void *)0, (SIZE_T)work_cap, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!work_buf) {
            print_str("[ERROR] VirtualAlloc(work_buf) failed\r\n");
            CloseHandle(hd);
            ExitProcess(1U);
        }
        print_str("[UEFI] Reading existing ");
        print_str(tname);
        print_str(" (");
        print_u64(cur_read_bytes);
        print_str(" bytes) for single-slot Dualboot patching...\r\n");
        if (!read_all_bytes(hd, byte_off, work_buf, cur_read_bytes)) {
            print_str("[ERROR] Failed reading existing boot partition, err=");
            print_u64(GetLastError());
            print_str("\r\n");
            CloseHandle(hd);
            ExitProcess(1U);
        }

        uint64_t out_total = 0;
        uint32_t out_ksz = 0;
        int was_update = 0;
        int prc = winsheng_patch_dualboot_inplace(
            work_buf, work_cap, cur_read_bytes, part_bytes,
            shim_buf, shim_sz, fd_buf, fd_sz,
            &out_total, &out_ksz, &was_update);
        if (prc != WINSHENG_PATCH_OK) {
            print_str("[ERROR] Dualboot in-place patching failed with code=");
            print_u64((uint64_t)prc);
            print_str("\r\n");
            CloseHandle(hd);
            ExitProcess(1U);
        }

        /* Pre-load and validate legacy bridge UEFI BEFORE dry_run exit and BEFORE modifying target slot! */
        uint8_t *bimg_buf = (uint8_t *)0;
        uint32_t baligned_sz = 0;
        const char *bname = (const char *)0;
        uint64_t bbyte_off = 0ULL;
        if (is_migrate && uefi_img_path[0] != 0) {
            int bridge_slot = (plan.target_slot == WINSHENG_SLOT_A) ? WINSHENG_SLOT_B : WINSHENG_SLOT_A;
            const WinShengBootSlotEntry *be = (bridge_slot == WINSHENG_SLOT_A) ? &slots.slot_a : &slots.slot_b;
            bname = (bridge_slot == WINSHENG_SLOT_A) ? "boot_a" : "boot_b";
            uint64_t bpart_bytes = (be->last_lba - be->first_lba + 1ULL) * (uint64_t)WINSHENG_SECTOR_SIZE;
            bbyte_off = be->first_lba * (uint64_t)WINSHENG_SECTOR_SIZE;
            uint32_t bimg_sz = 0, bnew_ksz = 0;
            bimg_buf = load_file_alloc(uefi_img_path, WINSHENG_SECTOR_SIZE, WINSHENG_UEFI_MAX_IMAGE_SIZE, &bimg_sz, &baligned_sz);
            if (!bimg_buf) {
                print_str("[ERROR] Failed loading bridge UEFI image for legacy slot ");
                print_str(bname);
                print_str("!\r\n");
                CloseHandle(hd);
                VirtualFree(work_buf, 0, MEM_RELEASE);
                VirtualFree(shim_buf, 0, MEM_RELEASE);
                VirtualFree(fd_buf, 0, MEM_RELEASE);
                ExitProcess(1U);
            }
            if (!winsheng_validate_uefi_image(bimg_buf, bimg_sz, bpart_bytes, &bnew_ksz)) {
                print_str("[ERROR] Invalid bridge UEFI image for legacy slot ");
                print_str(bname);
                print_str("!\r\n");
                VirtualFree(bimg_buf, 0, MEM_RELEASE);
                CloseHandle(hd);
                VirtualFree(work_buf, 0, MEM_RELEASE);
                VirtualFree(shim_buf, 0, MEM_RELEASE);
                VirtualFree(fd_buf, 0, MEM_RELEASE);
                ExitProcess(1U);
            }
        }

        if (dry_run) {
            print_str("[DRY-RUN] Verified single-slot Dualboot patch for ");
            print_str(tname);
            print_str(was_update ? " (lossless update)" : " (fresh stock HyperOS patch)");
            print_str(": out_bytes=");
            print_u64(out_total);
            print_str(" new_ksz=");
            print_u64(out_ksz);
            if (bimg_buf) {
                print_str(" + bridge ");
                print_str(bname);
                print_str(" validated");
                VirtualFree(bimg_buf, 0, MEM_RELEASE);
            }
            print_str("\r\n");
            CloseHandle(hd);
            VirtualFree(work_buf, 0, MEM_RELEASE);
            VirtualFree(shim_buf, 0, MEM_RELEASE);
            VirtualFree(fd_buf, 0, MEM_RELEASE);
            ExitProcess(0U);
        }

        if (!flash_and_verify(hd, tname, byte_off, work_buf, out_total)) {
            if (bimg_buf) VirtualFree(bimg_buf, 0, MEM_RELEASE);
            CloseHandle(hd);
            VirtualFree(work_buf, 0, MEM_RELEASE);
            VirtualFree(shim_buf, 0, MEM_RELEASE);
            VirtualFree(fd_buf, 0, MEM_RELEASE);
            ExitProcess(1U);
        }
        print_str("[OK] Single-slot Multi-OS Dualboot ");
        print_str(was_update ? "UPDATED" : (is_migrate ? "MIGRATED" : "INSTALLED"));
        print_str(" on ");
        print_str(tname);
        print_str(" (");
        print_u64(out_total);
        print_str(" bytes, ksz=");
        print_u64(out_ksz);
        print_str(", stock HyperOS kernel preserved, readback VERIFIED 100%)!\r\n");

        /* On legacy 2-slot migration, ALSO update the currently active legacy UEFI slot with our pre-validated
         * bridge UEFI-sheng.img so next reboot auto-switches active slot onto the Dualboot slot. */
        if (bimg_buf) {
            int bridge_ok = flash_and_verify(hd, bname, bbyte_off, bimg_buf, baligned_sz);
            VirtualFree(bimg_buf, 0, MEM_RELEASE);
            if (!bridge_ok) {
                print_str("[ERROR] Failed flashing/verifying bridge UEFI on legacy slot ");
                print_str(bname);
                print_str("!\r\n");
                CloseHandle(hd);
                VirtualFree(work_buf, 0, MEM_RELEASE);
                VirtualFree(shim_buf, 0, MEM_RELEASE);
                VirtualFree(fd_buf, 0, MEM_RELEASE);
                ExitProcess(1U);
            }
            print_str("[OK] Bridge UEFI flashed to legacy slot ");
            print_str(bname);
            print_str(" -> next reboot will auto-switch active slot to ");
            print_str(tname);
            print_str("!\r\n");
        }
        CloseHandle(hd);
        VirtualFree(work_buf, 0, MEM_RELEASE);
        VirtualFree(shim_buf, 0, MEM_RELEASE);
        VirtualFree(fd_buf, 0, MEM_RELEASE);
        ExitProcess(0U);
    }

    /* Legacy raw standalone UEFI update */
    uint32_t img_sz = 0, aligned_sz = 0;
    uint8_t *img_buf = load_file_alloc(uefi_img_path, WINSHENG_SECTOR_SIZE, WINSHENG_UEFI_MAX_IMAGE_SIZE, &img_sz, &aligned_sz);
    if (!img_buf) {
        CloseHandle(hd);
        ExitProcess(1U);
    }
    uint32_t new_ksz = 0;
    if (!winsheng_validate_uefi_image(img_buf, img_sz, part_bytes, &new_ksz)) {
        print_str("[ERROR] Candidate file is NOT a valid Sharky/WinSheng UEFI boot v4 image!\r\n");
        CloseHandle(hd);
        ExitProcess(1U);
    }
    if (dry_run) {
        print_str(single_boot ? "[DRY-RUN] Would update Single-Boot standalone UEFI on " : "[DRY-RUN] Would update legacy UEFI on ");
        print_str(tname);
        print_str(" in-place (");
        print_u64(aligned_sz);
        print_str(single_boot ? " bytes, Single-Boot mode).\r\n" : " bytes, HyperOS slot untouched).\r\n");
        CloseHandle(hd);
        ExitProcess(0U);
    }
    if (!flash_and_verify(hd, tname, byte_off, img_buf, aligned_sz)) {
        CloseHandle(hd);
        ExitProcess(1U);
    }
    print_str("[OK] Updated legacy UEFI on ");
    print_str(tname);
    print_str(" in-place (");
    print_u64(aligned_sz);
    print_str(" bytes, ksz=");
    print_u64(new_ksz);
    print_str(", readback VERIFIED 100%)!\r\n");
    CloseHandle(hd);
    VirtualFree(img_buf, 0, MEM_RELEASE);
    ExitProcess(0U);
}
