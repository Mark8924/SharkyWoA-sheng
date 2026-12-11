# SharkyWoA-sheng: Windows 11 26H2 ARM64 for Xiaomi Pad 6S Pro 12.4 (`sheng`, SM8550)

> [!CAUTION]
> **分发声明：请勿将本项目及其发布文件发布或转载至酷安，严禁使用任何中国的网盘进行分发。**

Modular open-source UEFI (**Sharky Boot Menu**), ACPI, signed ARM64 kernel drivers, native GPU/Video UMDs, and a **one-click Dual-Boot / Single-Boot Windows 11 26H2 ARM64 installer** (`.sh` for macOS/Linux and `.bat` for Windows) for the Xiaomi Pad 6S Pro 12.4 (`sheng`, Qualcomm SM8550 / Adreno 740).

> **Only prerequisite:** bring your own **Windows 11 26H2 ARM64 ISO**.

> [!NOTE]
> **RAM Variants:** The installer supports **8GB**, **12GB**, and **16GB** UEFI memory-map images (`dist/UEFI-sheng.img`, `dist/UEFI-sheng-12gb.img`, and `dist/UEFI-sheng-16gb.img`). Select a variant interactively or pass `--ram 8`, `--ram 12`, or `--ram 16`.

## Cloning with Submodules

