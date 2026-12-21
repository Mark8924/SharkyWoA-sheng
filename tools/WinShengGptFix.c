/*
 * WinShengGptFix.c - Native ARM64 PE tool for WinPE & Windows 11 26H2 on Xiaomi Pad 6S Pro (sheng).
 *
 * Modes:
 *   (default)                          Scan PhysicalDrive0..15 and repair any damaged 4K UFS Primary GPT
 *                                      (PartitionEntryLBA != 2 while LBA 2 matches PartitionEntryArrayCRC32).
 *   --fix-disk <index>                 Verify/repair only the specified sheng UFS LUN 0.
 *   --find-vol <disk>:<part>           Exit 0 + letter for unique, 2 for absent, 1 for error/ambiguity.
 *   --find-lun0                        Print disk index of UFS LUN 0 (>= 50 GiB 4K GPT) for WinPE scripts.
 *   --install-filter <Subkey>          Register WinShengGptGuard boot-start service and insert it STRICTLY
 *                                      BEFORE partmgr in HKLM\<Subkey>\Control\Class\{4d36e967-...}\UpperFilters
 *                                      (e.g. OFF_SYS\ControlSet001 in WinPE or SYSTEM\CurrentControlSet online).
 *   --uninstall-filter <Subkey>        Remove WinShengGptGuard from UpperFilters while preserving all other filters.
 *   --guard-status                     Query live WinShengGptGuard.sys telemetry via \\.\WinShengGptGuard.
 */
#include <stdint.h>
#include <stddef.h>
#include "../drivers/GptGuard/src/WinShengGptCore.h"

typedef void     *HANDLE;
typedef void     *HKEY;
typedef uint32_t  DWORD;
typedef int32_t   LONG;
typedef int       BOOL;
typedef uint16_t  WCHAR;
typedef int64_t   LARGE_INTEGER;

#define INVALID_HANDLE_VALUE    ((HANDLE)(intptr_t)-1)
#define HKEY_LOCAL_MACHINE      ((HKEY)(uintptr_t)0x80000002ULL)

#define GENERIC_READ            0x80000000U
#define GENERIC_WRITE           0x40000000U
#define FILE_SHARE_READ         0x00000001U
#define FILE_SHARE_WRITE        0x00000002U
#define OPEN_EXISTING           3U
#define FILE_FLAG_WRITE_THROUGH 0x80000000U
#define FILE_FLAG_NO_BUFFERING  0x20000000U
#define FILE_BEGIN              0U
#define STD_OUTPUT_HANDLE       ((DWORD)-11)
#define IOCTL_STORAGE_QUERY_PROPERTY   0x002D1400U
#define IOCTL_STORAGE_GET_DEVICE_NUMBER 0x002D1080U
#define IOCTL_DISK_GET_DRIVE_LAYOUT_EX 0x00070050U
#define PARTITION_STYLE_GPT            1U
#define BUS_TYPE_UFS                   19U

typedef struct _STORAGE_PROPERTY_QUERY_MIN {
    DWORD PropertyId;
    DWORD QueryType;
    uint8_t AdditionalParameters[4];
} STORAGE_PROPERTY_QUERY_MIN;

typedef struct _STORAGE_DEVICE_NUMBER_MIN {
    DWORD DeviceType;
    DWORD DeviceNumber;
    DWORD PartitionNumber;
} STORAGE_DEVICE_NUMBER_MIN;

#define KEY_READ                0x00020019U
#define KEY_WRITE               0x00020006U
#define KEY_ALL_ACCESS          0x000F003FU
#define REG_SZ                  1U
#define REG_EXPAND_SZ           2U
#define REG_DWORD               4U
#define REG_MULTI_SZ            7U
#define ERROR_SUCCESS           0L
#define ERROR_INVALID_FUNCTION  1L
#define ERROR_FILE_NOT_FOUND    2L
#define ERROR_PATH_NOT_FOUND    3L
#define ERROR_NOT_READY         21L
#define ERROR_NOT_SUPPORTED     50L
#define ERROR_DEVICE_NOT_CONNECTED 1167L

static int is_missing_device(DWORD err) {
    return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND;
}

static int is_absent_or_unready_device(DWORD err) {
    return is_missing_device(err) || err == ERROR_NOT_READY || err == ERROR_DEVICE_NOT_CONNECTED;
}

static int is_non_disk_volume_error(DWORD err) {
    return err == ERROR_INVALID_FUNCTION || err == ERROR_NOT_SUPPORTED ||
           err == ERROR_NOT_READY || err == ERROR_DEVICE_NOT_CONNECTED;
}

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
__declspec(dllimport) BOOL __stdcall DeviceIoControl(
    HANDLE hDevice, DWORD dwIoControlCode,
    void *lpInBuffer, DWORD nInBufferSize,
    void *lpOutBuffer, DWORD nOutBufferSize,
    DWORD *lpBytesReturned, void *lpOverlapped);
__declspec(dllimport) BOOL __stdcall SetFilePointerEx(
    HANDLE hFile, LARGE_INTEGER liDistanceToMove,
    LARGE_INTEGER *lpNewFilePointer, DWORD dwMoveMethod);
__declspec(dllimport) BOOL __stdcall FlushFileBuffers(HANDLE hFile);
__declspec(dllimport) BOOL __stdcall CloseHandle(HANDLE hObject);
__declspec(dllimport) HANDLE __stdcall GetStdHandle(DWORD nStdHandle);
__declspec(dllimport) DWORD __stdcall GetLastError(void);
__declspec(dllimport) const WCHAR * __stdcall GetCommandLineW(void);
__declspec(dllimport) void __stdcall ExitProcess(DWORD uExitCode);

__declspec(dllimport) LONG __stdcall RegOpenKeyExW(
    HKEY hKey, const WCHAR *lpSubKey, DWORD ulOptions, DWORD samDesired, HKEY *phkResult);
__declspec(dllimport) LONG __stdcall RegCreateKeyExW(
    HKEY hKey, const WCHAR *lpSubKey, DWORD Reserved, WCHAR *lpClass,
    DWORD dwOptions, DWORD samDesired, void *lpSecurityAttributes,
    HKEY *phkResult, DWORD *lpdwDisposition);
__declspec(dllimport) LONG __stdcall RegQueryValueExW(
    HKEY hKey, const WCHAR *lpValueName, DWORD *lpReserved,
    DWORD *lpType, uint8_t *lpData, DWORD *lpcbData);
__declspec(dllimport) LONG __stdcall RegSetValueExW(
    HKEY hKey, const WCHAR *lpValueName, DWORD Reserved,
    DWORD dwType, const uint8_t *lpData, DWORD cbData);
__declspec(dllimport) LONG __stdcall RegCloseKey(HKEY hKey);

static HANDLE g_stdout = INVALID_HANDLE_VALUE;

static void print_str(const char *s) {
    DWORD len = 0;
    while (s[len]) len++;
    if (g_stdout != INVALID_HANDLE_VALUE && len) {
        DWORD w = 0;
        WriteFile(g_stdout, s, len, &w, (void *)0);
    }
}

