#!/usr/bin/env python3
"""Build signed ARM64 packages on macOS or Linux without writing to submodules."""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from scripts.release_signing import KIT, ROOT, Signer, tool
from scripts import verify_release_package as verify
from scripts.driver_inf_labels import stage_inf

DRIVERS = [
    ("WinShengGptGuard",["src/WinShengGptGuard.c"], [
        "ntoskrnl.exe:IoBuildDeviceIoControlRequest,IoBuildSynchronousFsdRequest,IoAllocateMdl,IoFreeMdl,MmBuildMdlForNonPagedPool,MmMapLockedPagesSpecifyCache",
        "HAL.dll:KeGetCurrentIrql",
    ]),
    ("SM8550Perf",      ["src/SM8550Perf.c"], [
        "ntoskrnl.exe:ZwOpenKey,ZwQueryValueKey,ZwCreateKey,ZwSetValueKey",
        "HAL.dll:KeGetCurrentIrql",
    ]),
    ("NovatekTouch",    ["src/NovatekTouch.c", "src/NvtTouchCore.c", "src/NvtProtocol.c", "src/GeniSpi.c"], ["hidclass.sys:HidRegisterMinidriver", "ntoskrnl.exe:KeGetCurrentThread,KeSetPriorityThread"]),
    ("NanosicKeyboard", ["src/NanosicKeyboard.c", "src/GeniI2c.c", "src/QcomRpmh.c", "src/Wn8030.c", "src/QcomDevAuth.c"], ["ntoskrnl.exe:IoInvalidateDeviceRelations,ObfReferenceObject,IoGetDeviceInterfaces,ZwOpenKey,ZwQueryValueKey,ZwCreateKey,ZwSetValueKey,ExAllocateTimer,ExSetTimer,ExCancelTimer,ExDeleteTimer,KeGetCurrentThread,KeSetPriorityThread,ZwWaitForSingleObject"]),
    ("QcomPower",       ["src/QcomPower.c", "src/QcomSmem.c", "src/QcomGlink.c", "src/ShengBattmgr.c"], ["battc.sys:BatteryClassInitializeDevice,BatteryClassIoctl,BatteryClassStatusNotify,BatteryClassSystemControl,BatteryClassQueryWmiDataBlock,BatteryClassUnload", "wmilib.sys:WmiCompleteRequest"]),
    ("QcomWcn7850",     ["src/QcomWcn7850.c", "src/QcomRpmh.c", "src/MhiBoot.c"], []),
    ("QcomUsb",         ["src/QcomUsb.c"], []),
    ("M80pKeys", ["M80pKeysWdm.c"], [
        "ntoskrnl.exe:MmMapLockedPagesSpecifyCache,ZwCreateKey,ZwSetValueKey,KeInitializeTimer,KeSetTimerEx,KeCancelTimer,KeInitializeDpc",
    ]),
    ("ShengKeys", ["src/ShengKeys.c"], ["hidclass.sys:HidRegisterMinidriver"]),
    ("QcomBt7850", ["src/QcomBt7850.c"], ["ntoskrnl.exe:KeGetCurrentThread,KeSetPriorityThread"]),
    ("WinShengFpc", ["src/WinShengFpc.c", "src/QteeFpc.c", "src/QcomRpmh.c"],
     ["ntoskrnl.exe:ZwSetInformationFile,RtlFreeUnicodeString,IoRegisterDeviceInterface,IoSetDeviceInterfaceState,ZwWaitForSingleObject,IoCreateSystemThread"]),
    ("QcomSensors", ["src/QcomSensors.c", "src/sns_adsp_hw.c", "src/qcom_adsp/*.c"],
     ["hidclass.sys:HidRegisterMinidriver"]),
    ("QcomIris", ["kmd/QcomIris.c", "src/*.c", "kits/sm8550/*.c", "kits/ArmSmmu4K/*.c"], [
        "ntoskrnl.exe:IoFreeMdl,IoGetCurrentProcess,MmAllocatePagesForMdlEx,MmFreePagesFromMdl,MmMapLockedPagesSpecifyCache,MmUnmapLockedPages",
    ]),
]

