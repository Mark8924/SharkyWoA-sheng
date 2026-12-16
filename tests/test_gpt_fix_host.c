/* Run the production command dispatcher against in-memory Win32 devices.
 * clang -fshort-wchar -fsanitize=address,undefined tests/test_gpt_fix_host.c -o /tmp/test_gpt_fix
 */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define __declspec(x)
#define __stdcall
#include "../tools/WinShengGptFix.c"

static jmp_buf done;
static const WCHAR *command;
static DWORD rc, last_error;
static char output[4096];
static size_t used;
static unsigned writes, opened;
static DWORD slept_ms;
static uint8_t disk[GPTG_BOOT_READ_BYTES];
static int volume_count, volume_error, disk_error, bad_bus, fail_read, changed_guid;
static int other_disk_error, short_output, drop_write;
static char other_disk;
static char console, device, writable, volume, z_volume;

HANDLE GetStdHandle(DWORD n) { return &console; }
const WCHAR *GetCommandLineW(void) { return command; }
DWORD GetLastError(void) { return last_error; }
void Sleep(DWORD ms) { slept_ms += ms; }
void ExitProcess(DWORD status) { rc = status; longjmp(done, 1); }
BOOL CloseHandle(HANDLE h) { return 1; }
BOOL FlushFileBuffers(HANDLE h) { return h == &writable; }
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER pos, LARGE_INTEGER *out, DWORD method) {
    return h == &writable && (pos == GPTG_LBA1_OFFSET || pos == 0) && method == FILE_BEGIN;
}

HANDLE CreateFileW(const WCHAR *path, DWORD access, DWORD share, void *attrs,
                   DWORD creation, DWORD flags, HANDLE template_file) {
    last_error = ERROR_FILE_NOT_FOUND;
    if (path[5] == ':') {
        if (path[4] >= 'C' && path[4] < 'C' + volume_count) return &volume;
        if (path[4] == 'Z') {
            if (volume_error == 1) last_error = 5;
            if (volume_error == 4) last_error = ERROR_NOT_READY;
            if (volume_error == 2 || volume_error == 3 || volume_error == 5) return &z_volume;
        }
    } else {
        uint32_t index;
        assert(parse_u32_wstr(path + 17, &index) && index < 16);
        opened |= 1U << index;
        if (index == 15 && !disk_error) return (access & GENERIC_WRITE) ? &writable : &device;
        if (index == 15) last_error = disk_error;
        if (index == 4) last_error = ERROR_PATH_NOT_FOUND;
        if (index == 7 && other_disk_error == 1) last_error = 5;
        if (index == 7 && other_disk_error == 2) return &other_disk;
        if (index == 7 && other_disk_error == 3) last_error = ERROR_NOT_READY;
    }
    return INVALID_HANDLE_VALUE;
}

BOOL DeviceIoControl(HANDLE h, DWORD code, void *in, DWORD ni, void *out, DWORD no,
                     DWORD *got, void *overlap) {
    if (code == IOCTL_STORAGE_QUERY_PROPERTY) {
        if (h == &other_disk) return 0;
        assert(no >= 32);
        *got = bad_bus == 2 ? 31 : 32;
        gpt_wr32((uint8_t *)out + 28, bad_bus == 3 ? 7 : BUS_TYPE_UFS);
        return bad_bus != 1;
    }
    assert((h == &volume || h == &z_volume) && code == IOCTL_STORAGE_GET_DEVICE_NUMBER);
    if (h == &z_volume && volume_error == 5) {
        last_error = ERROR_INVALID_FUNCTION;
        return 0;
    }
    STORAGE_DEVICE_NUMBER_MIN mapping = {7, 15, 29};
    memcpy(out, &mapping, sizeof(mapping));
    *got = (h == &z_volume && volume_error == 3) ? 1 : sizeof(mapping);
    return !(h == &z_volume && volume_error == 2);
}

BOOL ReadFile(HANDLE h, void *buf, DWORD n, DWORD *got, void *overlap) {
    assert(n == sizeof(disk));
    memcpy(buf, disk, n);
    if (changed_guid && h == &writable) {
        uint8_t *hdr = (uint8_t *)buf + GPTG_LBA1_OFFSET;
        hdr[56]++;
        gpt_wr32(hdr + 16, 0);
        gpt_wr32(hdr + 16, gpt_crc32_ieee(hdr, 92));
    }
    *got = n;
    return !fail_read;
}

BOOL WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *written, void *overlap) {
    if (h == &console) {
        if (short_output) n = 0;
        assert(used + n < sizeof(output));
        memcpy(output + used, buf, n);
        used += n;
        output[used] = 0;
    } else {
        assert(h == &writable && n == GPTG_SECTOR_SIZE);
        if (!drop_write) memcpy(disk + GPTG_LBA1_OFFSET, buf, n);
        writes++;
    }
    *written = n;
    return 1;
}

/* Registry entry points should never be reached from disk commands. */
LONG RegOpenKeyExW(HKEY k, const WCHAR *s, DWORD a, DWORD b, HKEY *r) { abort(); }
LONG RegCreateKeyExW(HKEY k, const WCHAR *s, DWORD a, WCHAR *c, DWORD b,
                     DWORD d, void *p, HKEY *r, DWORD *v) { abort(); }
LONG RegQueryValueExW(HKEY k, const WCHAR *s, DWORD *r, DWORD *t, uint8_t *b, DWORD *n) { abort(); }
LONG RegSetValueExW(HKEY k, const WCHAR *s, DWORD r, DWORD t, const uint8_t *b, DWORD n) { abort(); }
LONG RegCloseKey(HKEY k) { abort(); }