static void print_wstr_ascii(const WCHAR *w) {
    char buf[256];
    int n = 0;
    while (w[n] && n < 255) {
        buf[n] = (w[n] < 128) ? (char)w[n] : '?';
        n++;
    }
    buf[n] = 0;
    print_str(buf);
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

static void print_hex32(uint32_t v) {
    static const char hx[] = "0123456789abcdef";
    char out[11];
    out[0] = '0'; out[1] = 'x';
    for (int i = 0; i < 8; i++) out[2 + i] = hx[(v >> (28 - i * 4)) & 0xF];
    out[10] = 0;
    print_str(out);
}

static size_t wlen_u16(const WCHAR *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static void wappend_ascii(WCHAR *dst, size_t cap, const char *s) {
    size_t n = wlen_u16(dst);
    for (size_t i = 0; s[i] && (n + 1 < cap); i++) {
        dst[n++] = (WCHAR)(uint8_t)s[i];
    }
    dst[n] = 0;
}

static void wappend_wstr(WCHAR *dst, size_t cap, const WCHAR *s) {
    size_t n = wlen_u16(dst);
    for (size_t i = 0; s[i] && (n + 1 < cap); i++) {
        dst[n++] = s[i];
    }
    dst[n] = 0;
}

/* 4096-byte aligned buffer for FILE_FLAG_NO_BUFFERING raw UFS sector I/O */
__declspec(align(4096)) static uint8_t g_buf[GPTG_BOOT_READ_BYTES];
static uint8_t g_layout_buf[20480];
static GPT_GUARD_CACHE g_tmp_cache;
static WCHAR g_msz_in[2048];
static WCHAR g_msz_out[2048];
static int g_ufs_gpt_checked = 0;

static void format_phys_drive(WCHAR *dst, size_t cap, uint32_t idx) {
    dst[0] = 0;
    wappend_ascii(dst, cap, "\\\\.\\PhysicalDrive");
    size_t p = wlen_u16(dst);
    char digits[12];
    int n = 0;
    if (idx == 0U) {
        digits[n++] = '0';
    } else {
        uint32_t v = idx;
        while (v > 0U && n < 10) {
            digits[n++] = (char)('0' + (v % 10U));
            v /= 10U;
        }
    }
    for (int i = n - 1; i >= 0 && (p + 1U < cap); i--) {
        dst[p++] = (WCHAR)(uint8_t)digits[i];
    }
    dst[p] = 0;
}

static int gpt_entry_name_eq_ascii_ci(const uint8_t *entry, const char *name_ascii) {
    /* GPT partition entry name is 36 UTF-16LE code units at byte offset 56 */
    for (int i = 0; i < 36; i++) {
        uint16_t ch = (uint16_t)entry[56 + i * 2] | ((uint16_t)entry[56 + i * 2 + 1] << 8);
        uint8_t ex = (uint8_t)name_ascii[i];
        if (ex == 0) {
            return (ch == 0) ? 1 : 0;
        }
        if (ch >= 'A' && ch <= 'Z') ch = (uint16_t)(ch - 'A' + 'a');
        if (ex >= 'A' && ex <= 'Z') ex = (uint8_t)(ex - 'A' + 'a');
        if (ch != (uint16_t)ex) return 0;
    }
    return name_ascii[36] == 0 ? 1 : 0;
}

static int query_ufs_bus(HANDLE h);

static int verify_gpt_header_crc32(const uint8_t *hdr) {
    uint8_t tmp[92];
    for (unsigned i = 0; i < 92U; i++) tmp[i] = hdr[i];
    tmp[16] = 0; tmp[17] = 0; tmp[18] = 0; tmp[19] = 0;
    uint32_t expected = gpt_rd32(hdr + 16);
    return (gpt_crc32_ieee(tmp, 92U) == expected) ? 1 : 0;
}

static int validate_lun0_gpt_buffer(const uint8_t *buf, size_t buf_len, uint64_t *out_pelba_used, uint32_t *out_npe) {
    if (buf_len < GPTG_LBA2_OFFSET + GPTG_SECTOR_SIZE) return 0;
    const uint8_t *hdr = buf + GPTG_LBA1_OFFSET;
    uint32_t arr_bytes = 0U, pecrc = 0U;
    uint64_t pelba = 0ULL;
    if (!gpt_guard_header_precheck(hdr, &arr_bytes, &pecrc, &pelba)) return 0;
    if (!verify_gpt_header_crc32(hdr)) return 0;
    if (arr_bytes == 0U || arr_bytes > (buf_len - GPTG_LBA2_OFFSET)) return 0;

    uint64_t use_lba = pelba;
    if (use_lba >= 2ULL &&
        use_lba <= (buf_len / GPTG_SECTOR_SIZE) &&
        use_lba * GPTG_SECTOR_SIZE + arr_bytes <= buf_len &&
        gpt_crc32_ieee(buf + (size_t)(use_lba * GPTG_SECTOR_SIZE), arr_bytes) == pecrc) {
        /* Header pelba matches entry array CRC directly */
    } else if (gpt_crc32_ieee(buf + GPTG_LBA2_OFFSET, arr_bytes) == pecrc) {
        /* Known SM8550 shifted-pelba recovery: intact entries at LBA 2 */
        use_lba = 2ULL;
    } else {
        return 0;
    }

    uint64_t first_usable = gpt_rd64(hdr + 40);
    uint64_t last_usable  = gpt_rd64(hdr + 48);
    if (first_usable < 6ULL || last_usable < 13107200ULL || first_usable > last_usable) return 0;
    if (last_usable >= (UINT64_MAX / (uint64_t)GPTG_SECTOR_SIZE) - 1ULL) return 0;

    uint32_t npe = gpt_rd32(hdr + 80);
    uint32_t max_in_buf = arr_bytes / 128U;
    if (npe > max_in_buf) npe = max_in_buf;
    if (out_pelba_used) *out_pelba_used = use_lba;
    if (out_npe) *out_npe = npe;
    return 1;
}

/*
 * Strictly verify ALL allocated (non-zero TypeGUID) entries in a validated 4K GPT:
 *   1. first_usable >= 6 && first_usable <= last_usable && no 64-bit byte-offset overflow
 *   2. Every allocated entry has first_usable <= p_first <= p_last <= last_usable
 *   3. No two allocated entries overlap each other
 */
static int validate_gpt_entries_strict(const uint8_t *buf, size_t buf_len, uint64_t use_lba, uint32_t npe) {
    if (buf_len < GPTG_LBA2_OFFSET + GPTG_SECTOR_SIZE) return 0;
    const uint8_t *hdr = buf + GPTG_LBA1_OFFSET;
    uint64_t first_usable = gpt_rd64(hdr + 40);
    uint64_t last_usable  = gpt_rd64(hdr + 48);
    if (first_usable < 6ULL || first_usable > last_usable) return 0;
    if (last_usable >= (UINT64_MAX / (uint64_t)GPTG_SECTOR_SIZE) - 1ULL) return 0;
    if (use_lba < 2ULL || use_lba > (buf_len / GPTG_SECTOR_SIZE)) return 0;
    if ((uint64_t)npe * 128ULL > buf_len - use_lba * GPTG_SECTOR_SIZE) return 0;

    const uint8_t *entries = buf + (size_t)(use_lba * GPTG_SECTOR_SIZE);
    uint64_t starts[128];
    uint64_t ends[128];
    uint32_t cnt = 0U;
    if (npe > 128U) return 0;
    for (uint32_t e = 0; e < npe; e++) {
        const uint8_t *ent = entries + (size_t)e * 128U;
        int type_nonzero = 0;
        for (int b = 0; b < 16; b++) {
            if (ent[b] != 0) { type_nonzero = 1; break; }
        }
        if (!type_nonzero) continue;
        uint64_t p_first = gpt_rd64(ent + 32);
        uint64_t p_last  = gpt_rd64(ent + 40);
        if (p_first < first_usable || p_last < p_first || p_last > last_usable) return 0;
        for (uint32_t j = 0; j < cnt; j++) {
            if (!(p_last < starts[j] || p_first > ends[j])) return 0;
        }
        starts[cnt] = p_first;
        ends[cnt] = p_last;
        cnt++;
    }
    return 1;
}

static int is_sheng_lun0_snapshot(void) {
    uint64_t use_lba = 0ULL;
    uint32_t npe = 0U;
    if (!validate_lun0_gpt_buffer(g_buf, sizeof(g_buf), &use_lba, &npe)) return 0;
    if (!validate_gpt_entries_strict(g_buf, sizeof(g_buf), use_lba, npe)) return 0;

    int has_main = 0;
    uint32_t meta_mask = 0U;
    const uint8_t *entries = g_buf + (size_t)(use_lba * GPTG_SECTOR_SIZE);
    for (uint32_t e = 0; e < npe; e++) {
        const uint8_t *ent = entries + (size_t)e * 128U;
        int type_nonzero = 0;
        for (int b = 0; b < 16; b++) {
            if (ent[b] != 0) { type_nonzero = 1; break; }
        }
        if (!type_nonzero) continue;

        if (gpt_entry_name_eq_ascii_ci(ent, "super") ||
            gpt_entry_name_eq_ascii_ci(ent, "userdata") ||
            gpt_entry_name_eq_ascii_ci(ent, "win11")) {
            has_main = 1;
        }
        if (gpt_entry_name_eq_ascii_ci(ent, "metadata")) meta_mask |= (1U << 0);
        if (gpt_entry_name_eq_ascii_ci(ent, "persist"))  meta_mask |= (1U << 1);
        if (gpt_entry_name_eq_ascii_ci(ent, "rescue"))   meta_mask |= (1U << 2);
        if (gpt_entry_name_eq_ascii_ci(ent, "switch"))   meta_mask |= (1U << 3);
        if (gpt_entry_name_eq_ascii_ci(ent, "devinfo"))  meta_mask |= (1U << 4);
        if (gpt_entry_name_eq_ascii_ci(ent, "winesp"))   meta_mask |= (1U << 5);
        if (gpt_entry_name_eq_ascii_ci(ent, "winstage")) meta_mask |= (1U << 6);
    }
    uint32_t meta_cnt = 0U;
    for (uint32_t bit = 0; bit < 7U; bit++) {
        if (meta_mask & (1U << bit)) meta_cnt++;
    }
    return has_main && meta_cnt >= 2U;
}

static int check_and_fix_drive(uint32_t idx, int require_lun0) {
    WCHAR path[32];
    format_phys_drive(path, 32, idx);

    /* Open READ-ONLY first and strictly require BusTypeUfs (19) before ever opening for write. */
    HANDLE hr = CreateFileW(
        path, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        (void *)0, OPEN_EXISTING,
        FILE_FLAG_NO_BUFFERING,
        (void *)0);
    if (hr == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (!require_lun0 && is_missing_device(err)) return 0;
        print_str("[GPT] PhysicalDrive");
        print_u64(idx);
        print_str(" OPEN FAILED err=");
        print_u64(err);
        print_str("\r\n");
        return -1;
    }
    int bus = query_ufs_bus(hr);
    if (bus != 1) {
        CloseHandle(hr);
        if (bus == 0 && !require_lun0) return 0;
        print_str("[GPT] PhysicalDrive");
        print_u64(idx);
        print_str(" UFS BUS VERIFICATION FAILED\r\n");
        return -1;
    }
    DWORD got = 0;
    BOOL rd_ok = ReadFile(hr, g_buf, sizeof(g_buf), &got, (void *)0);
    DWORD rd_err = rd_ok ? 0U : GetLastError();
    CloseHandle(hr);
    if (!rd_ok || got < sizeof(g_buf)) {
        print_str("[GPT] PhysicalDrive");
        print_u64(idx);
        print_str(" (UFS): READ FAILED got=");
        print_u64(got);
        print_str(" err=");
        print_u64(rd_err);
        print_str("\r\n");
        return -1;
    }

    if (require_lun0 && !is_sheng_lun0_snapshot()) {
        print_str("[GPT] Target is not a verified sheng LUN 0\r\n");
        return -1;
    }
    uint8_t *hdr = g_buf + GPTG_LBA1_OFFSET;
    uint64_t guid_lo = gpt_rd64(hdr + 56), guid_hi = gpt_rd64(hdr + 64);
    /* Raw non-GPT UFS LUNs have no "EFI PART" signature at LBA 1 AND no protective GPT MBR (0xEE) at LBA 0. */
    if (hdr[0] != 'E' || hdr[1] != 'F' || hdr[2] != 'I' || hdr[3] != ' ' ||
        hdr[4] != 'P' || hdr[5] != 'A' || hdr[6] != 'R' || hdr[7] != 'T') {
        int has_gpt_pmbr = 0;
        if (g_buf[510] == 0x55U && g_buf[511] == 0xAAU) {
            for (int p = 0; p < 4; p++) {
                if (g_buf[446 + p * 16 + 4] == 0xEEU) {
                    has_gpt_pmbr = 1;
                    break;
                }
            }
        }
        if (has_gpt_pmbr) {
            print_str("[GPT] PhysicalDrive");
            print_u64(idx);
            print_str(" (UFS): PROTECTIVE MBR PRESENT BUT LBA1 EFI PART SIGNATURE MISSING/CORRUPT\r\n");
            return -1;
        }
        return 0;
    }

    uint32_t arr_bytes = 0U, pecrc = 0U;
    uint64_t pelba = 0ULL;
    if (!gpt_guard_header_precheck(hdr, &arr_bytes, &pecrc, &pelba) || !verify_gpt_header_crc32(hdr)) {
        print_str("[GPT] PhysicalDrive");
        print_u64(idx);
        print_str(" (UFS): INVALID GPT HEADER/CRC\r\n");
        return -1;
    }
    g_ufs_gpt_checked++;
    uint32_t npe = gpt_rd32(hdr + 80);
    uint32_t crc_at_2 = gpt_crc32_ieee(g_buf + GPTG_LBA2_OFFSET, arr_bytes);

    print_str("[GPT] PhysicalDrive");
    print_u64(idx);
    print_str(" (UFS): pelba=");
    print_u64(pelba);
    print_str(" npe=");
    print_u64(npe);
    print_str(" crc_at_2=");
    print_hex32(crc_at_2);
    print_str(" hdr_pecrc=");
    print_hex32(pecrc);

    uint64_t old_pelba = 0ULL;
    uint32_t new_hcrc = 0U;
    if (!gpt_guard_init_and_check_boot(g_buf, &g_tmp_cache, &old_pelba, &new_hcrc)) {
        if (pelba == 2ULL && crc_at_2 == pecrc) {
            if (!validate_gpt_entries_strict(g_buf, sizeof(g_buf), 2ULL, npe)) {
                print_str(" -> CORRUPT/OVERLAPPING GPT ENTRIES\r\n");
                return -1;
            }
            print_str(" -> OK\r\n");
            return 0;
        }
        print_str(" -> UNRECOVERABLE GPT ENTRY CRC MISMATCH\r\n");
        return -1;
    }
    if (!validate_gpt_entries_strict(g_buf, sizeof(g_buf), 2ULL, npe)) {
        print_str(" -> REFUSING REPAIR (CORRUPT/OVERLAPPING GPT ENTRIES)\r\n");
        return -1;
    }

    /* Re-open UFS disk read/write, re-verify BusTypeUfs & GPT, then commit LBA 1 fix. */
    HANDLE hw = CreateFileW(
        path, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        (void *)0, OPEN_EXISTING,
        FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH,
        (void *)0);
    if (hw == INVALID_HANDLE_VALUE) {
        DWORD open_err = GetLastError();
        print_str(" -> OPEN WRITE FAILED err=");
        print_u64(open_err);
        print_str("\r\n");
        return -1;
    }
    got = 0;
    if (query_ufs_bus(hw) != 1 || !ReadFile(hw, g_buf, sizeof(g_buf), &got, (void *)0) || got < sizeof(g_buf)) {
        DWORD e = GetLastError();
        CloseHandle(hw);
        print_str(" -> REVERIFY READ FAILED err=");
        print_u64(e);
        print_str("\r\n");
        return -1;
    }
    if (require_lun0 && (!is_sheng_lun0_snapshot() ||
        gpt_rd64(hdr + 56) != guid_lo || gpt_rd64(hdr + 64) != guid_hi)) {
        CloseHandle(hw);
        print_str(" -> TARGET CHANGED ON REOPEN\r\n");
        return -1;
    }
    uint32_t arr2 = 0U, pecrc2 = 0U;
    uint64_t pelba2 = 0ULL;
    if (!gpt_guard_header_precheck(g_buf + GPTG_LBA1_OFFSET, &arr2, &pecrc2, &pelba2) ||
        !verify_gpt_header_crc32(g_buf + GPTG_LBA1_OFFSET)) {
        CloseHandle(hw);
        print_str(" -> REVERIFY INVALID GPT HEADER/CRC\r\n");
        return -1;
    }
    uint32_t npe2 = gpt_rd32(g_buf + GPTG_LBA1_OFFSET + 80);
    if (!validate_gpt_entries_strict(g_buf, sizeof(g_buf), 2ULL, npe2)) {
        CloseHandle(hw);
        print_str(" -> REVERIFY CORRUPT/OVERLAPPING GPT ENTRIES\r\n");
        return -1;
    }
    if (!gpt_guard_init_and_check_boot(g_buf, &g_tmp_cache, &old_pelba, &new_hcrc)) {
        uint32_t crc2_now = gpt_crc32_ieee(g_buf + GPTG_LBA2_OFFSET, arr2);
        CloseHandle(hw);
        if (pelba2 == 2ULL && crc2_now == pecrc2) {
            print_str(" -> OK (already clean)\r\n");
            return 0;
        }
        print_str(" -> REVERIFY FAILED\r\n");
        return -1;
    }

    LARGE_INTEGER off = GPTG_LBA1_OFFSET;
    DWORD written = 0;
    if (SetFilePointerEx(hw, off, (void *)0, FILE_BEGIN) &&
        WriteFile(hw, g_buf + GPTG_LBA1_OFFSET, GPTG_SECTOR_SIZE, &written, (void *)0) && written == GPTG_SECTOR_SIZE) {
        if (!FlushFileBuffers(hw)) {
            DWORD ferr = GetLastError();
            print_str(" -> FLUSH FAILED err=");
            print_u64(ferr);
            print_str("\r\n");
            CloseHandle(hw);
            return -1;
        }
        if (require_lun0) {
            got = 0;
            if (!SetFilePointerEx(hw, 0, (void *)0, FILE_BEGIN) ||
                !ReadFile(hw, g_buf, sizeof(g_buf), &got, (void *)0) || got != sizeof(g_buf) ||
                !is_sheng_lun0_snapshot() || gpt_rd64(hdr + 72) != 2ULL ||
                gpt_rd32(hdr + 16) != new_hcrc || gpt_rd32(hdr + 88) != pecrc2 ||
                gpt_rd64(hdr + 56) != guid_lo || gpt_rd64(hdr + 64) != guid_hi) {
                print_str(" -> TARGET REPAIR READBACK FAILED\r\n");
                CloseHandle(hw);
                return -1;
            }
        }
        print_str(" -> FIXED (pelba->2, hcrc=");
        print_hex32(new_hcrc);
        print_str(")\r\n");
        CloseHandle(hw);
        return 1;
    } else {
        print_str(" -> WRITE FAILED err=");
        print_u64(GetLastError());
        print_str("\r\n");
        CloseHandle(hw);
        return -1;
    }
}

static int cmdline_find_flag_arg(const WCHAR *cmd, const char *flag, WCHAR *out_arg, size_t out_cap) {
    for (int i = 0; cmd[i]; i++) {
        int j = 0;
        while (flag[j] && cmd[i + j] == (WCHAR)(uint8_t)flag[j]) j++;
        if (flag[j] == 0) {
            WCHAR next = cmd[i + j];
            if (next == 0 || next == L' ' || next == L'\t' || next == L'"') {
                if (out_arg && out_cap > 0) {
                    out_arg[0] = 0;
                    int k = i + j;
                    while (cmd[k] == L' ' || cmd[k] == L'\t') k++;
                    int quoted = 0;
                    if (cmd[k] == L'"') { quoted = 1; k++; }
                    size_t o = 0;
                    while (cmd[k] && o + 1 < out_cap) {
                        if (quoted) {
                            if (cmd[k] == L'"') break;
                        } else {
                            if (cmd[k] == L' ' || cmd[k] == L'\t') break;
                        }
                        out_arg[o++] = cmd[k++];
                    }
                    out_arg[o] = 0;
                }
                return 1;
            }
        }
    }
    return 0;
}

static int parse_u32_wstr(const WCHAR *s, uint32_t *out) {
    if (!s || !s[0]) return 0;
    uint64_t v = 0;
    for (int i = 0; s[i]; i++) {
        if (s[i] < L'0' || s[i] > L'9') return 0;
        v = v * 10ULL + (uint64_t)(s[i] - L'0');
        if (v > 0xFFFFFFFFULL) return 0;
    }
    *out = (uint32_t)v;
    return 1;
}

/* 1 = UFS, 0 = other bus, -1 = indeterminate. */
static int query_ufs_bus(HANDLE h) {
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
        return -1;
    }
    /* STORAGE_DEVICE_DESCRIPTOR.BusType is at byte offset 28 (DWORD) on Windows ARM64 */
    if (ret < 32U) return -1;
    uint32_t bus_type = gpt_rd32(out + 28);
    if (bus_type == 0U) return -1;
    return (bus_type == BUS_TYPE_UFS) ? 1 : 0;
}

/* 1 = mapped, 0 = absent, -1 = indeterminate. */
static int query_volume_disk_part(WCHAR letter, uint32_t *out_disk, uint32_t *out_part) {
    if (letter >= L'a' && letter <= L'z') letter = (WCHAR)(letter - L'a' + L'A');
    if (letter < L'A' || letter > L'Z') return -1;
    WCHAR vpath[8];
    vpath[0] = L'\\'; vpath[1] = L'\\'; vpath[2] = L'.'; vpath[3] = L'\\';
    vpath[4] = letter; vpath[5] = L':'; vpath[6] = 0;
    HANDLE h = CreateFileW(vpath, 0U, FILE_SHARE_READ | FILE_SHARE_WRITE, (void *)0, OPEN_EXISTING, 0U, (void *)0);
    if (h == INVALID_HANDLE_VALUE) return is_absent_or_unready_device(GetLastError()) ? 0 : -1;
    STORAGE_DEVICE_NUMBER_MIN sdn;
    sdn.DeviceType = 0U;
    sdn.DeviceNumber = 0xFFFFFFFFU;
    sdn.PartitionNumber = 0U;
    DWORD ret = 0;
    BOOL ok = DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, (void *)0, 0U, &sdn, sizeof(sdn), &ret, (void *)0);
    DWORD ioctl_err = ok ? 0U : GetLastError();
    CloseHandle(h);
    if (!ok) {
        return is_non_disk_volume_error(ioctl_err) ? 0 : -1;
    }
    if (ret < sizeof(sdn) || sdn.DeviceNumber == 0xFFFFFFFFU) return -1;
    *out_disk = sdn.DeviceNumber;
    *out_part = sdn.PartitionNumber;
    return 1;
}