SOURCE_DIRS = {
    "WinShengGptGuard": "GptGuard",
    "WinShengFpc": "FpcFingerprint",
    "M80pKeys": "NovatekTouch/tools/pen-buttons",
    "ShengKeys": "QcomPower",
    "QcomBt7850": "QcomWcn7850",
}
WDK_DRIVERS = {
    "QcomCamera": (["QcomCamera.c", "camss_core.c"], "ks"),
    "QcomAudio": (["qcom_audio.cpp", "qcom_aud_hw.c", "qcom_mic_hw.c", "qcom_battmgr_mipps.c",
                   "qcom_qrtr_servloc.c", "scm_arm64.S"], "portcls"),
}
PEN_FILES = (
    "arm64-preferred.manifest", "Build-PenTools.ps1", "Install-PenTasks.ps1",
    "FindFocusPen.cs", "M80pPressureBridge.cs", "Start-PenBridge.ps1", "Pair-FocusPen.ps1",
    "Run-PenTask.vbs", "pen-buttons/M80pPenButtons.cs", "pen-buttons/Start-PenButtons.ps1",
    "pen-dock/M80pPenDock.cs", "pen-dock/ReadPenBattery.cs", "pen-dock/Watch-PenDock.ps1",
    "pen-dock/Get-PenDockState.ps1", "pen-dock/PenPlacement.ps1", "pen-dock/PenTelemetry.ps1",
)
SURFACE_FILES = ("ShengSurfaceMode.cs", "AudioEqForm.cs", "GraphicsCompatForm.cs",
                 "FpsHudForm.cs", "Start-SurfaceMode.ps1", "README.md")
TARGET = "--target=aarch64-pc-windows-msvc"
CFLAGS = [TARGET, "-ffreestanding", "-fno-stack-protector", "-mno-stack-arg-probe", "-O2", "-Werror"]


def kit_driver(name, src, patterns, imports, out):
    cmd = [sys.executable, KIT / "tools/win_arm64_build.py", "--name", name,
           "--out-dir", out, "--no-sign", "--include", src / "src"]
    if name == "QcomIris":
        for sub in ("kmd/kmd_inc", "kmd", "include", "shim", "kits/sm8550", "kits/ArmSmmu4K"):
            cmd.extend(["--include", src / sub])
    for pattern in patterns:
        files = sorted(src.glob(pattern))
        if not files:
            raise FileNotFoundError(src / pattern)
        for f in files:
            cmd.extend(["--src", f])
    for spec in imports:
        cmd.extend(["--import-lib", spec])
    subprocess.run(cmd, check=True)
    return out / f"{name}.sys"


def wdk_driver(name, src, out, wdk):
    # Linux filesystems are case-sensitive, unlike WDK #include directives.
    inc = max(p for p in (wdk / "Include").glob("10.*") if (p / "km/ntddk.h").exists())
    lib = next(p for p in (wdk / "Lib" / inc.name / "km").iterdir() if p.name.lower() == "arm64")
    libs = {p.stem.lower(): p for p in lib.iterdir() if p.suffix.lower() == ".lib"}
    flags = [*CFLAGS, "-D_KERNEL_MODE", "-D_ARM64_", "-DARM64", "-DWINNT", "-D_WIN32_WINNT=0x0A00",
             "-DNTDDI_VERSION=0x0A000010", "-DPOOL_ZERO_DOWN_LEVEL_SUPPORT=1"]
    for sub in ("km", "km/crt", "shared"):
        flags += ["-isystem", inc / sub]
    if sys.platform.startswith("linux"):
        overlay = out / "wdk.json"
        headers = [{"type": "file", "name": str(p), "external-contents": str(p)}
                   for sub in ("km", "shared") for p in (inc / sub).rglob("*") if p.is_file()]
        overlay.write_text(json.dumps({"version": 0, "case-sensitive": False, "roots": headers}))
        flags += ["-ivfsoverlay", overlay, "-Wno-nonportable-include-path"]
    sources, library = WDK_DRIVERS[name]
    objects = []
    for file in sources:
        obj = out / (Path(file).stem + ".obj")
        opts = flags.copy()
        if file.endswith(".cpp"):
            opts += ["-fno-exceptions", "-fno-rtti", "-fno-sized-deallocation", "-Wno-microsoft-exception-spec", "-Wno-writable-strings"]
        elif file == "QcomCamera.c":
            opts += ["-Wno-incompatible-pointer-types-discards-qualifiers"]
        elif file.endswith(".S"):
            opts = [TARGET]
        subprocess.run([os.environ["WIN_CC"], *opts, "-c", src / "src" / file, "-o", obj], check=True)
        objects.append(obj)
    binary = out / f"{name}.sys"
    subprocess.run([os.environ["WIN_LLD"], "/driver", "/subsystem:native,10.00", "/entry:DriverEntry",
                    "/nodefaultlib", "/dynamicbase", "/fixed:no", "/integritycheck", "/tsaware:no",
                    "/timestamp:0", f"/out:{binary}", *objects,
                    *(libs[k] for k in ("ntoskrnl", "hal", library, "ksguid", "libcntpr"))], check=True)
    return binary


