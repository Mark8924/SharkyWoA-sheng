#!/usr/bin/env python3
"""
gen_dual_gpt.py - Generate Qualcomm ABL-compatible Dual-Boot gpt_both0.bin
for Xiaomi Pad 6S Pro 12.4 (sheng, SM8550, UFS 4.0 4096-byte logical sectors).

Preserves official partitions 1..28 (including super, devinfo, misc, frp, etc.)
bit-for-bit (matching official OS3.0.303.0 gpt_both0.bin Type GUIDs, Unique
GUIDs, Disk GUID, attributes, and npe=32), shrinks ONLY partition 29
(userdata), and appends:
  - part 30: winesp   (300 MiB, EFI System Partition)
  - part 31: winstage (9 GiB,   Microsoft Basic Data, WinPE staging)
  - part 32: win11    (N GiB,   Microsoft Basic Data, Windows 11 NTFS)

Flashed directly via `fastboot flash partition:0 gpt_both0.bin` in 0.05s on
macOS, Linux, and Windows (HyperOS 1/2/3 compatible, no staging Linux needed!).
"""
from __future__ import annotations

import argparse
import struct
import uuid
import zlib
from pathlib import Path

LBS = 4096

# Official sheng LUN 0 (sda) Disk GUID & partitions 1..28 from OS3.0.303.0 gpt_both0.bin
# Tuple: (name, type_guid_le_hex, unique_guid_le_hex, first_lba, last_lba, attrs)
OFFICIAL_DISK_GUID = "203a5f99a46dd84974f081102ac5646e"

OFFICIAL_PARTS_1_28 = [
    ("switch",          "f7fe4a6a3f0d3a458a486373f67ffff0", "ad679f6c46e9f9a4e88905045768c1c7",      6,       7, 0x0000000000000000),
    ("ssd",             "42e7862c5e74dd4fbfd8b6a7ac638772", "829adb03a099f5cd0012bda0a1b20e74",      8,      15, 0x0000000000000000),
    ("dbg",             "3bb6007b10db444ab54414d344f55dac", "eb5240a995528e0f7f086f86ee787b26",     16,      23, 0x0000000000000000),
    ("bk01",            "9010cc60f11f29439fba7aa104f27f2b", "40cec445cff9385ea1891b4f2c7a2a1c",     24,      31, 0x0000000000000000),
    ("bk02",            "3096c6a2b18b8c4a9d9f38ab1d15c06c", "4aa2e3393d7506914f8bce0aba0505d4",     32,      63, 0x0000000000000000),
    ("bk03",            "deb8e553a6c66747875f6b72ecbed0b0", "cc0ffce7aec70fb24414951aa5544208",     64,     127, 0x0000000000000000),
    ("bk04",            "41bfae30dbc0614fb467c454efbe20c4", "0f45c772e027ae7eb8d0e9a4e5d1751f",    128,     255, 0x0000000000000000),
    ("keystore",        "29407dde5b0fc841ae7ef6c023a02b33", "85b47a47fea4836938ca34d1081a816d",    256,     383, 0x0000000000000000),
    ("frp",             "4d2db791e071bf4c9b8e236381cff17a", "581c952f9f3e5a62de250432253e6c06",    384,     511, 0x0000000000000000),
    ("countrycode",     "4ea974aed5a7734a87c72a624e5c2733", "63a12d2ad160afc1130fd14e05ca441b",    512,    1023, 0x0000000000000000),
    ("misc",            "1fc9ac827c35684a9c8f689e1b1a23a1", "ec9a04cd7167bca82be0062e03fb2e04",   1024,    2047, 0x0000000000000000),
    ("bk05",            "7d568a142fd9054eb2d0d425171c07db", "4d0776a39a1ce41ef1a37a0709268a4b",   2048,    4095, 0x0000000000000000),
    ("logfs",           "eb3003bc10345149a61703898dbe3372", "8e3138c7bf95ac78305e1d32c4875e96",   4096,    6143, 0x0000000000000000),
    ("ffu",             "252b7e7c2cd52948ba6e76408df1b3cf", "b1d251cc877789ec987f471307068b53",   6144,    8191, 0x0000000000000000),
    ("devinfo",         "f4dcad655c0c9a4dac2dd90b5cbfcd03", "444c4b9275278024331d20b0e378f380",   8192,   12287, 0x1000000000000000),
    ("metadata",        "c9988a9810292341aaec1cf6b1bc28f9", "08b3c1dce2dade03bab8ed0ba6907b4d",  12288,   28671, 0x0000000000000000),
    ("mtdblk",          "5e015d7655f0214fa74174914a7a924d", "c4752068ffb6e75bd590d453fb127e17",  28672,   36863, 0x0000000000000000),
    ("blackbox",        "37948e04113cd54ea9c12c3f42e1383a", "a8a1524d83cb2f9dff7156a1fa675af9",  36864,   76287, 0x0000000000000000),
    ("oops",            "1f7549c5510a3443a85e7d3f4fdb3127", "e06264aa1dc86dd2638b65877df15d29",  76288,   80383, 0x0000000000000000),
    ("rawdump",         "23b3c966fcf7b648bf966f32e335a428", "b06b202fc295b2efdd03d0761b6bfd6b",  80384,  157183, 0x0000000000000000),
    ("bk010",           "2fcae51842a68b4882d396e444258252", "2ffb403789b93f4e68c85cc2b8e71759", 157184,  163839, 0x1000000000000000),
    ("vbmeta_system_a", "9d8544136a3a144ca3169e696b3a5400", "3e8087d15d1012583d589672478fd0ec", 163840,  163871, 0x1000000000000000),
    ("vbmeta_system_b", "53b83afe665b4a4dbf858d90af1c2c4a", "a01638b02e00c1f2acb3d8877a8272b8", 163872,  163903, 0x1000000000000000),
    ("mem",             "ed8418427bc8424e8a93dba45eff4f5c", "e61330e1b675ab46334f6f405e6fea92", 163904,  164927, 0x1000000000000000),
    ("opconfig",        "ceb49066e9701748b9f125d64d888357", "0c3563c25c0bc777404d2ee25040b1cd", 164928,  170047, 0x0000000000000000),
    ("mbnconfig",       "fca86ad9973be6d9144795a39ca79ec3", "f3d0ab1d72cf90d06746ad1c8e2cd6f7", 170048,  178239, 0x0000000000000000),
    ("rescue",          "94c6945571c85f4b90b1690a6f68e0f7", "e022a33589fc234053e4e6052bc304ef", 178240,  211007, 0x0000000000000000),
    ("super",           "e12da189415eb34c8b4cb1441eb5da38", "be5a5a11876ac7110aec4cd11ecd4209", 211008, 3094591, 0x0000000000000000),
]

