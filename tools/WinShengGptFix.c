/*
 * WinShengGptFix.c - Native ARM64 PE tool for WinPE & Windows 11 26H2 on Xiaomi Pad 6S Pro (sheng).
 *
 * Modes:
 *   (default)                          Scan PhysicalDrive0..7 and repair any damaged 4K UFS Primary GPT
 *                                      (PartitionEntryLBA != 2 while LBA 2 matches PartitionEntryArrayCRC32).
 *   --find-lun0                        Print disk index of UFS LUN 0 (>= 50 GiB 4K GPT) for WinPE scripts.
 *   --install-filter <Subkey>          Register WinShengGptGuard boot-start service and insert it STRICTLY
 *                                      BEFORE partmgr in HKLM\<Subkey>\Control\Class\{4d36e967-...}\UpperFilters
 *                                      (e.g. OFF_SYS\ControlSet001 in WinPE or SYSTEM\CurrentControlSet online).
 *   --uninstall-filter <Subkey>        Remove WinShengGptGuard from UpperFilters while preserving all other filters.
 *   --guard-status                     Query live WinShengGptGuard.sys telemetry via \\.\WinShengGptGuard.
 */
#include <stdint.h>
#include <stddef.h>
#include "../drivers/WinShengGptGuard/src/WinShengGptCore.h"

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

#define KEY_READ                0x00020019U
#define KEY_WRITE               0x00020006U
#define KEY_ALL_ACCESS          0x000F003FU
#define REG_SZ                  1U
#define REG_EXPAND_SZ           2U
#define REG_DWORD               4U
#define REG_MULTI_SZ            7U
#define ERROR_SUCCESS           0L
#define ERROR_FILE_NOT_FOUND    2L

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
static GPT_GUARD_CACHE g_tmp_cache;
static WCHAR g_msz_in[2048];
static WCHAR g_msz_out[2048];

static int check_and_fix_drive(uint32_t idx) {
    WCHAR path[32];
    path[0] = 0;
    wappend_ascii(path, 32, "\\\\.\\PhysicalDrive");
    size_t p = wlen_u16(path);
    path[p++] = (WCHAR)('0' + idx);
    path[p] = 0;

    HANDLE h = CreateFileW(
        path, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        (void *)0, OPEN_EXISTING,
        FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH,
        (void *)0);
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }

    DWORD got = 0;
    if (!ReadFile(h, g_buf, sizeof(g_buf), &got, (void *)0) || got < sizeof(g_buf)) {
        CloseHandle(h);
        return 0;
    }

    uint8_t *hdr = g_buf + GPTG_LBA1_OFFSET;
    uint32_t arr_bytes = 0U, pecrc = 0U;
    uint64_t pelba = 0ULL;
    if (!gpt_guard_header_precheck(hdr, &arr_bytes, &pecrc, &pelba)) {
        CloseHandle(h);
        return 0;
    }
    uint32_t npe = gpt_rd32(hdr + 80);
    uint32_t crc_at_2 = gpt_crc32_ieee(g_buf + GPTG_LBA2_OFFSET, arr_bytes);

    print_str("[GPT] PhysicalDrive");
    print_u64(idx);
    print_str(": pelba=");
    print_u64(pelba);
    print_str(" npe=");
    print_u64(npe);
    print_str(" crc_at_2=");
    print_hex32(crc_at_2);
    print_str(" hdr_pecrc=");
    print_hex32(pecrc);

    uint64_t old_pelba = 0ULL;
    uint32_t new_hcrc = 0U;
    if (gpt_guard_init_and_check_boot(g_buf, &g_tmp_cache, &old_pelba, &new_hcrc)) {
        LARGE_INTEGER off = GPTG_LBA1_OFFSET;
        DWORD written = 0;
        if (SetFilePointerEx(h, off, (void *)0, FILE_BEGIN) &&
            WriteFile(h, hdr, GPTG_SECTOR_SIZE, &written, (void *)0) && written == GPTG_SECTOR_SIZE) {
            FlushFileBuffers(h);
            print_str(" -> FIXED (pelba->2, hcrc=");
            print_hex32(new_hcrc);
            print_str(")\r\n");
            CloseHandle(h);
            return 1;
        } else {
            print_str(" -> WRITE FAILED err=");
            print_u64(GetLastError());
            print_str("\r\n");
            CloseHandle(h);
            return -1;
        }
    }

    print_str(" -> OK\r\n");
    CloseHandle(h);
    return 0;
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

static int find_lun0_disk_index(void) {
    for (uint32_t idx = 0; idx < 8; idx++) {
        WCHAR path[32];
        path[0] = 0;
        wappend_ascii(path, 32, "\\\\.\\PhysicalDrive");
        size_t p = wlen_u16(path);
        path[p++] = (WCHAR)('0' + idx);
        path[p] = 0;

        HANDLE h = CreateFileW(
            path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            (void *)0, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING, (void *)0);
        if (h == INVALID_HANDLE_VALUE) continue;
        DWORD got = 0;
        int ok = (ReadFile(h, g_buf, 2 * GPTG_SECTOR_SIZE, &got, (void *)0) && got >= 2 * GPTG_SECTOR_SIZE);
        CloseHandle(h);
        if (!ok) continue;
        const uint8_t *hdr = g_buf + GPTG_LBA1_OFFSET;
        if (hdr[0] != 'E' || hdr[1] != 'F' || hdr[2] != 'I' || hdr[3] != ' ' ||
            hdr[4] != 'P' || hdr[5] != 'A' || hdr[6] != 'R' || hdr[7] != 'T') continue;
        uint64_t last_usable = gpt_rd64(hdr + 48);
        if (last_usable >= 13107200ULL) {
            return (int)idx;
        }
    }
    return -1;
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
            print_u64((uint64_t)idx);
            print_str("\r\n");
            ExitProcess(0U);
        }
        ExitProcess(1U);
    }

    WCHAR arg[256];
    if (cmdline_find_flag_arg(cmd, "--install-filter", arg, 256)) {
        ExitProcess((DWORD)configure_filter(arg, 0));
    }
    if (cmdline_find_flag_arg(cmd, "--uninstall-filter", arg, 256)) {
        ExitProcess((DWORD)configure_filter(arg, 1));
    }
    if (cmdline_find_flag_arg(cmd, "--guard-status", (WCHAR *)0, 0)) {
        ExitProcess((DWORD)query_guard_status());
    }

    print_str("=== WinShengGptFix: Protecting SM8550 UFS 4K Primary GPT (LUN 0..7) ===\r\n");
    int fixed = 0, errs = 0;
    for (uint32_t i = 0; i < 8; i++) {
        int r = check_and_fix_drive(i);
        if (r > 0) fixed++;
        else if (r < 0) errs++;
    }
    print_str("=== WinShengGptFix done: fixed=");
    print_u64((uint64_t)fixed);
    print_str(" errors=");
    print_u64((uint64_t)errs);
    print_str(" ===\r\n");
    ExitProcess(errs ? 1U : 0U);
}