static void run(const WCHAR *cmd, DWORD status, const char *expected) {
    command = cmd;
    used = writes = opened = 0;
    output[0] = 0;
    if (setjmp(done) == 0) mainCRTStartup();
    assert(rc == status);
    if (expected) assert(!strcmp(output, expected));
}

static void make_disk(uint64_t pelba) {
    memset(disk, 0, sizeof(disk));
    uint8_t *hdr = disk + GPTG_LBA1_OFFSET, *entries = disk + GPTG_LBA2_OFFSET;
    memcpy(hdr, "EFI PART", 8);
    gpt_wr32(hdr + 12, 92);
    gpt_wr64(hdr + 40, 6);
    gpt_wr64(hdr + 48, 14000000);
    gpt_wr64(hdr + 72, pelba);
    gpt_wr32(hdr + 80, 128);
    gpt_wr32(hdr + 84, 128);
    const char *names[] = {"userdata", "super", "metadata", "rescue"};
    for (unsigned i = 0; i < 4; i++) {
        uint8_t *entry = entries + 128 * i;
        entry[0] = 1;
        gpt_wr64(entry + 32, 10 + 100 * i);
        gpt_wr64(entry + 40, 99 + 100 * i);
        for (unsigned j = 0; names[i][j]; j++) entry[56 + j * 2] = names[i][j];
    }
    gpt_wr32(hdr + 88, gpt_crc32_ieee(entries, 128 * 128));
    gpt_wr32(hdr + 16, gpt_crc32_ieee(hdr, 92));
}

int main(void) {
    const WCHAR *find = L"tool --find-vol 15:29", *fix = L"tool --fix-disk 15";
    run(find, 2, "");
    volume_count = 1;
    run(find, 0, "C:\r\n");
    short_output = 1;
    run(find, 1, "");
    short_output = 0;
    run(L"tool --verify-vol C:15:29", 0, "VERIFY_VOL_OK=C:15:29\r\n");
    volume_count = 2;
    run(find, 1, "");
    for (volume_error = 1; volume_error <= 3; volume_error++) {
        for (volume_count = 0; volume_count <= 1; volume_count++) run(find, 1, "");
        run(L"tool --verify-vol Z:15:29", 1, "");
    }
    /* Empty removable media (ERROR_NOT_READY) or non-disk volumes (ERROR_INVALID_FUNCTION) must not abort --find-vol. */
    volume_count = 1;
    volume_error = 4;
    run(find, 0, "C:\r\n");
    volume_error = 5;
    run(find, 0, "C:\r\n");
    volume_error = 0;
    slept_ms = 0;
    run(L"tool --sleep-ms 2500", 0, "");
    assert(slept_ms == 2500U);
    run(L"tool --sleep-ms 0", 0, "");
    assert(slept_ms == 2500U);
    run(L"tool --sleep-ms 300001", 1, "");
    run(L"tool --sleep-ms abc", 1, "");
    run(L"tool --find-vol 15:0", 1, "");
    make_disk(2);
    run(L"tool --find-lun0", 0, "15\r\n");
    other_disk_error = 3;
    run(L"tool --find-lun0", 0, "15\r\n");
    other_disk_error = 0;
    run(L"tool", 0, NULL);
    short_output = 1;
    run(L"tool --find-lun0", 1, "");
    short_output = 0;
    for (other_disk_error = 1; other_disk_error <= 2; other_disk_error++) {
        /* A healthy disk cannot mask a failed open or bus query elsewhere. */
        run(L"tool", 1, NULL);
        run(L"tool --find-lun0", 1, "");
        run(fix, 0, NULL);
        assert(opened == (1U << 15));
    }
    other_disk_error = 0;
    run(fix, 0, NULL);
    assert(opened == (1U << 15) && !writes);
    run(L"tool --fix-disk 4", 1, NULL);
    assert(opened == (1U << 4) && !writes);
    run(L"tool --fix-disk 16", 1, "");
    assert(!opened);
    run(L"tool --fix-disk", 1, "");
    assert(!opened);
    for (disk_error = 2; disk_error <= 5; disk_error++) {
        run(fix, 1, NULL);
        assert(!writes);
        run(L"tool", 1, NULL);
        assert(strstr(output, "OPEN FAILED") != NULL || disk_error <= 3);
    }
    disk_error = 0;
    for (bad_bus = 1; bad_bus <= 3; bad_bus++) {
        run(fix, 1, NULL);
        assert(!writes);
        run(L"tool --find-lun0", 1, "");
        run(L"tool", 1, NULL);
        assert(strstr(output, "BUS VERIFICATION FAILED") != NULL || bad_bus == 3);
    }
    bad_bus = 0;
    fail_read = 1;
    run(fix, 1, NULL);
    fail_read = 0;
    memset(disk, 0, sizeof(disk));
    run(fix, 1, NULL);
    make_disk(17);
    changed_guid = 1;
    run(fix, 1, NULL);
    assert(!writes);
    changed_guid = 0;
    drop_write = 1;
    run(fix, 1, NULL);
    assert(writes == 1 && strstr(output, "READBACK FAILED"));
    drop_write = 0;
    run(fix, 0, NULL);
    assert(writes == 1 && opened == (1U << 15));
    assert(gpt_rd64(disk + GPTG_LBA1_OFFSET + 72) == 2);
    run(fix, 0, NULL);
    assert(!writes);
    puts("GPT volume discovery and targeted repair tests passed");
    return 0;
}
