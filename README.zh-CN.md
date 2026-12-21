# SharkyWoA-sheng

[English](README.md) | 中文

> [!CAUTION]
> **分发声明：请勿将本项目及其发布文件发布或转载至酷安，严禁使用任何中国的网盘进行分发。**

小米平板 6S Pro 12.4（`sheng`，高通 SM8550）的 Windows 11 ARM64 UEFI、ACPI、签名驱动、GPU/视频用户态驱动与安装工具。

## 快速开始

- **平板内更新**：解压 Release 压缩包，以管理员身份运行 `Update-OnTablet.bat`。
- **全新安装 / 恢复安卓单系统**（双系统、单系统、恢复安卓）：
  - macOS / Linux：`./installer/install.sh`
  - Windows：`installer\install.bat`

## 克隆仓库

```bash
git clone --recurse-submodules https://github.com/SharkyWoA/SharkyWoA-sheng.git
```

## 组件仓库

- **UEFI 与基础工具**：[UEFI-sheng](https://github.com/SharkyWoA/UEFI-sheng)、[SM8550Kit](https://github.com/SharkyWoA/SM8550Kit)
- **GPU 与显示**：[Adreno740-KMD](https://github.com/SharkyWoA/Adreno740-KMD)、[Adreno740-UMD-Mesa](https://github.com/SharkyWoA/Adreno740-UMD-Mesa)、[Adreno740-D3D11-DXVK](https://github.com/SharkyWoA/Adreno740-D3D11-DXVK)、[Adreno740-D3D12-VKD3D](https://github.com/SharkyWoA/Adreno740-D3D12-VKD3D)
- **驱动**：[QcomAudio](https://github.com/SharkyWoA/QcomAudio)、[QcomIris](https://github.com/SharkyWoA/QcomIris)、[QcomCamera](https://github.com/SharkyWoA/QcomCamera)、[QcomPower](https://github.com/SharkyWoA/QcomPower)、[QcomSensors](https://github.com/SharkyWoA/QcomSensors)、[QcomUsb](https://github.com/SharkyWoA/QcomUsb)、[QcomWcn7850](https://github.com/SharkyWoA/QcomWcn7850)、[SM8550Perf](https://github.com/SharkyWoA/SM8550Perf)、[NovatekTouch](https://github.com/SharkyWoA/NovatekTouch)、[NanosicKeyboard](https://github.com/SharkyWoA/NanosicKeyboard)、[FpcFingerprint](https://github.com/SharkyWoA/FpcFingerprint)、[GptGuard](https://github.com/SharkyWoA/GptGuard)

## 指纹触摸唤醒

息屏（Modern Standby）时触摸指纹传感器即可点亮屏幕，并继续完成 Windows Hello 解锁：

- [FpcFingerprint](https://github.com/SharkyWoA/FpcFingerprint) `WinShengFpc` v1.0.50.1+ 运行低功耗 S0ix 监视线程（10 Hz GPIO 轮询、20 ms 去抖、高电平锁存、无 QTEE SMC），检测到触摸后经 `\Callback\ShengFpcWake` 发出通知。
- [QcomPower](https://github.com/SharkyWoA/QcomPower) `ShengKeys` v2.3.1.0+ 监听该回调，发出与霍尔开盖相同的 HID System Wake Up 脉冲；盖合待定、已生效或物理合盖（非平板模式）时不唤醒。

两个驱动需同时更新。契约见两仓字节一致的 `src/WinShengFpcWakeIpc.h`。

## 许可证

本项目采用 **GNU Affero General Public License v3.0 或更高版本（`AGPL-3.0-or-later`）** 开源，详见 [LICENSE](LICENSE)。