static int find_vol_for_disk_part(uint32_t target_disk, uint32_t target_part, WCHAR *out_letter) {
    int matches = 0;
    WCHAR found = 0;
    for (WCHAR ch = L'A'; ch <= L'Z'; ch++) {
        if (ch == L'X') continue; /* WinPE RAM disk */
        uint32_t d = 0, p = 0;
        int status = query_volume_disk_part(ch, &d, &p);
        if (status < 0) return 1;
        if (status == 1 && d == target_disk && p == target_part) {
            found = ch;
            matches++;
        }
    }
    if (matches == 0) return 2;
    if (matches != 1) return 1;
    *out_letter = found;
    return 0;
}

static int find_lun0_disk_index(void) {
    /*
     * Identify Xiaomi Pad 6S Pro (sheng) internal UFS LUN 0 strictly by validating:
     *   1. BusType == BusTypeUfs (19) via IOCTL_STORAGE_QUERY_PROPERTY (rejects all USB/NVMe/SATA)
     *   2. Valid 4K GPT header AND verified LBA 2..5 PartitionEntryArrayCRC32
     *   3. >= 50 GiB usable LBAs (last_usable >= 13,107,200)
     *   4. Allocated (non-zero TypeGUID, valid LBA bounds) authentic sheng LUN 0 partition names:
     *      >= 1 primary data partition (super/userdata/win11) AND >= 2 distinct sheng metadata/boot
     *      partitions (metadata/persist/rescue/switch/devinfo/winesp/winstage)
     *   5. Strict uniqueness across PhysicalDrive0..15 (refuses ambiguous multi-match)
     */
    int matched_idx = -1;
    int match_count = 0;
    for (uint32_t idx = 0; idx < 16U; idx++) {
        WCHAR path[32];
        format_phys_drive(path, 32, idx);

        HANDLE h = CreateFileW(
            path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            (void *)0, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, (void *)0);
        if (h == INVALID_HANDLE_VALUE) {
            if (is_absent_or_unready_device(GetLastError())) continue;
            return -1;
        }
        int bus = query_ufs_bus(h);
        DWORD got = 0;
        int ok = bus == 1 && ReadFile(h, g_buf, sizeof(g_buf), &got, (void *)0) && got >= sizeof(g_buf);
        CloseHandle(h);
        if (bus == 0) continue;
        if (!ok) return -1;

        if (is_sheng_lun0_snapshot()) {
            matched_idx = (int)idx;
            match_count++;
        }
    }
    return (match_count == 1) ? matched_idx : -1;
}

