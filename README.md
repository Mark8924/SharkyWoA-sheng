# SharkyWoA-sheng

English | [中文](README.zh-CN.md)

> [!CAUTION]
> **分发声明：请勿将本项目及其发布文件发布或转载至酷安，严禁使用任何中国的网盘进行分发。**

Windows 11 ARM64 UEFI, ACPI, signed drivers, GPU/video UMDs, and installer for Xiaomi Pad 6S Pro 12.4 (`sheng`, Qualcomm SM8550).

## Quick Start

- **Update on tablet**: extract the release archive and run `Update-OnTablet.bat` as Administrator.
- **Fresh install / restore Android** (Dual-Boot, Single-Boot, or Restore Android):
  - macOS / Linux: `./installer/install.sh`
  - Windows: `installer\install.bat`

## Clone

```bash
git clone --recurse-submodules https://github.com/SharkyWoA/SharkyWoA-sheng.git
```

## Components

- **UEFI & Kit**: [UEFI-sheng](https://github.com/SharkyWoA/UEFI-sheng), [SM8550Kit](https://github.com/SharkyWoA/SM8550Kit)
- **GPU & Display**: [Adreno740-KMD](https://github.com/SharkyWoA/Adreno740-KMD), [Adreno740-UMD-Mesa](https://github.com/SharkyWoA/Adreno740-UMD-Mesa), [Adreno740-D3D11-DXVK](https://github.com/SharkyWoA/Adreno740-D3D11-DXVK), [Adreno740-D3D12-VKD3D](https://github.com/SharkyWoA/Adreno740-D3D12-VKD3D)
- **Drivers**: [QcomAudio](https://github.com/SharkyWoA/QcomAudio), [QcomIris](https://github.com/SharkyWoA/QcomIris), [QcomCamera](https://github.com/SharkyWoA/QcomCamera), [QcomPower](https://github.com/SharkyWoA/QcomPower), [QcomSensors](https://github.com/SharkyWoA/QcomSensors), [QcomUsb](https://github.com/SharkyWoA/QcomUsb), [QcomWcn7850](https://github.com/SharkyWoA/QcomWcn7850), [SM8550Perf](https://github.com/SharkyWoA/SM8550Perf), [NovatekTouch](https://github.com/SharkyWoA/NovatekTouch), [NanosicKeyboard](https://github.com/SharkyWoA/NanosicKeyboard), [FpcFingerprint](https://github.com/SharkyWoA/FpcFingerprint), [GptGuard](https://github.com/SharkyWoA/GptGuard)

## Fingerprint Wake-on-Touch

A finger touch wakes the display during Modern Standby (screen off) and continues into a Windows Hello unlock:

- [FpcFingerprint](https://github.com/SharkyWoA/FpcFingerprint) `WinShengFpc` v1.0.50.1+ runs a low-power S0ix monitor (10 Hz GPIO poll, 20 ms debounce, high-level latch, no QTEE SMCs) and notifies `\Callback\ShengFpcWake`.
- [QcomPower](https://github.com/SharkyWoA/QcomPower) `ShengKeys` v2.3.1.0+ listens on that callback and emits the same HID System Wake Up pulse as Hall lid-open; a pending, committed, or physically closed lid (outside tablet mode) vetoes the wake.

Both drivers must be updated together. Contract: `src/WinShengFpcWakeIpc.h`, byte-identical in both repos.

## License

Licensed under the **GNU Affero General Public License v3.0 or later (`AGPL-3.0-or-later`)**. See [LICENSE](LICENSE).
