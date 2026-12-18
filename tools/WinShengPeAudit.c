/* SPDX-License-Identifier: AGPL-3.0-or-later */
/*
 * WinShengPeAudit.c - Freestanding ARM64 WinPE 6-LUN UFS GPT & GptGuard Auditor
 *
 * Verifies:
 *   1. Live WinShengGptGuard filter telemetry (\\.\WinShengGptGuard) reports
 *      version == 1, fail_open == 0, and all 6 UFS 4K LUNs guarded.
 *   2. Every UFS 4K LUN (LUN0..5) has valid Protective MBR, Primary + Backup GPT
 *      headers, CRCs, matching disk GUID, valid partition bounds and zero overlaps,
 *      supporting both standard N-5 and Xiaomi ABL N-7 backup partition arrays.
 */
#include <stdint.h>

typedef uint8_t Byte;
typedef uint32_t Word;
typedef uint64_t Lba;
enum { Sector = 4096, ExpectedLuns = 6, MaxDisks = 16, TailSectors = 7 };

static Word read32(const Byte *data) {
    return data[0] | ((Word)data[1] << 8) | ((Word)data[2] << 16) | ((Word)data[3] << 24);
}

static Lba read64(const Byte *data) {
    return read32(data) | ((Lba)read32(data + 4) << 32);
}

static int same(const Byte *left, const Byte *right, Word size) {
    for (Word index = 0; index < size; index++)
        if (left[index] != right[index]) return 0;
    return 1;
}

static Word crc32(const Byte *data, Word size, int header) {
    Word crc = ~0U;
    for (Word index = 0; index < size; index++) {
        if (!header || index < 16 || index >= 20) crc ^= data[index];
        for (Word bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0U);
    }
    return ~crc;
}

static int header_ok(const Byte *header, Lba here, Lba other) {
    return read64(header) == 0x5452415020494645ULL && read32(header + 8) == 0x10000 &&
           read32(header + 12) == 92 && read32(header + 16) == crc32(header, 92, 1) &&
           read32(header + 20) == 0 && read64(header + 24) == here && read64(header + 32) == other;
}

#ifdef AUDIT_TEST
#define TESTABLE
#else
#define TESTABLE static
#endif

TESTABLE const char *table_error(const Byte *front, const Byte *tail, Lba sectors) {
    static const Byte zero[16];
    const Byte *primary = front + Sector;
    const Byte *backup = tail + (TailSectors - 1) * Sector;
    if (sectors < 6 + TailSectors) return "disk too short";
    if (front[510] != 0x55 || front[511] != 0xaa) return "protective MBR signature";
    if (!header_ok(primary, 1, sectors - 1)) return "primary header or location";
    if (!header_ok(backup, sectors - 1, 1)) return "backup header or location";
    if (!same(primary + 40, backup + 40, 16)) return "usable range differs";
    if (!same(primary + 56, backup + 56, 16) || same(primary + 56, zero, 16)) return "disk GUID";
    if (!same(primary + 80, backup + 80, 8)) return "entry count or width differs";
    if (!same(primary + 88, backup + 88, 4)) return "entry CRC fields differ";
    if (read64(primary + 72) != 2) return "primary entry location";
    Word count = read32(primary + 80);
    if (!count || count > 128 || read32(primary + 84) != 128) return "entry geometry";
    Lba first = read64(primary + 40), last = read64(primary + 48);
    Lba alternate = read64(backup + 72);
    if (first != 6 || last < first || alternate < sectors - TailSectors || last >= alternate ||
        alternate > sectors - 1 - (count + 31) / 32)
        return "usable or backup bounds";
    /* Accept standard N-5 backup array OR Xiaomi ABL N-7 (2-sector extended tail) layout */
    if (alternate < sectors - 5 && (alternate != sectors - 7 || last != sectors - 8 || count != 32))
        return "unrecognized extended backup layout";
    const Byte *entries = front + 2 * Sector;
    if (crc32(entries, count * 128, 0) != read32(primary + 88)) return "primary entry CRC";
    const Byte *declared = tail + (alternate - (sectors - TailSectors)) * Sector;
    if (!same(entries, declared, count * 128)) return "backup array differs";
    Word used = 0;
    for (Word index = 0; index < count; index++) {
        const Byte *entry = entries + index * 128;
        if (same(entry, zero, 16)) continue;
        Lba start = read64(entry + 32), end = read64(entry + 40);
        if (start < first || start > end || end > last) return "partition bounds";
        if (same(entry + 16, zero, 16)) return "empty partition GUID";
        for (Word prev = 0; prev < index; prev++) {
            const Byte *other = entries + prev * 128;
            if (same(other, zero, 16)) continue;
            if (same(entry + 16, other + 16, 16)) return "duplicate partition GUID";
            if (start <= read64(other + 40) && end >= read64(other + 32)) return "partition overlap";
        }
        used++;
    }
    return used ? 0 : "empty partition array";
}