static int wstr_eq_ascii_ci(const WCHAR *w, const char *a) {
    size_t i = 0;
    while (w[i] && a[i]) {
        WCHAR c1 = w[i];
        char c2 = a[i];
        if (c1 >= L'A' && c1 <= L'Z') c1 = (WCHAR)(c1 - L'A' + L'a');
        if (c2 >= 'A' && c2 <= 'Z') c2 = (char)(c2 - 'A' + 'a');
        if (c1 != (WCHAR)(uint8_t)c2) return 0;
        i++;
    }
    return (w[i] == 0 && a[i] == 0) ? 1 : 0;
}

/* Legacy single-boot staging labels are valid only in raw GPT slot 28. */
static int is_single_stage(const uint8_t *entries, const uint8_t *ent) {
    return ent == entries + 27U * 128U &&
           (gpt_entry_name_eq_ascii_ci(ent, "super") ||
            gpt_entry_name_eq_ascii_ci(ent, "single_winstage") ||
            gpt_entry_name_eq_ascii_ci(ent, "winstage"));
}

/*
 * Verify that Windows DiskPart partition `target_part` on UFS `target_disk`
 * resolves uniquely via IOCTL_DISK_GET_DRIVE_LAYOUT_EX to an exact (StartingOffset, PartitionLength)
 * matching a unique allocated raw 4K GPT entry whose name and byte size match the explicit
 * mode-specific sheng partition role:
 *   dual-win     : win11 / win / windows (>= 16 GiB)
 *   dual-esp     : winesp / esp (32 MiB .. 2 GiB)
 *   dual-stage   : winstage (128 MiB .. 16 GiB)
 *   single-win   : userdata (>= 16 GiB)
 *   single-esp   : rescue (32 MiB .. 2 GiB)
 *   single-stage : super / single_winstage / winstage in slot 28 (128 MiB .. 16 GiB)
 */