All 18 modular repositories under [`SharkyWoA`](https://github.com/SharkyWoA) (the 4 split Adreno 740 GPU repos, 12 peripheral/SoC/storage/biometric drivers, `SM8550Kit`, and `UEFI-sheng`) are linked directly into this repository via git submodules:

```bash
git clone --recurse-submodules https://github.com/SharkyWoA/SharkyWoA-sheng.git
```

## One-Click Installer & Direct On-Tablet Updater

### Already running Windows on the tablet? (Recommended — Zero PC / Zero Fastboot)
Download and extract the release ZIP directly on your Xiaomi Pad 6S Pro, then double-click:
```bat
Update-OnTablet.bat
```
- **No PC, no Python, no USB cable, no Fastboot needed.**
- Automatically trusts the signing certificate, updates all signed ARM64 drivers (`pnputil`), 64/32-bit GPU/Video UMDs, firmware, `WinShengGptGuard`, `ShengSurfaceMode` tray helper, USB3/Wi-Fi/SAN policy settings (`WinShengInit.ps1`), and optionally updates UEFI / Dual-Boot in-place (`WinShengUefiFlash.exe --auto` with dry-run + readback verification).

### Fresh Install or PC Fastboot Recovery (Dual-Boot or Single-Boot)
- **macOS / Linux**:
  ```bash
  ./installer/install.sh
  ```
- **Windows PC**:
  ```bat
  installer\install.bat
  ```

The interactive installer supports three workflows:

1. **Fresh Install**:
   - **Dual-Boot**: Shrinks `userdata` while preserving Android/HyperOS, patches the active `boot_<slot>` in-place for the Single-Slot **Sharky Boot Menu** (Windows 11, HyperOS including HyperOS 4.0 `gzip`+`ramdisk`, Linux ARM64, and Fastboot), and installs Windows 11 26H2 unattended with all signed drivers, UMDs, firmware, and `WinShengGptGuard`.
   - **Single-Boot**: Installs full-disk Windows 11 on `userdata` + `rescue` ESP.
2. **Update Drivers + UEFI** (`--update-drivers`):
   - Updates all signed drivers, UMDs, firmware, `WinShengGptGuard`, and UEFI/Dual-Boot in-place via lightweight WinPE without wiping Windows, user data, or HyperOS (also migrates legacy 2-slot setups via `--flash-uefi dualboot`).
3. **Offline `boot.img` Patcher**:
   ```bash
   python3 installer/patch_dualboot.py inspect <boot.img>
   python3 installer/patch_dualboot.py patch --boot <stock_boot.img> --shim dist/BootShim.Dualboot.bin --fd dist/SILICIUM_UEFI.fd --out boot_dualboot.img
   python3 installer/patch_dualboot.py unpatch --boot boot_dualboot.img --out boot_stock.img
   ```

## Multi-Repository Architecture (`components.toml`)

### Adreno 740 GPU & Display Stack (Linked via Git Submodules)

| Component | Repository | Submodule Path | Role |
|---|---|---|---|
| GPU KMD | [`SharkyWoA/Adreno740-KMD`](https://github.com/SharkyWoA/Adreno740-KMD) | `drivers/adreno740/kmd` | WDDM 2.7 KMD (`Adreno740.sys` v2.18.4.0): 3048x2032@60/120/144Hz flicker-free Dual-DSI DFPS, hardware QSEED4 2K/1080p zero-copy scaling + bilinear fallback, zero-copy DPU9 scanout & MPO3 pacing, high-res Node 0 telemetry pacing, external DisplayPort + USB3 dock coexistence, second-screen-only pen power-keep, per-device TTBR0 GpuMmu, GMU devfreq DCVS, 4-ring HW preemption, mainline `a7xx_submit`, FIFO syncobj & contiguous timeline semaphores |
| Vulkan & OpenGL UMD | [`SharkyWoA/Adreno740-UMD-Mesa`](https://github.com/SharkyWoA/Adreno740-UMD-Mesa) | `drivers/adreno740/umd/mesa_overlay` | Mesa 27.0 Turnip Vulkan 1.4 ICD (`vulkan_freedreno.dll`) + Zink OpenGL 4.6 WGL ICD (`adreno740_ogl.dll`) + `freedreno/drm/wddm` kernel transport |
| D3D11 Bridge UMD | [`SharkyWoA/Adreno740-D3D11-DXVK`](https://github.com/SharkyWoA/Adreno740-D3D11-DXVK) | `drivers/adreno740/umd/d3d11` | Pure-DXVK WDDM D3D11 UMD (`adreno740_d3d11umd.dll` ARM64X + `_x86.dll` WOW64) + Iris D3D11VA hardware video bridge (built on **DXVK** `doitsujin/dxvk` & `anonymix007/dxvk` `umd` branch, adapted from `Droid-VM/virtio-d3d11` and Turing Software LLC `triton`) |
| D3D12 Bridge UMD | [`SharkyWoA/Adreno740-D3D12-VKD3D`](https://github.com/SharkyWoA/Adreno740-D3D12-VKD3D) | `drivers/adreno740/umd/d3d12` | Clean-room WDDM D3D12 <-> `vkd3d-proton` / Turnip UMD bridge (`adreno740_d3d12umd.dll` ARM64X + `_x86.dll` WOW64) |

### Platform, Storage, Firmware & Peripheral Drivers

| Component | Repository | Submodule Path | Role |
|---|---|---|---|
| Core Kit | [`SharkyWoA/SM8550Kit`](https://github.com/SharkyWoA/SM8550Kit) | `kit/SM8550Kit` | Shared SM8550 MMIO, TLMM/GIC-600 self-heal, GENI SPI/I2C, SMMU, Clang+lld-link+osslsigncode toolchain |
| UEFI & ACPI | [`SharkyWoA/UEFI-sheng`](https://github.com/SharkyWoA/UEFI-sheng) | `uefi/UEFI-sheng` | Mu-Silicium UEFI, Sharky Boot Menu, UFS 4.0, UEFI `[GPT-GUARD]`, PCIe0 ECAM, `SSDT_Sheng` ACPI tables |
| UFS GPT Filter | [`SharkyWoA/GptGuard`](https://github.com/SharkyWoA/GptGuard) | `drivers/GptGuard` | Standalone Boot-Start Disk Class Upper Filter (`WinShengGptGuard.sys` v1.0.0.0) positioned below `partmgr.sys` and above `disk.sys` to intercept and fix Win11 26H2 `partmgr.sys` 4K UFS Primary GPT corruption in-flight |
| CPU & Thermal | [`SharkyWoA/SM8550Perf`](https://github.com/SharkyWoA/SM8550Perf) | `drivers/SM8550Perf` | 25 ms `schedutil` EPSS DVFS (L3/Silver/Gold/Prime), 14-zone `step_wise` TSENS v2, PCIe0 GIC-600 MSI self-heal, Modern Standby floor parking (`SM8550Perf.sys` v2.3.0.0) |
| Video Codec | [`SharkyWoA/QcomIris`](https://github.com/SharkyWoA/QcomIris) | `drivers/QcomIris` | SM8550 Iris VPU Gen2 H.264/HEVC/VP9/AV1 HW decode & 10-bit P010 HEVC Main10 encode + D3D11VA/MFT |
| Wi-Fi 7 & BT | [`SharkyWoA/QcomWcn7850`](https://github.com/SharkyWoA/QcomWcn7850) | `drivers/QcomWcn7850` | Qualcomm WCN7850 PCIe0 Wi-Fi 7 (MHI/GICv2m) + UART14 Bluetooth 5.3 |
| Audio & ADSP | [`SharkyWoA/QcomAudio`](https://github.com/SharkyWoA/QcomAudio) | `drivers/QcomAudio` | ADSP PIL, AudioReach, WCD9380, 6x CS35L43 speaker amps with PixelOS `speaker_landscape` fixed-point EQ & tweeter balance (`QcomAudio.sys` v2.3.8.0), PM8550B UCSI/battmgr & Xiaomi MiPPS |
| Power & Keys | [`SharkyWoA/QcomPower`](https://github.com/SharkyWoA/QcomPower) | `drivers/QcomPower` | Battery class miniport (IPC v2 health/SOH/FG1+FG2 mWh) + GPIO hardware keys |
| Touch & Pen | [`SharkyWoA/NovatekTouch`](https://github.com/SharkyWoA/NovatekTouch) | `drivers/NovatekTouch` | Novatek NT36532E GENI SPI touchscreen + Xiaomi Pen stylus + GSIV 240 self-heal |
| Keyboard | [`SharkyWoA/NanosicKeyboard`](https://github.com/SharkyWoA/NanosicKeyboard) | `drivers/NanosicKeyboard` | Nanosic WN8030 POGO keyboard, touchpad, backlight, tablet/desktop mode switcher + shared QTEE RPMB/DevAuth + GSIV 240 self-heal |
| Fingerprint | [`SharkyWoA/FpcFingerprint`](https://github.com/SharkyWoA/FpcFingerprint) | `drivers/FpcFingerprint` | FPC1553 / FPC1020 Windows Hello WBDI fingerprint sensor driver (`WinShengFpc` v1.0.47.0) with atomic template persistence, standby wake recovery & shared QTEE/RPMB coordination |
| Sensors | [`SharkyWoA/QcomSensors`](https://github.com/SharkyWoA/QcomSensors) | `drivers/QcomSensors` | SSC FastRPC QSH ALS ambient light sensor, IMU, Hall lid sensor + GSIV 240 self-heal |
| Camera | [`SharkyWoA/QcomCamera`](https://github.com/SharkyWoA/QcomCamera) | `drivers/QcomCamera` | Titan 780 MIPI CSI-2 AVStream dual-camera (Rear S5KJN1 50 MP + Front OV32D40 32 MP) |
| USB-C & DP | [`SharkyWoA/QcomUsb`](https://github.com/SharkyWoA/QcomUsb) | `drivers/QcomUsb` | SM8550 DWC3 USB3 + Parade PS5169 DP Alt-Mode repeated-start I2C mux |

## Local Toolchains

- **UEFI**: `docker exec winuefi-builder bash /winuefi/scripts/build_local.sh` (~11s)
- **16GB UEFI image and firmware**: Download `UEFI-sheng-16gb.img` and `SILICIUM_UEFI_16GB.fd` from the `uefi-sheng-artifacts` artifact produced by the UEFI-sheng GitHub Actions workflow, then place them in `dist/` for the installer.
- **Adreno 740 KMD**: `bash drivers/adreno740/scripts/build_kmd_local.sh` (~4s, Clang + `lld-link` + WDK 10.0.26100 + `osslsigncode`)
- **Modular SM8550 Drivers**: `python3 scripts/build_all_drivers.py` (~5s)

## License

This project is free software: you can redistribute it and/or modify it under the terms of the **GNU Affero General Public License** as published by the Free Software Foundation, either **version 3** of the License, or (at your option) any later version (`AGPL-3.0-or-later`).

This program is distributed in the hope that it will be useful, but **WITHOUT ANY WARRANTY**; without even the implied warranty of **MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE**. See the [LICENSE](LICENSE) file for the full GNU Affero General Public License v3.0 text.

Upstream third-party projects used by individual components (such as DXVK under zlib, `triton` under MIT, Mesa 3D under MIT, and `vkd3d-proton` under LGPL-2.1) retain their respective upstream licenses.