USERDATA_FIRST_LBA  = 3094592
USERDATA_TYPE_HEX   = "e6e7811b0df59b41a7392aeef8da3335"  # Official OS3.0.303.0 userdata Type GUID (LE)
USERDATA_UNIQUE_HEX = "b0bce2c953570955c8b0f265db7e5fff"  # Official OS3.0.303.0 userdata Unique GUID (LE)
ESP_TYPE_HEX        = "28732ac11ff8d211ba4b00a0c93ec93b"  # C12A7328-F81F-11D2-BA4B-00A0C93EC93B
BASIC_TYPE_HEX      = "a2a0d0ebe5b9334487c068b6b72699c7"  # EBD0A0A2-B9E5-4433-87C0-68B6B72699C7

# Stock ROMs can assign different unique GUIDs to identical LUN 0 layouts.
# A backup must match one complete set (disk and slots 1..29, little endian).
# Generation continues to use the OS3.0.303.0 template above.
STOCK_UNIQUE_GUIDS = {
    OFFICIAL_DISK_GUID: tuple(part[2] for part in OFFICIAL_PARTS_1_28) + (USERDATA_UNIQUE_HEX,),
    "2d765e56343b918b7706c795bc3f5914": (  # OS3.0.306.0.WNXCNXM
        "4210683845a0851718dd96332cb0c15f",  # switch
        "9b2f8a0ed8b23827c98dda38da182f32",  # ssd
        "edf69b93e455ad0c08678519d344e04f",  # dbg
        "670a6328e8861b1b6539612c0af0b428",  # bk01
        "469cd3d78290fded43568642a4c75ac3",  # bk02
        "7f529e724558ab5ef5b4a7e47633c0fb",  # bk03
        "6f34e2ef18573ec5abdff6d53bcb98ad",  # bk04
        "1fbcd6b68e14a0c0f7e41bc4f7d61de3",  # keystore
        "6135b20f8466f131fef39741c3d398e3",  # frp
        "ace561972891e82ce8c958e0797301a4",  # countrycode
        "975204f3bc44422e80c0d7fac10a5f99",  # misc
        "160cd21e3968957e454c97253297c6a1",  # bk05
        "8141d7d02bd8138bf3444192efa33316",  # logfs
        "4c700dd1874cbce0eec8f0eb616956b5",  # ffu
        "f6a70d25a198b79e5f7abc3f757ddf6e",  # devinfo
        "770601ee86faf426cb5dbf85475cddb6",  # metadata
        "5064ecd173eaffd0958cb3ce7b452cc7",  # mtdblk
        "0dbd0337b29ab83047670263692693c3",  # blackbox
        "0b2653c30a1818d94aff585bd7f52684",  # oops
        "91153062ac4ffff600fc06b3a26b12f8",  # rawdump
        "257f2a1c9a3dd29c886c92b124f9fc31",  # bk010
        "dd16314457ca1a06ebd74afcac9f029b",  # vbmeta_system_a
        "592fc9df582eaeacbcabd4a34d1d0916",  # vbmeta_system_b
        "7ac760dcb80874a0323aa4ae5bf3f167",  # mem
        "0aa98c5de9439e9762a046a9e76d6048",  # opconfig
        "deb1dc08e2f74f726324d6c2d506e4d3",  # mbnconfig
        "e9ed6f97edd0c3f2938903ba632a21da",  # rescue
        "dcf6e2122e4006e3233bab04e93d271d",  # super
        "0372cc8614a268d31926e8b51ec77e28",  # userdata
    ),
}