typedef struct {
    Word active, bus, sector, guarded, cache, counters[9];
    Lba boot_pelba, last_pelba;
} GuardDisk;

typedef struct {
    Word version, attached, guarded, passthrough, healed, intercepted, writes, fail_open;
    GuardDisk disks[MaxDisks];
} GuardStatus;

_Static_assert(sizeof(GuardStatus) == 1184, "WinShengGptGuard v1 ABI");

TESTABLE int guard_ready(const GuardStatus *status) {
    if (status->version != 1 || status->fail_open || status->guarded != ExpectedLuns) return 0;
    Word found = 0;
    for (Word index = 0; index < MaxDisks; index++) {
        const GuardDisk *disk = &status->disks[index];
        if (!disk->active || disk->bus != 19) continue;
        if (disk->sector != Sector || !disk->guarded || !disk->cache) return 0;
        found++;
    }
    return found == ExpectedLuns;
}

#ifndef AUDIT_TEST
typedef void *Handle;
#define API __declspec(dllimport)
API Handle CreateFileA(const char *, Word, Word, void *, Word, Word, Handle);
API int CloseHandle(Handle);
API int DeviceIoControl(Handle, Word, void *, Word, void *, Word, Word *, void *);
API int ReadFile(Handle, void *, Word, Word *, void *);
API int SetFilePointerEx(Handle, int64_t, void *, Word);
API Handle GetStdHandle(Word);
API int WriteFile(Handle, const void *, Word, Word *, void *);
API void ExitProcess(Word);

static Byte front[6 * Sector], tail[TailSectors * Sector];
static GuardStatus status;
static const Word StorageProperty = 0x2d1400, ScsiAddress = 0x41018;
static const Word DiskLength = 0x7405c, DiskGeometry = 0x70000, GuardQuery = 0x80002400;

static void log_text(const char *text) {
    Word size = 0, written;
    while (text[size]) size++;
    WriteFile(GetStdHandle((Word)-11), text, size, &written, 0);
}

static void number(Lba value) {
    char digits[21];
    Word index = 20;
    digits[index] = 0;
    do {
        digits[--index] = (char)('0' + (value % 10));
        value /= 10;
    } while (value);
    log_text(digits + index);
}

static Handle open_read(const char *path) {
    Handle disk = CreateFileA(path, 0x80000000U, 3, 0, 3, 0, 0);
    return disk == (Handle)(intptr_t)-1 ? 0 : disk;
}

static int live_guard(void) {
    Handle guard = open_read("\\\\.\\WinShengGptGuard");
    if (!guard) return 0;
    Word returned = 0;
    int ok = DeviceIoControl(guard, GuardQuery, 0, 0, &status, sizeof(status), &returned, 0);
    CloseHandle(guard);
    if (!ok || returned != sizeof(status)) return 0;
    log_text("[Guard] UFS4K="); number(status.guarded);
    log_text(" fail_open="); number(status.fail_open);
    log_text(" intercepts="); number(status.intercepted);
    log_text("\r\n");
    return guard_ready(&status);
}

static void field(const char *label, Lba value) {
    log_text(label);
    number(value);
}

static void report_header(const char *label, const Byte *header) {
    log_text(label);
    field(" self=", read64(header + 24));
    field(" alt=", read64(header + 32));
    field(" entries=", read64(header + 72));
    field(" count=", read32(header + 80));
    field(" hcrc=", read32(header + 12) == 92 && read32(header + 16) == crc32(header, 92, 1));
    field("\r\n  first=", read64(header + 40));
    field(" last=", read64(header + 48));
    field(" arrayCRC=", read32(header + 88));
    log_text("\r\n");
}

