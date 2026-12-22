"""Apply Qualcomm-style device labels while staging built driver INFs.

The source repositories keep their original provider, version, and catalog
metadata.  This helper changes only the device display strings in the copied
INF that is about to be cataloged by the normal build pipeline.
"""

from __future__ import annotations

from pathlib import Path
import re
import shutil


# These are the strings used by each INF's model section.  Service names and
# disk labels stay as shipped by the source repository.
DEVICE_LABELS: dict[str, str] = {
    "Adreno740": "Qualcomm(R) Adreno(TM) 740",
    "QcomAudio": "Qualcomm(R) Aqstic(TM) Audio Adapter Device",
    "QcomCamera": "Qualcomm(R) Spectra(TM) ISP Camera Platform Device",
    "QcomIris": "Qualcomm(R) Iris Video Codec Device",
    "QcomPower": "Qualcomm(R) Power Management Battery Miniclass Device",
    "QcomSensors": "Qualcomm(R) Sensor Platform Device",
    "QcomUsb": "Qualcomm(R) USB Type-C Device",
    "QcomWcn7850": "Qualcomm(R) WCN7850 Wireless Connectivity Device",
    "SM8550Perf": "Qualcomm(R) CPU Performance and Thermal Management Device",
}


# The source INF key differs between packages.  Keeping the key mapping here
# makes the edit explicit and prevents accidental Provider or DriverVer edits.
DEVICE_KEYS: dict[str, str] = {
    "Adreno740": "Desc",
    "QcomAudio": "QcomAudio.DeviceDesc",
    "QcomCamera": "DeviceDesc",
    "QcomIris": "DevDesc",
    "QcomPower": "DeviceName",
    "QcomSensors": "DeviceDesc",
    "QcomUsb": "DeviceDesc",
    "QcomWcn7850": "DeviceDesc",
    "SM8550Perf": "DeviceDesc",
}


_STRINGS_SECTION = re.compile(rb"(?im)^\[strings\][ \t]*\r?\n")


def _replace_string_value(section: bytes, key: str, value: str) -> tuple[bytes, int]:
    pattern = re.compile(
        rb"(?im)^([ \t]*" + re.escape(key.encode("ascii"))
        + rb"[ \t]*=[ \t]*\")[^\"\r\n]*(\"[ \t]*(?:\r?\n|$))"
    )
    return pattern.subn(lambda match: match.group(1) + value.encode("ascii") + match.group(2), section)


def stage_inf(source: Path, destination: Path) -> None:
    """Copy ``source`` to ``destination`` and replace its device label.

    Unmapped helper INFs are copied byte-for-byte.  Mapped INFs must contain
    one matching key inside ``[Strings]``.  The function preserves the source
    encoding, BOM, and line endings so catalog inputs remain deterministic.
    """

    package = source.stem
    label = DEVICE_LABELS.get(package)
    if label is None:
        shutil.copyfile(source, destination)
        return

    data = source.read_bytes()
    marker = _STRINGS_SECTION.search(data)
    if marker is None:
        raise ValueError(f"{source}: missing [Strings] section")
    key = DEVICE_KEYS[package]
    strings_start = marker.end()
    tail_match = re.search(rb"(?im)^\[[^\]\r\n]+\][ \t]*(?:\r?\n|$)", data[strings_start:])
    strings_end = strings_start + tail_match.start() if tail_match else len(data)
    strings = data[strings_start:strings_end]
    updated, count = _replace_string_value(strings, key, label)
    if count != 1:
        raise ValueError(f"{source}: expected one [Strings] value for {key}, found {count}")
    destination.write_bytes(data[:strings_start] + updated + data[strings_end:])