EXPECTED_SUPER_BYTES = (3094591 - 211008 + 1) * LBS       # 11,811,160,064 bytes (0x2c0000000)
OFFICIAL_ANCHOR_SIZES: dict[str, int] = {
    name: (llba - flba + 1) * LBS
    for name, _, _, flba, llba, _ in OFFICIAL_PARTS_1_28
    if name in ("switch", "devinfo", "metadata", "rescue", "super")
}
VALID_WINESP_BYTES = frozenset((256 * 1024 * 1024, 300 * 1024 * 1024))
VALID_WINSTAGE_BYTES = 9 * 1024 * 1024 * 1024
USERDATA_ALIGN_BYTES = 256 * LBS                           # 1 MiB (matches gen_dual_gpt.py new_u_last alignment)
MIN_DUAL_USERDATA_BYTES = 16 * 1024 * 1024 * 1024          # 16 GiB (matches min_and in build_gpt_both0)
MIN_DUAL_WIN11_BYTES = 32 * 1024 * 1024 * 1024             # 32 GiB (matches min --win-gb=32)
MIN_STOCK_USERDATA_BYTES = 64 * 1024 * 1024 * 1024         # 64 GiB (128 GB SKU has ~105 GiB userdata)
MAX_STOCK_USERDATA_BYTES = 2 * 1024 * 1024 * 1024 * 1024   # 2 TiB


def parse_size_bytes(raw: str, fastboot_hex: bool = False) -> int:
    s = raw.strip()
    if not s:
        raise ValueError("Empty partition size value")
    if fastboot_hex:
        if s.startswith(("0x", "0X")):
            s = s[2:]
        if not s or any(c not in "0123456789abcdefABCDEF" for c in s):
            raise ValueError(f"Invalid fastboot hex partition size: {raw!r}")
        val = int(s, 16)
    else:
        val = int(s, 0)
    if val < 0:
        raise ValueError(f"Negative partition size: {raw!r}")
    return val


def _pack_gpt_both0(all_parts: list[tuple[str, str, str, int, int, int]], last_usable: int) -> bytes:
    if not (29 <= len(all_parts) <= 32):
        raise ValueError(f"Unsupported partition count: {len(all_parts)} (expected 29..32)")
    total_lba = last_usable + 6  # 1 backup header + 4 backup entry sectors + 1

    # Protective MBR (LBA 0)
    mbr = bytearray(LBS)
    mbr[446:462] = struct.pack(
        "<B3sB3sII", 0x00, b"\x00\x02\x00", 0xEE, b"\xFF\xFF\xFF", 1, min(total_lba - 1, 0xFFFFFFFF)
    )
    mbr[510:512] = b"\x55\xAA"

    # Match official OS3.0.303.0 gpt_both0.bin: npe=32 (4096 bytes = 1 sector of entries,
    # padded with 3 zero sectors to 4 sectors = 16384 bytes so gpt_both0.bin = 45056 bytes).
    num_ent = 32
    ent_sz = 128
    entries = bytearray(num_ent * ent_sz)
    for idx, (name, t_hex, u_hex, flba, llba, attrs) in enumerate(all_parts):
        o = idx * ent_sz
        entries[o:o+16] = bytes.fromhex(t_hex)
        entries[o+16:o+32] = bytes.fromhex(u_hex)
        struct.pack_into("<QQQ", entries, o + 32, flba, llba, attrs)
        nb = name.encode("utf-16le")
        entries[o+56:o+56+len(nb)] = nb

    ent_crc = zlib.crc32(entries) & 0xFFFFFFFF
    entries_4sec = bytes(entries) + b"\x00" * (3 * LBS)
    disk_guid = bytes.fromhex(OFFICIAL_DISK_GUID)

    def make_hdr(my_lba: int, alt_lba: int, ent_lba: int) -> bytes:
        h = bytearray(LBS)
        struct.pack_into(
            "<8sIIIIQQQQ16sQIII",
            h, 0,
            b"EFI PART", 0x00010000, 92, 0, 0,
            my_lba, alt_lba, 6, last_usable,
            disk_guid, ent_lba, num_ent, ent_sz, ent_crc,
        )
        struct.pack_into("<I", h, 16, zlib.crc32(h[0:92]) & 0xFFFFFFFF)
        return bytes(h)

    pri_hdr = make_hdr(1, total_lba - 1, 2)
    bak_hdr = make_hdr(total_lba - 1, 1, total_lba - 5)

    # gpt_both0.bin = Protective MBR (1) + Primary Header (1) + Primary Entries (4) + Backup Entries (4) + Backup Header (1) = 11 sectors = 45056 bytes
    blob = bytes(mbr) + pri_hdr + entries_4sec + entries_4sec + bak_hdr
    assert len(blob) == 11 * LBS == 45056
    return blob


