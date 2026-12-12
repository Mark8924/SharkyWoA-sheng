# FPC1553 Fingerprint Driver (WinShengFpc) — Integration

`components.toml` and the component table already declare `FpcFingerprint`
(`drivers/FpcFingerprint` submodule), but the release bundle does not ship the
built driver. This branch wires the first-boot installer so a package dropped
into `dist/drivers/FpcFingerprint/` is installed automatically.

## Package layout expected under `dist/drivers/FpcFingerprint/`

| File | Purpose |
|---|---|
| `WinShengFpc.sys` | ARM64 WDM WBDI driver (`ROOT\SHENG_FPC`, Class=Biometric) |
| `WinShengFpcEngine.dll` | WBF Engine Adapter -> `System32\WinBioPlugins\` |
| `WinShengFpc.inf` / `.cat` | driver package (test-signed, `CN=WinShengTest2026`) |
| `winsheng_fpc_test.cer` | trusted into ROOT + TrustedPublisher |
| `install_on_tablet.bat` | manual install (admin) |
| `create_root_dev.ps1` | SetupAPI device-node creation |
| `reload_driver.bat` / `grab_logs.bat` | hot reload / log collection |
| `optional_kbd_rpmb_fix/NanosicKeyboard.sys` | if the keyboard competes for RPMB listener `0x2000` |

## WinShengInit.ps1 STEP5G_FPC

On first boot (LocalSystem) the finalizer now:

1. trusts `winsheng_fpc_test.cer`
2. copies `WinShengFpcEngine.dll` to `System32\WinBioPlugins\`
3. copies `fpcsheng.elf` from the package if present
4. `pnputil /add-driver WinShengFpc.inf /install`
5. creates `ROOT\SHENG_FPC` via `create_root_dev.ps1`
6. starts `WbioSrvc`

Log: `C:\WinSheng\logs\winsheng_fpc.txt`; checkpoints `STEP5G_FPC_OK/_SKIP/_ERR`.

The step is a no-op when the package directory is absent, so existing
installations are unaffected.

## Firmware

`fpcsheng.elf` is proprietary Xiaomi/FPC/Qualcomm firmware and is **not** part
of this change. Extract it from the device (`/vendor/firmware/fpcsheng.elf` on
Android, or rebuild from the `modem_a/image/fpcsheng.mdt` + `.bNN` split images
by placing each segment at its ELF program-header offset) and either ship it in
`dist/Firmware/fpcsheng.elf` or drop it into `dist/drivers/FpcFingerprint/`.

## Verification (real device)

Xiaomi Pad 6S Pro 12.4, Windows 11 26H2 ARM64, single-slot dualboot: driver
installs, `Get-PnpDevice -Class Biometric` reports OK, Windows Hello enrollment
and fingerprint sign-in work. `--update-drivers` upgrade path was used
(`install.bat --update-drivers --flash-uefi dualboot`).