static void diagnose(Handle disk, Lba sectors, Word lun) {
    static Byte end[10 * Sector];
    Word returned = 0;
    const Byte *primary = front + Sector;
    const Byte *backup = tail + (TailSectors - 1) * Sector;
    field("\r\nN=", sectors);
    field(" PMBR=", front[510] == 0x55 && front[511] == 0xaa);
    field(" GUIDmatch=", same(primary + 56, backup + 56, 16));
    log_text("\r\n");
    report_header("P", primary);
    report_header("B", backup);
    Word count = read32(primary + 80);
    if (count && count <= 128 && read32(primary + 84) == 128) {
        Word bytes = count * 128;
        field("CRC@2=", crc32(front + 2 * Sector, bytes, 0));
        if (sectors >= 12 && SetFilePointerEx(disk, (int64_t)(sectors * Sector - sizeof(end)), 0, 0) &&
            ReadFile(disk, end, sizeof(end), &returned, 0) && returned == sizeof(end)) {
            for (Word back = 1; back <= 10; back++) {
                const Byte *candidate = end + (10 - back) * Sector;
                if (read64(candidate) == 0x5452415020494645ULL) field(" EFI@N-", back);
                if (back * Sector >= bytes && same(candidate, front + 2 * Sector, bytes)) field(" array@N-", back);
            }
        }
        log_text("\r\n");
        if (lun == 0 && count >= 32) {
            for (Word slot = 29; slot <= 32; slot++) {
                const Byte *entry = front + 2 * Sector + (slot - 1) * 128;
                field("slot ", slot);
                field(" start=", read64(entry + 32));
                field(" end=", read64(entry + 40));
                log_text("\r\n");
            }
        }
    }
}

static int inspect(Handle disk, Word index, Word *mask, Word *controller) {
    static Word query[3];
    static Byte descriptor[1024], address[8], geometry[24];
    Word returned = 0;
    if (!DeviceIoControl(disk, StorageProperty, query, sizeof(query), descriptor, sizeof(descriptor), &returned, 0) ||
        returned < 32 || read32(descriptor + 28) != 19)
        return 1;
    log_text("[GPT] PhysicalDrive"); number(index);
    if (!DeviceIoControl(disk, ScsiAddress, 0, 0, address, 8, &returned, 0) || returned < 8) return 0;
    Word lun = address[7], port = read32(address + 4) & 0xffffffU;
    log_text(" LUN="); number(lun);
    if (lun >= ExpectedLuns || (*mask & (1U << lun)) || (*mask && port != *controller)) return 0;
    *controller = port;
    Lba length = 0;
    if (!DeviceIoControl(disk, DiskGeometry, 0, 0, geometry, 24, &returned, 0) || returned < 24 ||
        read32(geometry + 20) != Sector ||
        !DeviceIoControl(disk, DiskLength, 0, 0, &length, 8, &returned, 0) || returned != 8 ||
        length < (6 + TailSectors) * Sector || (length % Sector) != 0 || length > (Lba)INT64_MAX ||
        !ReadFile(disk, front, sizeof(front), &returned, 0) || returned != sizeof(front) ||
        !SetFilePointerEx(disk, (int64_t)(length - sizeof(tail)), 0, 0) ||
        !ReadFile(disk, tail, sizeof(tail), &returned, 0) || returned != sizeof(tail))
        return 0;
    log_text(" pelba="); number(read32(front + Sector + 72));
    field(" backup=N-", length / Sector - read64(tail + (TailSectors - 1) * Sector + 72));
    const char *problem = table_error(front, tail, length / Sector);
    if (problem) {
        log_text("\r\n[WHY] ");
        log_text(problem);
        diagnose(disk, length / Sector, lun);
        return 0;
    }
    *mask |= 1U << lun;
    log_text(" primary+backup OK\r\n");
    return 1;
}