def build_gpt_both0(userdata_bytes: int, win_gb: int, out_path: Path) -> None:
    if win_gb < 32:
        raise ValueError(f"Windows partition size must be at least 32 GiB (got {win_gb} GiB)")
    if userdata_bytes <= 0 or (userdata_bytes % LBS) != 0:
        raise ValueError(f"userdata size must be a positive multiple of {LBS} bytes (got {userdata_bytes})")
    if not (MIN_STOCK_USERDATA_BYTES <= userdata_bytes <= MAX_STOCK_USERDATA_BYTES):
        raise ValueError(
            f"Implausible stock userdata size: {userdata_bytes} bytes ({userdata_bytes / (1024**3):.2f} GiB); "
            "refusing to generate Dual-Boot GPT (verify --fastboot-hex and that device is on stock LUN 0 GPT)"
        )
    u_sectors = userdata_bytes // LBS
    last_usable = USERDATA_FIRST_LBA + u_sectors - 1

    esp_sec   = (300 * 1024 * 1024) // LBS        # 300 MiB (>65525 4K clusters for Windows FAT32)
    stage_sec = (9 * 1024 * 1024 * 1024) // LBS   # 9 GiB
    win_sec   = (win_gb * 1024 * 1024 * 1024) // LBS
    min_and   = (16 * 1024 * 1024 * 1024) // LBS
    need_sec  = esp_sec + stage_sec + win_sec
    if u_sectors < need_sec + min_and:
        raise ValueError(f"userdata too small ({u_sectors * LBS // (1024**3)} GiB) for {win_gb} GiB Windows + 9 GiB stage + 16 GiB Android!")

    new_u_last  = ((last_usable - need_sec) // 256) * 256 - 1
    if (new_u_last - USERDATA_FIRST_LBA + 1) < min_and:
        raise ValueError(
            f"userdata after 256-sector alignment would be below 16 GiB minimum ({(new_u_last - USERDATA_FIRST_LBA + 1) * LBS / (1024**3):.2f} GiB)"
        )
    esp_first   = new_u_last + 1
    esp_last    = esp_first + esp_sec - 1
    stage_first = esp_last + 1
    stage_last  = stage_first + stage_sec - 1
    win_first   = stage_last + 1
    win_last    = last_usable
    if win_first > win_last:
        raise ValueError(f"Invalid win11 LBA range: {win_first}..{win_last}")

    all_parts = list(OFFICIAL_PARTS_1_28) + [
        ("userdata", USERDATA_TYPE_HEX, USERDATA_UNIQUE_HEX, USERDATA_FIRST_LBA, new_u_last, 0),
        ("winesp",   ESP_TYPE_HEX,      uuid.uuid5(uuid.NAMESPACE_DNS, "sheng.lun0.winesp").bytes_le.hex(),   esp_first,   esp_last,   0),
        ("winstage", BASIC_TYPE_HEX,    uuid.uuid5(uuid.NAMESPACE_DNS, "sheng.lun0.winstage").bytes_le.hex(), stage_first, stage_last, 0),
        ("win11",    BASIC_TYPE_HEX,    uuid.uuid5(uuid.NAMESPACE_DNS, "sheng.lun0.win11").bytes_le.hex(),    win_first,   win_last,   0),
    ]
    assert len(all_parts) == 32

    blob = _pack_gpt_both0(all_parts, last_usable)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(blob)
    print(f"[OK] Generated {out_path} (45,056 bytes, 4K LBA, parts 1..28 preserved):")
    print(f"  part29 userdata : {USERDATA_FIRST_LBA}..{new_u_last} ({(new_u_last - USERDATA_FIRST_LBA + 1) * LBS // (1024**3)} GiB)")
    print(f"  part30 winesp   : {esp_first}..{esp_last} (300 MiB)")
    print(f"  part31 winstage : {stage_first}..{stage_last} (9 GiB)")
    print(f"  part32 win11    : {win_first}..{win_last} ({(win_last - win_first + 1) * LBS // (1024**3)} GiB)")


def compute_stock_userdata_bytes(
    userdata_bytes: int,
    winesp_bytes: int,
    winstage_bytes: int,
    win11_bytes: int,
    super_bytes: int | None = None,
) -> int:
    if super_bytes is not None and super_bytes != EXPECTED_SUPER_BYTES:
        raise ValueError(
            f"Unexpected partition-size:super ({super_bytes:#x} bytes, expected {EXPECTED_SUPER_BYTES:#x}). "
            "Refusing to overwrite LUN 0 GPT on an unrecognized partition layout!"
        )
    if winesp_bytes not in VALID_WINESP_BYTES:
        raise ValueError(
            f"Unrecognized winesp size ({winesp_bytes:#x} B; expected official SharkyWoA 256 MiB or 300 MiB). "
            "Refusing to guess disk geometry on a custom partition layout!"
        )
    if winstage_bytes != VALID_WINSTAGE_BYTES:
        raise ValueError(
            f"Unrecognized winstage size ({winstage_bytes:#x} B; expected official SharkyWoA 9 GiB / 0x240000000). "
            "Refusing to guess disk geometry on a custom partition layout!"
        )
    if userdata_bytes < MIN_DUAL_USERDATA_BYTES or userdata_bytes > MAX_STOCK_USERDATA_BYTES:
        raise ValueError(
            f"Out-of-range shrunk userdata size: {userdata_bytes} bytes (expected >= 16 GiB)"
        )
    if (userdata_bytes % LBS) != 0:
        raise ValueError(f"Invalid shrunk userdata size ({userdata_bytes:#x} B): not 4K-aligned")
    if ((USERDATA_FIRST_LBA + (userdata_bytes // LBS)) % 256) != 0:
        raise ValueError(
            f"Unaligned dual-boot userdata end LBA (userdata={userdata_bytes:#x} B; SharkyWoA gen_dual_gpt.py always "
            "aligns winesp start LBA = USERDATA_FIRST_LBA + userdata_sectors to 256 sectors / 1 MiB). "
            "Refusing to overwrite LUN 0 GPT on a non-SharkyWoA layout!"
        )
    if win11_bytes < MIN_DUAL_WIN11_BYTES or win11_bytes > MAX_STOCK_USERDATA_BYTES or (win11_bytes % LBS) != 0:
        raise ValueError(
            f"Invalid win11 size: {win11_bytes} bytes (expected 4K-aligned >= 32 GiB)"
        )
    # gen_dual_gpt.py always sets win_sec = integer GiB and shifts new_u_last down to a 256-sector boundary,
    # adding strictly 1..256 sectors (4 KiB..1 MiB) of alignment remainder to win11.
    win11_rem = (win11_bytes - LBS) % (1024 ** 3)
    if win11_rem >= 256 * LBS:
        raise ValueError(
            f"Unrecognized win11 geometry ({win11_bytes:#x} B; remainder above integer GiB is {(win11_rem + LBS):#x} B, "
            "expected 4 KiB..1 MiB from SharkyWoA gen_dual_gpt.py). Refusing to guess disk geometry on a custom layout!"
        )

    total = userdata_bytes + winesp_bytes + winstage_bytes + win11_bytes
    if (total % LBS) != 0 or not (MIN_STOCK_USERDATA_BYTES <= total <= MAX_STOCK_USERDATA_BYTES):
        raise ValueError(
            f"Computed stock userdata size {total} bytes ({total / (1024**3):.2f} GiB) is out of safe sheng LUN 0 range!"
        )
    return total


def parse_and_validate_gpt_both0(blob: bytes) -> tuple[dict, list[tuple[str, int, int, bytes, bytes, int] | None]]:
    """Unconditionally validate a 45,056-byte gpt_both0.bin (safe under python -O / PYTHONOPTIMIZE=1)."""
    if len(blob) != 11 * LBS:
        raise ValueError(f"GPT image must be exactly {11 * LBS} bytes (got {len(blob)} bytes)")
    mbr = blob[0:LBS]
    if mbr[510:512] != b"\x55\xAA":
        raise ValueError("Invalid protective MBR boot signature (expected 0x55AA)")
    boot_ind, _, part_type, _, start_lba, size_lba = struct.unpack_from("<B3sB3sII", mbr, 446)
    if boot_ind != 0x00 or part_type != 0xEE or start_lba != 1:
        raise ValueError(
            f"Invalid protective MBR entry (boot={boot_ind:#x}, type={part_type:#x}, start_lba={start_lba})"
        )
    if mbr[462:510] != b"\x00" * 48:
        raise ValueError("Hybrid MBR detected (non-zero MBR partition entries 2..4); pure protective MBR required")

    pri = blob[LBS:2 * LBS]
    ent_pri = blob[2 * LBS:6 * LBS]
    ent_bak = blob[6 * LBS:10 * LBS]
    bak = blob[10 * LBS:11 * LBS]
    if ent_pri != ent_bak:
        raise ValueError("Primary and backup GPT partition entry arrays do not match")
    if ent_pri[32 * 128:] != b"\x00" * (3 * LBS):
        raise ValueError("Non-zero padding after 32 GPT entries in partition entry array")

    def parse_hdr(h: bytes, label: str) -> dict:
        sig, rev, hsz, crc, rsv, my_lba, alt_lba, first_u, last_u, dguid, elba, npe, esz, ecrc = struct.unpack_from(
            "<8sIIIIQQQQ16sQIII", h, 0
        )
        if sig != b"EFI PART" or rev != 0x00010000 or hsz != 92 or rsv != 0:
            raise ValueError(f"Invalid {label} GPT header signature/revision/size")
        chk = bytearray(h[:92])
        struct.pack_into("<I", chk, 16, 0)
        if (zlib.crc32(chk) & 0xFFFFFFFF) != crc:
            raise ValueError(f"Corrupt {label} GPT header CRC32")
        if dguid.hex() not in STOCK_UNIQUE_GUIDS:
            raise ValueError(f"Unexpected {label} GPT Disk GUID")
        if npe != 32 or esz != 128:
            raise ValueError(f"Unexpected {label} GPT entry layout (npe={npe}, esz={esz})")
        if (zlib.crc32(ent_pri[:npe * esz]) & 0xFFFFFFFF) != ecrc:
            raise ValueError(f"Corrupt {label} GPT partition entry array CRC32")
        return {
            "disk_guid": dguid.hex(),
            "my_lba": my_lba,
            "alt_lba": alt_lba,
            "first_usable": first_u,
            "last_usable": last_u,
            "ent_lba": elba,
        }

    ph = parse_hdr(pri, "primary")
    bh = parse_hdr(bak, "backup")
    if ph["disk_guid"] != bh["disk_guid"]:
        raise ValueError("Primary and backup GPT Disk GUIDs do not match")
    if ph["my_lba"] != 1 or bh["alt_lba"] != 1:
        raise ValueError("Invalid primary/backup header LBA cross-reference")
    if ph["last_usable"] != bh["last_usable"] or ph["first_usable"] != 6 or bh["first_usable"] != 6:
        raise ValueError("Invalid primary/backup usable LBA bounds")
    expected_alt = ph["last_usable"] + 5
    if ph["alt_lba"] != expected_alt or bh["my_lba"] != expected_alt:
        raise ValueError("Invalid backup GPT header LBA placement")
    if ph["ent_lba"] != 2 or bh["ent_lba"] != ph["last_usable"] + 1:
        raise ValueError("Invalid primary/backup partition entry LBA placement")
    expected_mbr_size = min(expected_alt, 0xFFFFFFFF)
    if size_lba != expected_mbr_size:
        raise ValueError(f"Protective MBR size_lba mismatch ({size_lba} != {expected_mbr_size})")

    slots: list[tuple[str, int, int, bytes, bytes, int] | None] = []
    for idx in range(32):
        e = ent_pri[idx * 128:(idx + 1) * 128]
        t_guid = e[0:16]
        if t_guid == b"\x00" * 16:
            if e != b"\x00" * 128:
                raise ValueError(f"GPT slot {idx + 1} has zero TypeGUID but non-zero trailing fields")
            slots.append(None)
            continue
        u_guid = e[16:32]
        flba, llba, attrs = struct.unpack_from("<QQQ", e, 32)
        if flba > llba or flba < 6 or llba > ph["last_usable"]:
            raise ValueError(f"GPT slot {idx + 1} has invalid LBA range {flba}..{llba}")
        name = e[56:128].decode("utf-16le").split("\x00", 1)[0]
        slots.append((name, flba, llba, t_guid, u_guid, attrs))
    return ph, slots


def validate_backup_stock_gpt(blob: bytes) -> int:
    """Strictly validate a 45,056-byte stock sheng gpt_both0.bin backup by exact slot index; returns userdata bytes."""
    ph, slots = parse_and_validate_gpt_both0(blob)
    unique_guids = STOCK_UNIQUE_GUIDS[ph["disk_guid"]]
    for idx, (name, t_hex, _, flba, llba, attrs) in enumerate(OFFICIAL_PARTS_1_28):
        entry = slots[idx]
        if entry != (name, flba, llba, bytes.fromhex(t_hex), bytes.fromhex(unique_guids[idx]), attrs):
            raise ValueError(f"Backup GPT slot {idx + 1} does not match official sheng partition {name!r}")
    u_entry = slots[28]
    if u_entry is None:
        raise ValueError("Backup GPT slot 29 (userdata) is empty")
    u_name, u_flba, u_llba, u_tg, u_ug, u_attrs = u_entry
    if (
        u_name != "userdata"
        or u_flba != USERDATA_FIRST_LBA
        or u_llba != ph["last_usable"]
        or u_tg != bytes.fromhex(USERDATA_TYPE_HEX)
        or u_ug != bytes.fromhex(unique_guids[28])
        or u_attrs != 0
    ):
        raise ValueError("Backup GPT slot 29 does not match stock full-disk userdata entry")
    for idx in (29, 30, 31):
        if slots[idx] is not None:
            raise ValueError(f"Backup GPT slot {idx + 1} must be empty in stock 29-partition GPT")
    u_bytes = (u_llba - u_flba + 1) * LBS
    if not (MIN_STOCK_USERDATA_BYTES <= u_bytes <= MAX_STOCK_USERDATA_BYTES):
        raise ValueError(f"Backup GPT userdata size out of safe range: {u_bytes} bytes")
    return u_bytes


def build_stock_gpt_both0(total_userdata_bytes: int, out_path: Path, expected_size_out: Path | None = None) -> int:
    if total_userdata_bytes <= 0 or (total_userdata_bytes % LBS) != 0:
        raise ValueError(f"total_userdata_bytes must be positive 4K-aligned (got {total_userdata_bytes})")
    if not (MIN_STOCK_USERDATA_BYTES <= total_userdata_bytes <= MAX_STOCK_USERDATA_BYTES):
        raise ValueError(
            f"total_userdata_bytes {total_userdata_bytes} ({total_userdata_bytes / (1024**3):.2f} GiB) out of safe range!"
        )
    u_sectors = total_userdata_bytes // LBS
    last_usable = USERDATA_FIRST_LBA + u_sectors - 1
    all_parts = list(OFFICIAL_PARTS_1_28) + [
        ("userdata", USERDATA_TYPE_HEX, USERDATA_UNIQUE_HEX, USERDATA_FIRST_LBA, last_usable, 0),
    ]
    assert len(all_parts) == 29

    blob = _pack_gpt_both0(all_parts, last_usable)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(blob)
    if expected_size_out is not None:
        expected_size_out.parent.mkdir(parents=True, exist_ok=True)
        expected_size_out.write_text(f"{total_userdata_bytes}\n", encoding="ascii")

    print(f"[OK] Generated Stock Single-Boot Android GPT: {out_path} (45,056 bytes, 4K LBA, parts 1..28 preserved):")
    print(
        f"  part29 userdata : {USERDATA_FIRST_LBA}..{last_usable} "
        f"({total_userdata_bytes / (1024**3):.2f} GiB / 0x{total_userdata_bytes:x})"
    )
    print("  parts 30..32    : REMOVED (winesp / winstage / win11 reclaimed into userdata)")
    return total_userdata_bytes


def run_self_test() -> None:
    import tempfile

    assert parse_size_bytes("0x2c0000000", fastboot_hex=True) == EXPECTED_SUPER_BYTES
    assert parse_size_bytes("1200000000", fastboot_hex=True) == 0x1200000000
    assert parse_size_bytes("1200000000", fastboot_hex=False) == 1200000000

    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        # Test 128GB, 256GB, 512GB, 1TB representative LUN 0 userdata sizes (4K aligned)
        test_skus = [
            (105 * 1024**3 + 123 * LBS, 32),
            (224 * 1024**3 + 456 * LBS, 64),
            (462 * 1024**3 + 789 * LBS, 128),
            (938 * 1024**3 + 1023 * LBS, 256),
        ]
        for orig_udata, win_gb in test_skus:
            dual_bin = tmp / f"dual_{win_gb}.bin"
            stock_bin = tmp / f"stock_{win_gb}.bin"
            exp_txt = tmp / f"exp_{win_gb}.txt"

            build_gpt_both0(orig_udata, win_gb, dual_bin)
            ph_dual, slots_dual = parse_and_validate_gpt_both0(dual_bin.read_bytes())
            parts_dual = [s for s in slots_dual if s is not None]
            assert len(parts_dual) == 32
            by_name = {p[0]: (p[2] - p[1] + 1) * LBS for p in parts_dual}
            assert by_name["super"] == EXPECTED_SUPER_BYTES

            recomputed = compute_stock_userdata_bytes(
                userdata_bytes=by_name["userdata"],
                winesp_bytes=by_name["winesp"],
                winstage_bytes=by_name["winstage"],
                win11_bytes=by_name["win11"],
                super_bytes=by_name["super"],
            )
            assert recomputed == orig_udata

            build_stock_gpt_both0(recomputed, stock_bin, exp_txt)
            assert int(exp_txt.read_text(encoding="ascii").strip()) == orig_udata
            stock_raw = stock_bin.read_bytes()
            assert validate_backup_stock_gpt(stock_raw) == orig_udata
            ph_stock, slots_stock = parse_and_validate_gpt_both0(stock_raw)
            assert ph_stock["last_usable"] == ph_dual["last_usable"]
            assert ph_stock["alt_lba"] == ph_dual["alt_lba"]
            assert slots_stock[29] is None and slots_stock[30] is None and slots_stock[31] is None

            # Verify slot-29 -> slot-30 shift, hybrid MBR, & corrupted MBR type are REJECTED (P1-8, R3-#10)
            bad_mbr = bytearray(stock_raw)
            bad_mbr[446 + 4] = 0x83
            hybrid_mbr = bytearray(stock_raw)
            hybrid_mbr[462 + 4] = 0x83
            for bad_b in (bytes(bad_mbr), bytes(hybrid_mbr)):
                try:
                    validate_backup_stock_gpt(bad_b)
                    raise AssertionError("Should reject corrupted or hybrid MBR")
                except ValueError:
                    pass
            bad_slot = bytearray(stock_raw)
            ent_off = 2 * LBS
            bad_slot[ent_off + 29 * 128:ent_off + 30 * 128] = bad_slot[ent_off + 28 * 128:ent_off + 29 * 128]
            bad_slot[ent_off + 28 * 128:ent_off + 29 * 128] = b"\x00" * 128
            bad_slot[6 * LBS:10 * LBS] = bad_slot[2 * LBS:6 * LBS]
            new_ecrc = zlib.crc32(bad_slot[ent_off:ent_off + 32 * 128]) & 0xFFFFFFFF
            for h_off in (LBS, 10 * LBS):
                struct.pack_into("<I", bad_slot, h_off + 88, new_ecrc)
                struct.pack_into("<I", bad_slot, h_off + 16, 0)
                struct.pack_into("<I", bad_slot, h_off + 16, zlib.crc32(bad_slot[h_off:h_off + 92]) & 0xFFFFFFFF)
            try:
                validate_backup_stock_gpt(bytes(bad_slot))
                raise AssertionError("Should reject userdata moved from slot 29 to slot 30")
            except ValueError:
                pass

        # Negative build_gpt_both0 test: win_gb < 32 (P2-4)
        try:
            build_gpt_both0(224 * 1024**3, -1, tmp / "bad_win.bin")
            raise AssertionError("Should reject win_gb=-1")
        except ValueError:
            pass

    # Negative validation tests (including 64.5 GiB win11 P1-7 & 512M/2G custom layout)
    valid_shrunk_128g = (128 * 1024**3) - (USERDATA_FIRST_LBA % 256) * LBS
    valid_win64 = 64 * 1024**3 + 4096
    for bad_fn in (
        lambda: compute_stock_userdata_bytes(valid_shrunk_128g, 300 * 1024**2, 9 * 1024**3, valid_win64, super_bytes=0x100000000),
        lambda: compute_stock_userdata_bytes(valid_shrunk_128g, 512 * 1024**2, 2 * 1024**3, valid_win64, super_bytes=EXPECTED_SUPER_BYTES),
        lambda: compute_stock_userdata_bytes(valid_shrunk_128g, 300 * 1024**2, 9 * 1024**3, 64 * 1024**3 + 512 * 1024**2, super_bytes=EXPECTED_SUPER_BYTES),
        lambda: compute_stock_userdata_bytes(valid_shrunk_128g + 4096, 300 * 1024**2, 9 * 1024**3, valid_win64, super_bytes=EXPECTED_SUPER_BYTES),
        lambda: compute_stock_userdata_bytes(0, 300 * 1024**2, 9 * 1024**3, valid_win64, super_bytes=EXPECTED_SUPER_BYTES),
        lambda: compute_stock_userdata_bytes(valid_shrunk_128g + 512, 300 * 1024**2, 9 * 1024**3, valid_win64, super_bytes=EXPECTED_SUPER_BYTES),
        lambda: compute_stock_userdata_bytes(10 * 1024**3 - (USERDATA_FIRST_LBA % 256) * LBS, 300 * 1024**2, 9 * 1024**3, valid_win64, super_bytes=EXPECTED_SUPER_BYTES),
        lambda: compute_stock_userdata_bytes(valid_shrunk_128g, 300 * 1024**2, 9 * 1024**3, 16 * 1024**3 + 4096, super_bytes=EXPECTED_SUPER_BYTES),
        lambda: parse_size_bytes("0xZZZ", fastboot_hex=True),
    ):
        try:
            bad_fn()
            raise AssertionError("Expected ValueError for invalid input")
        except ValueError:
            pass

    print("[PASS] gen_dual_gpt.py self-test: 128GB/256GB/512GB/1TB dual<->stock roundtrip + strict MBR/slot/win11/python-O checks ALL PASSED!")


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate Dual-Boot or Stock-Android gpt_both0.bin for fastboot flash partition:0")
    ap.add_argument("--self-test", action="store_true", help="Run built-in dual-boot <-> stock GPT round-trip self-test")
    ap.add_argument("--restore-stock", action="store_true", help="Generate stock 29-partition single-boot Android gpt_both0.bin")
    ap.add_argument("--verify-userdata-size", default=None, help="Verify fastboot partition-size:userdata hex against --expected-size-file")
    ap.add_argument("--expected-size-file", type=Path, default=None, help="Path to expected userdata bytes file for --verify-userdata-size")
    ap.add_argument("--fastboot-hex", action="store_true", help="Parse partition sizes strictly as hexadecimal (fastboot getvar format)")
    ap.add_argument("--userdata-size", default=None, help="Current userdata partition size (from fastboot getvar partition-size:userdata)")
    ap.add_argument("--winesp-size", default=None, help="Current winesp partition size (for --restore-stock)")
    ap.add_argument("--winstage-size", default=None, help="Current winstage partition size (for --restore-stock)")
    ap.add_argument("--win11-size", default=None, help="Current win11 partition size (for --restore-stock)")
    ap.add_argument("--super-size", default=None, help="Current super partition size for layout validation (for --restore-stock)")
    ap.add_argument("--total-userdata-size", default=None, help="Direct full-disk stock userdata byte size (alternative to summing dual-boot parts)")
    ap.add_argument("--win-gb", type=int, default=64, help="Windows 11 partition size in GiB (default 64, dual-boot mode)")
    ap.add_argument("--out", type=Path, default=None, help="Output gpt_both0.bin path")
    ap.add_argument("--expected-size-out", type=Path, default=None, help="Write expected stock userdata byte count to file (for --restore-stock)")
    args = ap.parse_args()

    if args.self_test:
        run_self_test()
        return 0

    if args.verify_userdata_size is not None:
        if args.expected_size_file is None or not args.expected_size_file.is_file():
            raise SystemExit("[ERROR] --verify-userdata-size requires an existing --expected-size-file")
        expected = int(args.expected_size_file.read_text(encoding="ascii").strip())
        actual = parse_size_bytes(args.verify_userdata_size, fastboot_hex=True)
        if actual != expected:
            raise SystemExit(
                f"[ERROR] Post-flash userdata size mismatch! actual=0x{actual:x} ({actual} B) != expected=0x{expected:x} ({expected} B)"
            )
        print(f"[OK] Verified restored full-disk userdata size: {actual / (1024**3):.2f} GiB (0x{actual:x})")
        return 0

    if args.out is None:
        ap.error("--out is required unless --self-test or --verify-userdata-size is used")

    if args.restore_stock:
        if args.total_userdata_size is not None:
            total_bytes = parse_size_bytes(args.total_userdata_size, fastboot_hex=args.fastboot_hex)
            if args.super_size is not None:
                sup = parse_size_bytes(args.super_size, fastboot_hex=args.fastboot_hex)
                if sup != EXPECTED_SUPER_BYTES:
                    raise SystemExit(
                        f"[ERROR] Unexpected partition-size:super ({sup:#x}, expected {EXPECTED_SUPER_BYTES:#x})"
                    )
        else:
            missing = [
                flag for flag, val in (
                    ("--userdata-size", args.userdata_size),
                    ("--winesp-size", args.winesp_size),
                    ("--winstage-size", args.winstage_size),
                    ("--win11-size", args.win11_size),
                ) if not val
            ]
            if missing:
                ap.error(f"--restore-stock requires {', '.join(missing)} (or --total-userdata-size)")
            u_b = parse_size_bytes(args.userdata_size, fastboot_hex=args.fastboot_hex)
            e_b = parse_size_bytes(args.winesp_size, fastboot_hex=args.fastboot_hex)
            s_b = parse_size_bytes(args.winstage_size, fastboot_hex=args.fastboot_hex)
            w_b = parse_size_bytes(args.win11_size, fastboot_hex=args.fastboot_hex)
            sup_b = parse_size_bytes(args.super_size, fastboot_hex=args.fastboot_hex) if args.super_size else None
            total_bytes = compute_stock_userdata_bytes(u_b, e_b, s_b, w_b, super_bytes=sup_b)
        build_stock_gpt_both0(total_bytes, args.out, expected_size_out=args.expected_size_out)
        return 0

    if not args.userdata_size:
        ap.error("--userdata-size is required for Dual-Boot GPT generation")
    u_bytes = parse_size_bytes(args.userdata_size, fastboot_hex=args.fastboot_hex)
    build_gpt_both0(u_bytes, args.win_gb, args.out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