static int verify_ufs_partition_role(uint32_t target_disk, uint32_t target_part, const WCHAR *role) {
    if (target_disk >= 16U || target_part == 0U || !role) return 0;
    WCHAR path[32];
    format_phys_drive(path, 32, target_disk);

    HANDLE h = CreateFileW(
        path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        (void *)0, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, (void *)0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int is_ufs = query_ufs_bus(h) == 1;
    DWORD layout_ret = 0;
    BOOL layout_ok = is_ufs && DeviceIoControl(
        h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX,
        (void *)0, 0U, g_layout_buf, sizeof(g_layout_buf), &layout_ret, (void *)0);
    DWORD got = 0;
    int rd_ok = is_ufs && layout_ok &&
        (ReadFile(h, g_buf, sizeof(g_buf), &got, (void *)0) && got >= sizeof(g_buf));
    CloseHandle(h);
    if (!rd_ok) return 0;

    /* 1. Resolve exact Windows PartitionNumber -> (StartingOffset, PartitionLength) */
    if (layout_ret < 48U) return 0;
    if (gpt_rd32(g_layout_buf + 0) != PARTITION_STYLE_GPT) return 0;
    uint32_t part_count = gpt_rd32(g_layout_buf + 4);
    if (part_count == 0U || part_count > 140U) return 0;
    if (48U + part_count * 144U > layout_ret) return 0;

    int layout_matches = 0;
    uint64_t win_start_bytes = 0ULL;
    uint64_t win_len_bytes = 0ULL;
    for (uint32_t i = 0; i < part_count; i++) {
        const uint8_t *pe = g_layout_buf + 48U + (size_t)i * 144U;
        uint32_t style = gpt_rd32(pe + 0);
        uint64_t start_off = gpt_rd64(pe + 8);
        uint64_t part_len = gpt_rd64(pe + 16);
        uint32_t part_num = gpt_rd32(pe + 24);
        if (style == PARTITION_STYLE_GPT && part_num == target_part && part_len > 0ULL) {
            win_start_bytes = start_off;
            win_len_bytes = part_len;
            layout_matches++;
        }
    }
    if (layout_matches != 1) return 0;
    if ((win_start_bytes & 4095ULL) != 0ULL || (win_len_bytes & 4095ULL) != 0ULL || win_len_bytes < 4096ULL) {
        return 0;
    }
    uint64_t win_first_lba = win_start_bytes / (uint64_t)GPTG_SECTOR_SIZE;
    uint64_t win_lba_cnt   = win_len_bytes / (uint64_t)GPTG_SECTOR_SIZE;
    if (win_first_lba < 6ULL || win_lba_cnt == 0ULL) return 0;
    uint64_t win_last_lba  = win_first_lba + win_lba_cnt - 1ULL;
    if (win_last_lba < win_first_lba) return 0;

    /* 2. Cross-check against validated raw 4K UFS GPT entry with identical exact LBA span */
    uint64_t use_lba = 0ULL;
    uint32_t npe = 0U;
    if (!validate_lun0_gpt_buffer(g_buf, sizeof(g_buf), &use_lba, &npe)) return 0;
    if (!validate_gpt_entries_strict(g_buf, sizeof(g_buf), use_lba, npe)) return 0;

    const uint8_t *hdr = g_buf + GPTG_LBA1_OFFSET;
    uint64_t first_usable = gpt_rd64(hdr + 40);
    uint64_t last_usable  = gpt_rd64(hdr + 48);
    if (win_first_lba < first_usable || win_last_lba > last_usable) return 0;
    const uint8_t *entries = g_buf + (size_t)(use_lba * GPTG_SECTOR_SIZE);

    const uint8_t *matched_ent = (const uint8_t *)0;
    int gpt_matches = 0;
    for (uint32_t e = 0; e < npe; e++) {
        const uint8_t *ent = entries + (size_t)e * 128U;
        int type_nonzero = 0;
        for (int b = 0; b < 16; b++) {
            if (ent[b] != 0) { type_nonzero = 1; break; }
        }
        if (!type_nonzero) continue;
        uint64_t p_first = gpt_rd64(ent + 32);
        uint64_t p_last  = gpt_rd64(ent + 40);
        /* Fail closed on any malformed allocated GPT entry or any partial overlap with target span. */
        if (p_first < first_usable || p_last < p_first || p_last > last_usable) return 0;
        if (p_first == win_first_lba && p_last == win_last_lba) {
            matched_ent = ent;
            gpt_matches++;
        } else if (!(p_last < win_first_lba || p_first > win_last_lba)) {
            return 0;
        }
    }
    if (gpt_matches != 1 || !matched_ent) return 0;

    uint64_t bytes = win_len_bytes;
    if (wstr_eq_ascii_ci(role, "dual-win")) {
        int name_ok = gpt_entry_name_eq_ascii_ci(matched_ent, "win11") ||
                      gpt_entry_name_eq_ascii_ci(matched_ent, "win") ||
                      gpt_entry_name_eq_ascii_ci(matched_ent, "windows");
        return (name_ok && bytes >= (16ULL * 1024ULL * 1024ULL * 1024ULL)) ? 1 : 0;
    }
    if (wstr_eq_ascii_ci(role, "dual-esp")) {
        int name_ok = gpt_entry_name_eq_ascii_ci(matched_ent, "winesp") ||
                      gpt_entry_name_eq_ascii_ci(matched_ent, "esp");
        return (name_ok && bytes >= (32ULL * 1024ULL * 1024ULL) && bytes <= (2ULL * 1024ULL * 1024ULL * 1024ULL)) ? 1 : 0;
    }
    if (wstr_eq_ascii_ci(role, "dual-stage")) {
        int name_ok = gpt_entry_name_eq_ascii_ci(matched_ent, "winstage");
        return (name_ok && bytes >= (128ULL * 1024ULL * 1024ULL) && bytes <= (16ULL * 1024ULL * 1024ULL * 1024ULL)) ? 1 : 0;
    }
    if (wstr_eq_ascii_ci(role, "single-win")) {
        int name_ok = gpt_entry_name_eq_ascii_ci(matched_ent, "userdata");
        return (name_ok && bytes >= (16ULL * 1024ULL * 1024ULL * 1024ULL)) ? 1 : 0;
    }
    if (wstr_eq_ascii_ci(role, "single-esp")) {
        int name_ok = gpt_entry_name_eq_ascii_ci(matched_ent, "rescue");
        return (name_ok && bytes >= (32ULL * 1024ULL * 1024ULL) && bytes <= (2ULL * 1024ULL * 1024ULL * 1024ULL)) ? 1 : 0;
    }
    if (wstr_eq_ascii_ci(role, "single-stage")) {
        int name_ok = target_part == 28U && is_single_stage(entries, matched_ent);
        return (name_ok && bytes >= (128ULL * 1024ULL * 1024ULL) && bytes <= (16ULL * 1024ULL * 1024ULL * 1024ULL)) ? 1 : 0;
    }
    return 0;
}

/*
 * Atomically verify from ONE validated raw 4K UFS LUN 0 GPT + IOCTL_DISK_GET_DRIVE_LAYOUT_EX
 * snapshot that `target_disk` has a confirmed SharkyWoA Single-Boot Windows layout:
 *   - UFS bus + valid 4K GPT header & strictly valid non-overlapping GPT entries
 *   - Windows PartitionNumber 27 == GPT 'rescue'   (32 MiB .. 2 GiB)
 *   - Windows PartitionNumber 28 == GPT staging slot 28    (128 MiB .. 16 GiB)
 *   - Windows PartitionNumber 29 == GPT 'userdata' (>= 16 GiB)
 *   - ZERO allocated GPT entries named win11/win/windows/winesp/esp or winstage outside slot 28,
 *     and ZERO Windows partitions > 29 (conclusively proving Dual-Boot is absent).
 */
static int verify_ufs_single_boot_layout(uint32_t target_disk) {
    if (target_disk >= 16U) return 0;
    WCHAR path[32];
    format_phys_drive(path, 32, target_disk);

    HANDLE h = CreateFileW(
        path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        (void *)0, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, (void *)0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int is_ufs = query_ufs_bus(h) == 1;
    DWORD layout_ret = 0;
    BOOL layout_ok = is_ufs && DeviceIoControl(
        h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX,
        (void *)0, 0U, g_layout_buf, sizeof(g_layout_buf), &layout_ret, (void *)0);
    DWORD got = 0;
    int rd_ok = is_ufs && layout_ok &&
        (ReadFile(h, g_buf, sizeof(g_buf), &got, (void *)0) && got >= sizeof(g_buf));
    CloseHandle(h);
    if (!rd_ok) return 0;

    if (layout_ret < 48U) return 0;
    if (gpt_rd32(g_layout_buf + 0) != PARTITION_STYLE_GPT) return 0;
    uint32_t part_count = gpt_rd32(g_layout_buf + 4);
    if (part_count == 0U || part_count > 140U) return 0;
    if (48U + part_count * 144U > layout_ret) return 0;

    uint64_t p_start[3] = {0ULL, 0ULL, 0ULL}; /* parts 27, 28, 29 */
    uint64_t p_len[3]   = {0ULL, 0ULL, 0ULL};
    int p_seen[3]       = {0, 0, 0};
    uint32_t win_part_count = 0U;
    for (uint32_t i = 0; i < part_count; i++) {
        const uint8_t *pe = g_layout_buf + 48U + (size_t)i * 144U;
        uint32_t style = gpt_rd32(pe + 0);
        uint64_t start_off = gpt_rd64(pe + 8);
        uint64_t part_len = gpt_rd64(pe + 16);
        uint32_t part_num = gpt_rd32(pe + 24);
        if (style != PARTITION_STYLE_GPT || part_len == 0ULL) continue;
        if (part_num == 0U || part_num > 29U) return 0; /* Any Dual-Boot/extra partition > 29 disqualifies Single-Boot */
        win_part_count++;
        if (part_num >= 27U && part_num <= 29U) {
            uint32_t idx = part_num - 27U;
            p_start[idx] = start_off;
            p_len[idx] = part_len;
            p_seen[idx]++;
        }
    }
    for (int k = 0; k < 3; k++) {
        if (p_seen[k] != 1) return 0;
        if ((p_start[k] & 4095ULL) != 0ULL || (p_len[k] & 4095ULL) != 0ULL || p_len[k] < 4096ULL) return 0;
    }

    uint64_t use_lba = 0ULL;
    uint32_t npe = 0U;
    if (!validate_lun0_gpt_buffer(g_buf, sizeof(g_buf), &use_lba, &npe)) return 0;
    if (!validate_gpt_entries_strict(g_buf, sizeof(g_buf), use_lba, npe)) return 0;

    const uint8_t *hdr = g_buf + GPTG_LBA1_OFFSET;
    uint64_t first_usable = gpt_rd64(hdr + 40);
    uint64_t last_usable  = gpt_rd64(hdr + 48);
    const uint8_t *entries = g_buf + (size_t)(use_lba * GPTG_SECTOR_SIZE);

    int gpt_matched[3] = {0, 0, 0};
    uint32_t gpt_alloc_count = 0U;
    for (uint32_t e = 0; e < npe; e++) {
        const uint8_t *ent = entries + (size_t)e * 128U;
        int type_nonzero = 0;
        for (int b = 0; b < 16; b++) {
            if (ent[b] != 0) { type_nonzero = 1; break; }
        }
        if (!type_nonzero) continue;
        /* Reject ANY allocated raw GPT entry beyond slot 29 (1-based > 29) regardless of name */
        if (e >= 29U) return 0;
        gpt_alloc_count++;
        uint64_t f_lba = gpt_rd64(ent + 32);
        uint64_t l_lba = gpt_rd64(ent + 40);
        if (f_lba < first_usable || l_lba < f_lba || l_lba > last_usable) return 0;
        /* Conclusively verify zero Dual-Boot Windows partitions exist anywhere in the GPT */
        if (gpt_entry_name_eq_ascii_ci(ent, "win11") ||
            gpt_entry_name_eq_ascii_ci(ent, "win") ||
            gpt_entry_name_eq_ascii_ci(ent, "windows") ||
            gpt_entry_name_eq_ascii_ci(ent, "winesp") ||
            gpt_entry_name_eq_ascii_ci(ent, "esp") ||
            (gpt_entry_name_eq_ascii_ci(ent, "winstage") && !is_single_stage(entries, ent))) {
            return 0;
        }
        for (int k = 0; k < 3; k++) {
            uint64_t wf = p_start[k] / (uint64_t)GPTG_SECTOR_SIZE;
            uint64_t wl = wf + (p_len[k] / (uint64_t)GPTG_SECTOR_SIZE) - 1ULL;
            if (f_lba == wf && l_lba == wl) {
                uint64_t bytes = p_len[k];
                if (k == 0 && gpt_entry_name_eq_ascii_ci(ent, "rescue") &&
                    bytes >= (32ULL * 1024ULL * 1024ULL) && bytes <= (2ULL * 1024ULL * 1024ULL * 1024ULL)) {
                    gpt_matched[0]++;
                } else if (k == 1 && is_single_stage(entries, ent) &&
                    bytes >= (128ULL * 1024ULL * 1024ULL) && bytes <= (16ULL * 1024ULL * 1024ULL * 1024ULL)) {
                    gpt_matched[1]++;
                } else if (k == 2 && gpt_entry_name_eq_ascii_ci(ent, "userdata") &&
                    bytes >= (16ULL * 1024ULL * 1024ULL * 1024ULL)) {
                    gpt_matched[2]++;
                } else {
                    return 0;
                }
            }
        }
    }
    /* Require exact agreement between Windows layout partition count and raw 4K GPT allocated count */
    return (gpt_alloc_count == win_part_count && gpt_alloc_count <= 29U &&
            gpt_matched[0] == 1 && gpt_matched[1] == 1 && gpt_matched[2] == 1) ? 1 : 0;
}

static int reg_set_dword(HKEY hk, const char *name_ascii, DWORD val) {
    WCHAR name[64];
    name[0] = 0;
    wappend_ascii(name, 64, name_ascii);
    return (RegSetValueExW(hk, name, 0, REG_DWORD, (const uint8_t *)&val, sizeof(val)) == ERROR_SUCCESS) ? 1 : 0;
}

static int reg_set_str(HKEY hk, const char *name_ascii, DWORD type, const char *val_ascii) {
    WCHAR name[64], val[256];
    name[0] = 0; val[0] = 0;
    wappend_ascii(name, 64, name_ascii);
    wappend_ascii(val, 256, val_ascii);
    DWORD bytes = (DWORD)((wlen_u16(val) + 1U) * sizeof(WCHAR));
    return (RegSetValueExW(hk, name, 0, type, (const uint8_t *)val, bytes) == ERROR_SUCCESS) ? 1 : 0;
}

static void print_msz(const WCHAR *msz, uint32_t wchars) {
    print_str("[");
    uint32_t i = 0;
    int first = 1;
    while (i < wchars && msz[i] != 0) {
        if (!first) print_str(", ");
        first = 0;
        print_wstr_ascii(msz + i);
        while (i < wchars && msz[i] != 0) i++;
        if (i < wchars) i++;
    }
    print_str("]");
}

static int configure_filter(const WCHAR *raw_subkey, int remove_only) {
    /* Normalize optional "HKLM\" prefix */
    const WCHAR *subkey = raw_subkey;
    if (subkey[0] == 0) {
        static const WCHAR kDef[] = L"SYSTEM\\CurrentControlSet";
        subkey = kDef;
    } else if ((subkey[0] == L'H' || subkey[0] == L'h') &&
               (subkey[1] == L'K' || subkey[1] == L'k') &&
               (subkey[2] == L'L' || subkey[2] == L'l') &&
               (subkey[3] == L'M' || subkey[3] == L'm') &&
               subkey[4] == L'\\') {
        subkey += 5;
    }

    if (!remove_only) {
        WCHAR svc_path[256];
        svc_path[0] = 0;
        wappend_wstr(svc_path, 256, subkey);
        wappend_ascii(svc_path, 256, "\\Services\\WinShengGptGuard");
        HKEY hSvc = (HKEY)0;
        DWORD disp = 0;
        LONG rc = RegCreateKeyExW(HKEY_LOCAL_MACHINE, svc_path, 0, (WCHAR *)0, 0, KEY_ALL_ACCESS, (void *)0, &hSvc, &disp);
        if (rc != ERROR_SUCCESS) {
            print_str("[ERROR] RegCreateKeyExW(Services\\WinShengGptGuard) failed rc=");
            print_u64((uint64_t)(uint32_t)rc);
            print_str("\r\n");
            return 1;
        }
        int ok = reg_set_dword(hSvc, "Type", 1U)
              && reg_set_dword(hSvc, "Start", 0U)
              && reg_set_dword(hSvc, "ErrorControl", 1U)
              && reg_set_str(hSvc, "Group", REG_SZ, "Filter")
              && reg_set_str(hSvc, "ImagePath", REG_EXPAND_SZ, "System32\\drivers\\WinShengGptGuard.sys")
              && reg_set_str(hSvc, "DisplayName", REG_SZ, "WinSheng UFS GPT Guard Disk Class Upper Filter");
        RegCloseKey(hSvc);
        if (!ok) {
            print_str("[ERROR] Failed writing Services\\WinShengGptGuard values\r\n");
            return 1;
        }
        print_str("[OK] Configured boot-start service HKLM\\");
        print_wstr_ascii(svc_path);
        print_str(" (Start=0, Type=1, ErrorControl=1)\r\n");
    }

    WCHAR cls_path[256];
    cls_path[0] = 0;
    wappend_wstr(cls_path, 256, subkey);
    wappend_ascii(cls_path, 256, "\\Control\\Class\\{4d36e967-e325-11ce-bfc1-08002be10318}");

    HKEY hCls = (HKEY)0;
    LONG rc = RegOpenKeyExW(HKEY_LOCAL_MACHINE, cls_path, 0, KEY_READ | KEY_WRITE, &hCls);
    if (rc != ERROR_SUCCESS) {
        print_str("[ERROR] RegOpenKeyExW(DiskDrive Class) failed rc=");
        print_u64((uint64_t)(uint32_t)rc);
        print_str(" key=HKLM\\");
        print_wstr_ascii(cls_path);
        print_str("\r\n");
        return 1;
    }

    static const WCHAR kUpperFilters[] = L"UpperFilters";
    DWORD type = 0;
    DWORD cb = sizeof(g_msz_in);
    uint32_t in_wchars = 0U;
    rc = RegQueryValueExW(hCls, kUpperFilters, (DWORD *)0, &type, (uint8_t *)g_msz_in, &cb);
    if (rc == ERROR_SUCCESS && type == REG_MULTI_SZ) {
        in_wchars = cb / (DWORD)sizeof(WCHAR);
    } else if (rc == ERROR_FILE_NOT_FOUND) {
        in_wchars = 0U;
    } else {
        print_str("[ERROR] RegQueryValueExW(UpperFilters) failed rc=");
        print_u64((uint64_t)(uint32_t)rc);
        print_str(" type=");
        print_u64(type);
        print_str("\r\n");
        RegCloseKey(hCls);
        return 1;
    }

    uint32_t out_wchars = 0U;
    if (!gpt_guard_splice_upper_filters_u16(
            g_msz_in, in_wchars, remove_only, g_msz_out, 2048U, &out_wchars)) {
        print_str("[ERROR] Failed splicing UpperFilters REG_MULTI_SZ\r\n");
        RegCloseKey(hCls);
        return 1;
    }

    rc = RegSetValueExW(
        hCls, kUpperFilters, 0, REG_MULTI_SZ,
        (const uint8_t *)g_msz_out, out_wchars * (DWORD)sizeof(WCHAR));
    RegCloseKey(hCls);
    if (rc != ERROR_SUCCESS) {
        print_str("[ERROR] RegSetValueExW(UpperFilters) failed rc=");
        print_u64((uint64_t)(uint32_t)rc);
        print_str("\r\n");
        return 1;
    }

    print_str(remove_only ? "[OK] Removed WinShengGptGuard from UpperFilters: " : "[OK] Updated UpperFilters: ");
    print_msz(g_msz_in, in_wchars);
    print_str(" -> ");
    print_msz(g_msz_out, out_wchars);
    print_str("\r\n");
    return 0;
}

static int query_guard_status(void) {
    static const WCHAR kDev[] = L"\\\\.\\WinShengGptGuard";
    HANDLE h = CreateFileW(
        kDev, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        (void *)0, OPEN_EXISTING, 0U, (void *)0);
    if (h == INVALID_HANDLE_VALUE) {
        print_str("[ERROR] Cannot open \\\\.\\WinShengGptGuard err=");
        print_u64(GetLastError());
        print_str("\r\n");
        return 1;
    }

    static GPTGUARD_STATUS_OUT st;
    DWORD ret = 0;
    BOOL ok = DeviceIoControl(
        h, IOCTL_GPTGUARD_GET_STATUS,
        (void *)0, 0U, &st, sizeof(st), &ret, (void *)0);
    DWORD err = GetLastError();
    CloseHandle(h);
    if (!ok || ret < sizeof(st)) {
        print_str("[ERROR] IOCTL_GPTGUARD_GET_STATUS failed err=");
        print_u64(err);
        print_str("\r\n");
        return 1;
    }

    print_str("=== WinShengGptGuard Live Telemetry (v");
    print_u64(st.version);
    print_str(") ===\r\n");
    print_str("attached="); print_u64(st.attached_disks);
    print_str(" ufs_4k="); print_u64(st.ufs_4k_disks);
    print_str(" passthrough="); print_u64(st.passthrough_disks);
    print_str(" boot_heals="); print_u64(st.boot_heals);
    print_str(" intercepts="); print_u64(st.total_intercepts);
    print_str(" lba1_writes="); print_u64(st.lba1_writes_seen);
    print_str(" fail_open="); print_u64(st.fail_open_events);
    print_str("\r\n");

    for (uint32_t i = 0; i < GPTGUARD_MAX_DISKS; i++) {
        const GPTGUARD_DISK_STAT *d = &st.disks[i];
        if (!d->active) continue;
        print_str("  slot["); print_u64(i);
        print_str("]: bus="); print_u64(d->bus_type);
        print_str(" bps="); print_u64(d->bytes_per_sector);
        print_str(" mode="); print_str(d->is_ufs_4k ? "UFS4K_GUARD" : "PASSTHROUGH");
        print_str(" cache="); print_u64(d->cache_valid);
        print_str(" boot_heal="); print_u64(d->boot_healed);
        print_str(" intercepts="); print_u64(d->intercept_count);
        print_str(" lba1_wr="); print_u64(d->lba1_writes_seen);
        print_str(" lba25_upd="); print_u64(d->lba2_5_updates);
        print_str(" usage(p/h/d)="); print_u64(d->usage_paging);
        print_str("/"); print_u64(d->usage_hiber);
        print_str("/"); print_u64(d->usage_dump);
        print_str(" flags="); print_hex32(d->device_flags);
        if (d->intercept_count > 0) {
            print_str(" last_old_pelba="); print_u64(d->last_old_pelba);
            print_str(" last_hcrc="); print_hex32(d->last_new_hcrc);
        }
        print_str("\r\n");
    }
    return 0;
}

void mainCRTStartup(void) {
    g_stdout = GetStdHandle(STD_OUTPUT_HANDLE);
    const WCHAR *cmd = GetCommandLineW();

    if (cmdline_find_flag_arg(cmd, "--find-lun0", (WCHAR *)0, 0)) {
        int idx = find_lun0_disk_index();
        if (idx >= 0) {
            char line[4] = { '1', (char)('0' + idx % 10), '\r', '\n' };
            DWORD len = idx < 10 ? 3U : 4U, written = 0;
            if (g_stdout == INVALID_HANDLE_VALUE ||
                !WriteFile(g_stdout, line + (4U - len), len, &written, (void *)0) || written != len) {
                ExitProcess(1U);
            }
            ExitProcess(0U);
        }
        ExitProcess(1U);
    }

    WCHAR arg[256];
    if (cmdline_find_flag_arg(cmd, "--fix-disk", arg, 256)) {
        uint32_t d = 0;
        if (!parse_u32_wstr(arg, &d) || d >= 16U) ExitProcess(1U);
        ExitProcess(check_and_fix_drive(d, 1) < 0 ? 1U : 0U);
    }
    if (cmdline_find_flag_arg(cmd, "--find-vol", arg, 256)) {
        /* Syntax: --find-vol <disk>:<part>  (prints "<L>:" and exits 0 if uniquely mounted) */
        WCHAR *colon = (WCHAR *)0;
        for (size_t i = 0; arg[i]; i++) {
            if (arg[i] == L':') { colon = &arg[i]; break; }
        }
        if (colon) {
            *colon = 0;
            uint32_t d = 0, p = 0;
            WCHAR letter = 0;
            if (parse_u32_wstr(arg, &d) && parse_u32_wstr(colon + 1, &p) && p > 0U) {
                int rc = find_vol_for_disk_part(d, p, &letter);
                if (rc != 0) ExitProcess((DWORD)rc);
                char out[4] = { (char)letter, ':', '\r', '\n' };
                DWORD w = 0;
                if (g_stdout == INVALID_HANDLE_VALUE ||
                    !WriteFile(g_stdout, out, 4, &w, (void *)0) || w != 4U) {
                    ExitProcess(1U);
                }
                ExitProcess(0U);
            }
        }
        ExitProcess(1U);
    }
    if (cmdline_find_flag_arg(cmd, "--verify-single-boot", arg, 256)) {
        /* Syntax: --verify-single-boot <disk> (exits 0 + prints SINGLE_BOOT_OK=<d> iff one validated UFS LUN0 snapshot proves Single-Boot) */
        uint32_t d = 0;
        if (parse_u32_wstr(arg, &d) && verify_ufs_single_boot_layout(d)) {
            print_str("SINGLE_BOOT_OK=");
            print_u64(d);
            print_str("\r\n");
            ExitProcess(0U);
        }
        ExitProcess(1U);
    }
    if (cmdline_find_flag_arg(cmd, "--verify-part", arg, 256)) {
        /* Syntax: --verify-part <disk>:<part>:<win|esp|stage> */
        WCHAR *c1 = (WCHAR *)0;
        WCHAR *c2 = (WCHAR *)0;
        for (size_t i = 0; arg[i]; i++) {
            if (arg[i] == L':') {
                if (!c1) c1 = &arg[i];
                else { c2 = &arg[i]; break; }
            }
        }
        if (c1 && c2) {
            *c1 = 0;
            *c2 = 0;
            uint32_t d = 0, p = 0;
            if (parse_u32_wstr(arg, &d) && parse_u32_wstr(c1 + 1, &p) &&
                verify_ufs_partition_role(d, p, c2 + 1)) {
                ExitProcess(0U);
            }
        }
        ExitProcess(1U);
    }
    if (cmdline_find_flag_arg(cmd, "--verify-vol", arg, 256)) {
        /* Syntax: --verify-vol <L>:<disk>:<part>  (exits 0 iff L: maps strictly to (disk, part)) */
        WCHAR letter = arg[0];
        if (letter != 0 && arg[1] == L':') {
            WCHAR *p1 = &arg[2];
            WCHAR *c2 = (WCHAR *)0;
            for (size_t i = 0; p1[i]; i++) {
                if (p1[i] == L':') { c2 = &p1[i]; break; }
            }
            if (c2) {
                *c2 = 0;
                uint32_t exp_d = 0, exp_p = 0, act_d = 0, act_p = 0;
                if (parse_u32_wstr(p1, &exp_d) && parse_u32_wstr(c2 + 1, &exp_p) && exp_p > 0U &&
                    query_volume_disk_part(letter, &act_d, &act_p) == 1 &&
                    act_d == exp_d && act_p == exp_p) {
                    char lbuf[2] = { (char)letter, 0 };
                    print_str("VERIFY_VOL_OK=");
                    print_str(lbuf);
                    print_str(":");
                    print_u64(exp_d);
                    print_str(":");
                    print_u64(exp_p);
                    print_str("\r\n");
                    ExitProcess(0U);
                }
            }
        }
        ExitProcess(1U);
    }

    if (cmdline_find_flag_arg(cmd, "--install-filter", arg, 256)) {
        ExitProcess((DWORD)configure_filter(arg, 0));
    }
    if (cmdline_find_flag_arg(cmd, "--uninstall-filter", arg, 256)) {
        ExitProcess((DWORD)configure_filter(arg, 1));
    }
    if (cmdline_find_flag_arg(cmd, "--guard-status", (WCHAR *)0, 0)) {
        ExitProcess((DWORD)query_guard_status());
    }

    print_str("=== WinShengGptFix: Protecting SM8550 UFS 4K Primary GPT (LUN 0..15) ===\r\n");
    g_ufs_gpt_checked = 0;
    int fixed = 0, errs = 0;
    for (uint32_t i = 0; i < 16U; i++) {
        int r = check_and_fix_drive(i, 0);
        if (r > 0) fixed++;
        else if (r < 0) errs++;
    }
    if (g_ufs_gpt_checked == 0) {
        print_str("[ERROR] No valid UFS GPT disk found across PhysicalDrive0..15\r\n");
        errs++;
    }
    print_str("=== WinShengGptFix done: checked=");
    print_u64((uint64_t)g_ufs_gpt_checked);
    print_str(" fixed=");
    print_u64((uint64_t)fixed);
    print_str(" errors=");
    print_u64((uint64_t)errs);
    print_str(" ===\r\n");
    ExitProcess(errs ? 1U : 0U);
}