void mainCRTStartup(void) {
    if (!live_guard()) {
        log_text("[STOP] Missing or unhealthy WinPE GptGuard\r\n");
        ExitProcess(1);
    }
    Word mask = 0, controller = 0, failures = 0;
    static char name[] = "\\\\.\\PhysicalDrive00";
    for (Word index = 0; index < MaxDisks; index++) {
        char *suffix = name + sizeof(name) - 3;
        if (index >= 10) *suffix++ = '1';
        *suffix++ = (char)('0' + (index % 10));
        *suffix = 0;
        Handle disk = open_read(name);
        if (!disk) continue;
        if (!inspect(disk, index, &mask, &controller)) {
            failures++;
            log_text(" FAILED\r\n");
        }
        CloseHandle(disk);
    }
    log_text("[GPT] verified mask="); number(mask); log_text(" expected=63\r\n");
    ExitProcess((failures || mask != ((1U << ExpectedLuns) - 1U) || !live_guard()) ? 1U : 0U);
}
#else
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void put32(Byte *p, Word v) {
    p[0] = (Byte)(v & 0xFFU); p[1] = (Byte)((v >> 8) & 0xFFU);
    p[2] = (Byte)((v >> 16) & 0xFFU); p[3] = (Byte)((v >> 24) & 0xFFU);
}
static void put64(Byte *p, Lba v) { put32(p, (Word)v); put32(p + 4, (Word)(v >> 32)); }

static void build_test_gpt(Byte *front, Byte *tail, Lba sectors, Lba alt_entries, Lba last_usable, Word count) {
    memset(front, 0, 6 * Sector);
    memset(tail, 0, TailSectors * Sector);
    front[510] = 0x55; front[511] = 0xaa;
    Byte *entries = front + 2 * Sector;
    entries[0] = 1; entries[16] = 2;
    put64(entries + 32, 6);
    put64(entries + 40, last_usable);
    Word ecrc = crc32(entries, count * 128, 0);
    Byte *p = front + Sector;
    put64(p + 0, 0x5452415020494645ULL); put32(p + 8, 0x10000); put32(p + 12, 92);
    put64(p + 24, 1); put64(p + 32, sectors - 1);
    put64(p + 40, 6); put64(p + 48, last_usable);
    p[56] = 0x42;
    put64(p + 72, 2); put32(p + 80, count); put32(p + 84, 128); put32(p + 88, ecrc);
    put32(p + 16, crc32(p, 92, 1));
    Byte *b = tail + (TailSectors - 1) * Sector;
    memcpy(b, p, 92);
    put64(b + 24, sectors - 1); put64(b + 32, 1); put64(b + 72, alt_entries);
    put32(b + 16, 0); put32(b + 16, crc32(b, 92, 1));
    memcpy(tail + (alt_entries - (sectors - TailSectors)) * Sector, entries, count * 128);
}

int main(void) {
    static Byte front[6 * Sector], tail[TailSectors * Sector];
    const Lba N = 64007168ULL;
    /* Standard N-5 backup layout */
    build_test_gpt(front, tail, N, N - 5, N - 6, 32);
    assert(table_error(front, tail, N) == 0);
    /* Xiaomi ABL N-7 backup layout (2-sector extended tail) */
    build_test_gpt(front, tail, N, N - 7, N - 8, 32);
    assert(table_error(front, tail, N) == 0);
    /* Corrupted pelba (partmgr overwrite pelba=5) must fail */
    put64(front + Sector + 72, 5);
    put32(front + Sector + 16, crc32(front + Sector, 92, 1));
    assert(table_error(front, tail, N) != 0);
    /* Guard ABI check */
    GuardStatus gs;
    memset(&gs, 0, sizeof(gs));
    gs.version = 1; gs.guarded = 6; gs.fail_open = 0;
    for (Word i = 0; i < 6; i++) {
        gs.disks[i].active = 1; gs.disks[i].bus = 19;
        gs.disks[i].sector = Sector; gs.disks[i].guarded = 1; gs.disks[i].cache = 1;
    }
    assert(guard_ready(&gs) == 1);
    gs.fail_open = 1;
    assert(guard_ready(&gs) == 0);
    printf("PASS WinShengPeAudit host tests (N-5, N-7, pelba corruption, 6-LUN guard)\n");
    return 0;
}
#endif
