# SharkyWoA-sheng — Windows 11 26H2 ARM64 for Xiaomi Pad 6S Pro 12.4 (`sheng`, SM8550)

Modular open-source UEFI (**Sharky Boot Menu**), ACPI, signed ARM64 kernel drivers, native GPU/Video UMDs, and a **one-click Dual-Boot / Single-Boot Windows 11 26H2 ARM64 installer** (`.sh` for macOS/Linux) for the Xiaomi Pad 6S Pro 12.4 (`sheng`, Qualcomm SM8550 / Adreno 740).

> **Only prerequisite:** bring your own **Windows 11 26H2 ARM64 ISO**.

> [!NOTE]
> **RAM Variants / 内存版本支持：** 安装脚本内置 **8GB RAM**（`dist/UEFI-sheng.img`）与 **12GB RAM**（`dist/UEFI-sheng-12gb.img`）两套 UEFI 内存映射表，可在启动安装脚本时交互选择（或通过 `--ram 8` / `--ram 12` 指定）。16GB 机型暂未适配。

> [!CAUTION]
> **分发声明：请勿将本项目及其发布文件发布或转载至酷安，严禁使用任何中国的网盘进行分发。**

## Cloning with Submodules

All 16 modular repositories under [`SharkyWoA`](https://github.com/SharkyWoA) (the 4 split Adreno 740 GPU repos, all 10 peripheral/SoC drivers, `SM8550Kit`, and `UEFI-sheng`) are linked directly into this main repository via git submodules:

```bash
git clone --recurse-submodules https://github.com/SharkyWoA/SharkyWoA-sheng.git
```

## One-Click Installer (Dual-Boot or Single-Boot)

- **macOS / Linux**:
  ```bash
  ./installer/install.sh
  ```
- **Windows**:
  ```bat
  installer\install.bat
  ```

The interactive installer first prompts you to choose an operation:
1. **全新安装 / Fresh Install**:
   - **Dual-Boot**: preserves Android / HyperOS (`super`, shrunk `userdata`, stock `boot_a`/`boot_b`), native Fastboot `partition:0` GPT generation, custom Windows partition size (GB), and **Single-Slot Multi-OS Sharky Boot Menu** (`--flash-uefi dualboot`): patches your active HyperOS `boot_<slot>` in-place inside WinPE with `BootShim.Dualboot.bin` + `SILICIUM_UEFI*.fd` (zero slot switching; supports **Windows 11**, **HyperOS** via cold-reset-proof PMK8550 SDAM2 one-shot handoff in the same slot, auto-detected **Linux** ARM64 EFI loaders / BLS / `\sharky-boot.cfg`, and PMK8550 SDAM0 **Fastboot**).
   - **Single-Boot**: installs full-disk Windows 11 on `userdata` + `rescue` ESP.
   - Configures Windows username/password, extracts & splits `install.wim` into FAT32-safe `.swm` chunks, injects WinPE automation + `WinShengGptFix` + `WinShengUefiFlash` + `WinShengRebootFastboot` + all 12 signed drivers/UMDs/firmware + S4 Hibernate fix, and installs Windows 11 26H2 unattended.
2. **更新所有驱动 + UEFI / Update All Drivers + UEFI** (`./installer/install.sh --update-drivers` / `installer\install.bat --update-drivers`):
   - Preserves your existing Windows 11 installation, user data, and Android/HyperOS partitions (no repartitioning, no formatting `WIN11`, no `install.wim` extraction).
   - Boots a lightweight WinPE image (~1.4 GiB 4K-sector FAT32) to update all 12 signed SM8550 ARM64 drivers, Mesa/DXVK/vkd3d UMDs, ADSP/GPU/Wi-Fi firmware, trust certificates, and S4 Hibernate/power configuration offline, **automatically detects Single-Slot Dualboot (`EDK2-MSM`) or legacy 2-slot UEFI on `boot_a`/`boot_b` and updates in-place (or seamlessly migrates legacy 2-slot users to Single-Slot Dualboot when choosing `--flash-uefi dualboot`) with 100% readback verification while preserving your stock HyperOS kernel**, then reboots cleanly back into Windows 11.
3. **离线单槽位 `boot.img` 修补工具 / Offline Single-Slot `boot.img` Patcher**:
   - `python3 installer/patch_dualboot.py inspect <boot.img>`
   - `python3 installer/patch_dualboot.py patch --boot <stock_boot.img> --shim dist/BootShim.Dualboot.bin --fd dist/SILICIUM_UEFI.fd --out boot_dualboot.img`
   - `python3 installer/patch_dualboot.py unpatch --boot boot_dualboot.img --out boot_stock.img`

## Multi-Repository Architecture (`components.toml`)

### Adreno 740 GPU & Display Stack (Linked via Git Submodules)

| Component | Repository | Submodule Path | Role |
|---|---|---|---|
| GPU KMD | [`SharkyWoA/Adreno740-KMD`](https://github.com/SharkyWoA/Adreno740-KMD) | `drivers/adreno740/kmd` | WDDM 2.7 KMD (`Adreno740.sys` v2.13.4-v278): 3048×2032@120/144Hz zero-copy DPU9 scanout, per-device TTBR0 GpuMmu, GMU devfreq DCVS, 4-ring HW preemption, mainline `a7xx_submit`, FIFO syncobj & contiguous timeline semaphores |
| Vulkan & OpenGL UMD | [`SharkyWoA/Adreno740-UMD-Mesa`](https://github.com/SharkyWoA/Adreno740-UMD-Mesa) | `drivers/adreno740/umd/mesa_overlay` | Mesa 27.0 Turnip Vulkan 1.4 ICD (`vulkan_freedreno.dll`) + Zink OpenGL 4.6 WGL ICD (`adreno740_ogl.dll`) + `freedreno/drm/wddm` kernel transport |
| D3D11 Bridge UMD | [`SharkyWoA/Adreno740-D3D11-DXVK`](https://github.com/SharkyWoA/Adreno740-D3D11-DXVK) | `drivers/adreno740/umd/d3d11` | Pure-DXVK WDDM D3D11 UMD (`adreno740_d3d11umd.dll` ARM64X + `_x86.dll` WOW64) + Iris D3D11VA hardware video bridge (built on **DXVK** `doitsujin/dxvk` & `anonymix007/dxvk` `umd` branch, adapted from `Droid-VM/virtio-d3d11` and Turing Software LLC `triton`) |
| D3D12 Bridge UMD | [`SharkyWoA/Adreno740-D3D12-VKD3D`](https://github.com/SharkyWoA/Adreno740-D3D12-VKD3D) | `drivers/adreno740/umd/d3d12` | Clean-room WDDM D3D12 <-> `vkd3d-proton` / Turnip UMD bridge (`adreno740_d3d12umd.dll` ARM64X + `_x86.dll` WOW64) |

### Platform, Firmware & Peripheral Drivers (Linked via Git Submodules)

| Component | Repository | Submodule Path | Role |
|---|---|---|---|
| Core Kit | [`SharkyWoA/SM8550Kit`](https://github.com/SharkyWoA/SM8550Kit) | `kit/SM8550Kit` | Shared SM8550 MMIO, TLMM/GIC-600 self-heal, GENI SPI/I2C, SMMU, Clang+lld-link+osslsigncode toolchain |
| UEFI & ACPI | [`SharkyWoA/UEFI-sheng`](https://github.com/SharkyWoA/UEFI-sheng) | `uefi/UEFI-sheng` | Mu-Silicium UEFI, Sharky Boot Menu, UFS 4.0, PCIe0 ECAM, `SSDT_Sheng` ACPI tables |
| CPU & Thermal | [`SharkyWoA/SM8550Perf`](https://github.com/SharkyWoA/SM8550Perf) | `drivers/SM8550Perf` | 25 ms `schedutil` EPSS DVFS (L3/Silver/Gold/Prime), 14-zone `step_wise` TSENS v2, Modern Standby floor parking |
| Video Codec | [`SharkyWoA/QcomIris`](https://github.com/SharkyWoA/QcomIris) | `drivers/QcomIris` | SM8550 Iris VPU Gen2 H.264/HEVC/VP9/AV1 HW decode & 10-bit P010 HEVC Main10 encode + D3D11VA/MFT |
| Wi-Fi 7 & BT | [`SharkyWoA/QcomWcn7850`](https://github.com/SharkyWoA/QcomWcn7850) | `drivers/QcomWcn7850` | Qualcomm WCN7850 PCIe0 Wi-Fi 7 (MHI/GICv2m) + UART14 Bluetooth 5.3 |
| Audio & ADSP | [`SharkyWoA/QcomAudio`](https://github.com/SharkyWoA/QcomAudio) | `drivers/QcomAudio` | ADSP PIL, AudioReach, WCD9380, 6× CS35L43 speaker amps, PM8550B UCSI/battmgr & Xiaomi MiPPS |
| Power & Keys | [`SharkyWoA/QcomPower`](https://github.com/SharkyWoA/QcomPower) | `drivers/QcomPower` | Battery class miniport (IPC v2 health/SOH/FG1+FG2 mWh) + GPIO hardware keys |
| Touch & Pen | [`SharkyWoA/NovatekTouch`](https://github.com/SharkyWoA/NovatekTouch) | `drivers/NovatekTouch` | Novatek NT36532E GENI SPI touchscreen + Xiaomi Pen stylus + GSIV 240 self-heal |
| Keyboard | [`SharkyWoA/NanosicKeyboard`](https://github.com/SharkyWoA/NanosicKeyboard) | `drivers/NanosicKeyboard` | Nanosic WN8030 POGO keyboard, touchpad, backlight + QTEE DevAuth + GSIV 240 self-heal |
| Sensors | [`SharkyWoA/QcomSensors`](https://github.com/SharkyWoA/QcomSensors) | `drivers/QcomSensors` | SSC FastRPC QSH ALS ambient light sensor, IMU, Hall lid sensor + GSIV 240 self-heal |
| Camera | [`SharkyWoA/QcomCamera`](https://github.com/SharkyWoA/QcomCamera) | `drivers/QcomCamera` | Titan 780 MIPI CSI-2 AVStream dual-camera (Rear S5KJN1 50 MP + Front OV32D40 32 MP) |
| USB-C & DP | [`SharkyWoA/QcomUsb`](https://github.com/SharkyWoA/QcomUsb) | `drivers/QcomUsb` | SM8550 DWC3 USB3 + Parade PS5169 DP Alt-Mode repeated-start I2C mux |

## Local Toolchains

- **UEFI**: `docker exec winuefi-builder bash /winuefi/scripts/build_local.sh` (~11s)
- **Adreno 740 KMD**: `bash drivers/adreno740/scripts/build_kmd_local.sh` (~4s, Clang + `lld-link` + WDK 10.0.26100 + `osslsigncode`)
- **Modular SM8550 Drivers**: `python3 scripts/build_all_drivers.py` (~5s)

## License

This project is free software: you can redistribute it and/or modify it under the terms of the **GNU Affero General Public License** as published by the Free Software Foundation, either **version 3** of the License, or (at your option) any later version (`AGPL-3.0-or-later`).

This program is distributed in the hope that it will be useful, but **WITHOUT ANY WARRANTY**; without even the implied warranty of **MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE**. See the [LICENSE](LICENSE) file for the full GNU Affero General Public License v3.0 text.

Upstream third-party projects used by individual components (such as DXVK under zlib, `triton` under MIT, Mesa 3D under MIT, and `vkd3d-proton` under LGPL-2.1) retain their respective upstream licenses.