def user_pe(src, out, engine=False):
    binary = out / (src.stem + (".dll" if engine else ".exe"))
    obj = binary.with_suffix(".obj")
    subprocess.run([os.environ["WIN_CC"], *CFLAGS, "-fno-builtin", f"-I{KIT / 'include'}",
                    "-c", src, "-o", obj], check=True)
    imports = {
        "kernel32": "CreateFileA CreateFileW ReadFile WriteFile DeviceIoControl SetFilePointerEx FlushFileBuffers "
                    "CloseHandle GetStdHandle GetLastError GetCommandLineW ExitProcess GetFileSizeEx "
                    "VirtualAlloc VirtualFree GetModuleHandleW GetProcAddress Sleep LoadLibraryW "
                    "GetSystemPowerStatus GetProcessHeap HeapAlloc HeapFree CreateEventW GetOverlappedResult",
        "advapi32": "RegOpenKeyExW RegCreateKeyExW RegQueryValueExW RegSetValueExW RegCloseKey",
    }
    libs = []
    for dll, symbols in imports.items():
        spec, lib = out / f"{dll}.def", out / f"{dll}.lib"
        spec.write_text(f"LIBRARY {dll}.dll\nEXPORTS\n" + "\n".join(symbols.split()) + "\n")
        subprocess.run([os.environ["WIN_DLLTOOL"], "-m", "arm64", "-d", spec, "-l", lib], check=True)
        libs.append(lib)
    # Freestanding /nodefaultlib ARM64 user-mode PEs must declare OS/Subsystem 6.0 on Windows 11 ARM64
    # (subsystem 10.0 without CRT/LoadConfig fails to load with STATUS_INVALID_IMAGE_FORMAT 0xC000007B).
    flags = (["/dll", "/subsystem:windows,6.00", "/osversion:6.0", "/noentry", "/integritycheck"]
             if engine else ["/subsystem:console,6.00", "/osversion:6.0", "/entry:mainCRTStartup"])
    subprocess.run([os.environ["WIN_LLD"], "/nodefaultlib", "/dynamicbase", "/nxcompat", "/timestamp:0",
                    *flags, f"/out:{binary}", obj, *libs], check=True)
    data = binary.read_bytes()
    opt = struct.unpack_from("<I", data, 0x3C)[0] + 24
    os_ver = struct.unpack_from("<HH", data, opt + 40)
    sub_ver = struct.unpack_from("<HH", data, opt + 48)
    if os_ver != (6, 0) or sub_ver != (6, 0):
        raise ValueError(f"Invalid freestanding PE version for {binary.name}: os={os_ver} subsys={sub_ver}")
    if engine:
        if (struct.unpack_from("<I", data, opt + 16)[0] or
                not struct.unpack_from("<H", data, opt + 70)[0] & 0x80):
            raise ValueError("Invalid WinBio engine entry point or integrity flags")
    return binary


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cert-dir", type=Path, default=Path.home() / ".winsheng_test_cert")
    ap.add_argument("--dist-dir", type=Path, default=ROOT / "dist")
    ap.add_argument("--wdk-root", type=Path, default=os.environ.get("WDK_ROOT", Path.home() / ".winsheng_wdk/c"))
    ap.add_argument("--with-tools", action="store_true")
    ap.add_argument("--unsigned", action="store_true", help="Intermediate CI inputs only, sign in assembly")
    args = ap.parse_args()
    for var, exe, prefix in (("WIN_CC", "clang", "opt/llvm/bin"), ("WIN_LLD", "lld-link", "bin"),
                             ("WIN_DLLTOOL", "llvm-dlltool", "opt/llvm/bin")):
        os.environ[var] = tool(var, f"/opt/homebrew/{prefix}/{exe}", exe + "-18", exe)
        print(var, os.environ[var], flush=True)
    signer = None if args.unsigned else Signer(args.cert_dir, generate=True)
    if signer:
        os.environ["OSSLSIGNCODE"] = signer.ossl
        print("OSSLSIGNCODE", signer.ossl, "certificate SHA-256", signer.sha256, flush=True)
    def stage(src, dst):
        if signer:
            signer.sign(src, dst)
            verify.verify_signed_pe(dst, signer.der, signer.sha256)
        else:
            shutil.copyfile(src, dst)
        image, err = verify.parse_pe_image(dst)
        if err or image["machine"] != verify.IMAGE_FILE_MACHINE_ARM64:
            raise ValueError(f"{dst}: {err or 'expected ARM64'}")

    dist = args.dist_dir.resolve()
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        for name, patterns, imports in DRIVERS + [(n, [], []) for n in WDK_DRIVERS]:
            src = ROOT / "drivers" / SOURCE_DIRS.get(name, name)
            package = "FpcFingerprint" if name == "WinShengFpc" else name
            out = work / package
            out.mkdir()
            if name in WDK_DRIVERS:
                binary = wdk_driver(name, src, out, args.wdk_root.resolve())
            else:
                binary = kit_driver(name, src, patterns, imports, out)
            binaries = [binary]
            if name == "NanosicKeyboard":
                binaries.append(kit_driver("NanosicKeyboardHid", src, ["src/NanosicKeyboardHid.c"],
                                ["hidclass.sys:HidRegisterMinidriver", "ntoskrnl.exe:IoBuildDeviceIoControlRequest"], out))
            if name == "WinShengFpc":
                binaries.append(user_pe(src / "src/WinShengFpcEngine.c", out, engine=True))
            target = dist / "drivers" / package
            target.mkdir(parents=True, exist_ok=True)
            inf = (src / "kmd" if name == "QcomIris" else src) / f"{name}.inf"
            stage_inf(inf, target / inf.name)
            for pe in binaries:
                stage(pe, target / pe.name)
            if signer:
                if name == "WinShengFpc" and (target / "winsheng_fpc_test.cer").exists():
                    shutil.copyfile(signer.der, target / "winsheng_fpc_test.cer")
                signer.catalog(target)
                err = verify.verify_pkcs7_catalog(target / f"{name}.cat", signer.sha256)
                if err:
                    raise ValueError(f"{name}: {err}")
        tools = dist / "tools"
        source = ROOT / "drivers/NovatekTouch/tools"
        for directory, files, origin in (("pen", PEN_FILES, source),
                                         ("surface-mode", SURFACE_FILES, source / "surface-mode")):
            (tools / directory).mkdir(parents=True, exist_ok=True)
            for rel in files:
                shutil.copyfile(origin / rel, tools / directory / Path(rel).name)
        if args.with_tools:
            for exe in verify.NATIVE_TOOLS:
                stage(user_pe(ROOT / "tools" / Path(exe).with_suffix(".c"), work), tools / exe)
    print(f"[OK] Built {len(DRIVERS) + len(WDK_DRIVERS)} driver packages in {dist}")


if __name__ == "__main__":
    main()
