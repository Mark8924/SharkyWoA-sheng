#!/usr/bin/env python3
"""
build_all_drivers.py - Cross-compile, PE-verify, and Authenticode-sign all modular
Windows 11 ARM64 drivers for Xiaomi Pad 6S Pro (sheng, SM8550).
"""
import shutil
import subprocess
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WORKSPACE = ROOT.parent
KIT = (ROOT / "kit" / "SM8550Kit") if (ROOT / "kit" / "SM8550Kit" / "tools" / "win_arm64_build.py").exists() else (WORKSPACE / "SM8550Kit")
DIST = ROOT / "dist" / "drivers"

DRIVERS = [
    ("WinShengGptGuard",["src/WinShengGptGuard.c"], [
        "ntoskrnl.exe:IoBuildDeviceIoControlRequest,IoBuildSynchronousFsdRequest,IoAllocateMdl,IoFreeMdl,MmBuildMdlForNonPagedPool,MmMapLockedPagesSpecifyCache",
        "HAL.dll:KeGetCurrentIrql",
    ]),
    ("SM8550Perf",      ["src/SM8550Perf.c"], []),
    ("NovatekTouch",    ["src/NovatekTouch.c", "src/NvtTouchCore.c", "src/NvtProtocol.c", "src/GeniSpi.c"], ["hidclass.sys:HidRegisterMinidriver", "ntoskrnl.exe:KeGetCurrentThread,KeSetPriorityThread"]),
    ("NanosicKeyboard", ["src/NanosicKeyboard.c", "src/GeniI2c.c", "src/QcomRpmh.c", "src/Wn8030.c", "src/QcomDevAuth.c"], ["ntoskrnl.exe:IoInvalidateDeviceRelations,ObfReferenceObject,IoGetDeviceInterfaces,ZwOpenKey,ZwQueryValueKey,ExAllocateTimer,ExSetTimer,ExCancelTimer,ExDeleteTimer,KeGetCurrentThread,KeSetPriorityThread,ZwWaitForSingleObject"]),
    ("QcomPower",       ["src/QcomPower.c", "src/QcomSmem.c", "src/QcomGlink.c", "src/ShengBattmgr.c"], ["battc.sys:BatteryClassInitializeDevice,BatteryClassIoctl,BatteryClassStatusNotify,BatteryClassSystemControl,BatteryClassQueryWmiDataBlock,BatteryClassUnload", "wmilib.sys:WmiCompleteRequest"]),
    ("QcomWcn7850",     ["src/QcomWcn7850.c", "src/QcomRpmh.c", "src/MhiBoot.c"], []),
    ("QcomUsb",         ["src/QcomUsb.c"], []),
]

COMPANION_SYS = {
    "NanosicKeyboard": [
        ("NanosicKeyboardHid", ["src/NanosicKeyboardHid.c"], ["hidclass.sys:HidRegisterMinidriver", "ntoskrnl.exe:IoBuildDeviceIoControlRequest"]),
    ],
}

def main() -> int:
    manifest = tomllib.loads((ROOT / "components.toml").read_text())
    print(f"Building modular drivers for {manifest['board']['model']} ({manifest['board']['soc']})")
    DIST.mkdir(parents=True, exist_ok=True)
    for name, srcs, imports in DRIVERS:
        dir_name = "GptGuard" if name == "WinShengGptGuard" else name
        sub_dir = ROOT / "drivers" / dir_name
        drv_dir = sub_dir if (sub_dir / "src").exists() else (WORKSPACE / dir_name)
        out_dir = drv_dir / "out"
        if out_dir.exists():
            shutil.rmtree(out_dir)
        for comp_name, comp_srcs, comp_imports in COMPANION_SYS.get(name, []):
            ccmd = [
                sys.executable, str(KIT / "tools" / "win_arm64_build.py"),
                "--name", comp_name,
                "--include", str(drv_dir / "src"),
                "--out-dir", str(out_dir),
            ]
            for s in comp_srcs:
                ccmd += ["--src", str(drv_dir / s)]
            for imp in comp_imports:
                ccmd += ["--import-lib", imp]
            subprocess.check_call(ccmd)
        cmd = [
            sys.executable, str(KIT / "tools" / "win_arm64_build.py"),
            "--name", name,
            "--include", str(drv_dir / "src"),
            "--inf", str(drv_dir / f"{name}.inf"),
            "--out-dir", str(out_dir),
        ]
        for s in srcs:
            cmd += ["--src", str(drv_dir / s)]
        for imp in imports:
            cmd += ["--import-lib", imp]
        subprocess.check_call(cmd)
        target = DIST / name
        if target.exists():
            shutil.rmtree(target)
        shutil.copytree(out_dir / "pkg", target)
        if name == "NovatekTouch":
            sm_src = drv_dir / "tools" / "surface-mode"
            if (sm_src / "ShengSurfaceMode.cs").is_file():
                sm_dst = ROOT / "dist" / "tools" / "surface-mode"
                sm_dst.mkdir(parents=True, exist_ok=True)
                for fname in ("ShengSurfaceMode.cs", "AudioEqForm.cs", "GraphicsCompatForm.cs", "FpsHudForm.cs", "Start-SurfaceMode.ps1", "README.md"):
                    fpath = sm_src / fname
                    if fpath.is_file():
                        shutil.copy2(fpath, sm_dst / fname)
                print(f"[OK] Bundled ShengSurfaceMode sources into {sm_dst}")
            pen_src = drv_dir / "tools"
            if (pen_src / "FindFocusPen.cs").is_file():
                pen_dst = ROOT / "dist" / "tools" / "pen"
                pen_dst.mkdir(parents=True, exist_ok=True)
                pen_files = [
                    pen_src / "arm64-preferred.manifest",
                    pen_src / "Build-PenTools.ps1",
                    pen_src / "FindFocusPen.cs",
                    pen_src / "M80pPressureBridge.cs",
                    pen_src / "Start-PenBridge.ps1",
                    pen_src / "Pair-FocusPen.ps1",
                    pen_src / "Run-PenTask.vbs",
                    pen_src / "pen-buttons" / "M80pPenButtons.cs",
                    pen_src / "pen-buttons" / "Start-PenButtons.ps1",
                    pen_src / "pen-dock" / "M80pPenDock.cs",
                    pen_src / "pen-dock" / "ReadPenBattery.cs",
                    pen_src / "pen-dock" / "Watch-PenDock.ps1",
                    pen_src / "pen-dock" / "Get-PenDockState.ps1",
                    pen_src / "pen-dock" / "PenPlacement.ps1",
                    pen_src / "pen-dock" / "PenTelemetry.ps1",
                ]
                for fpath in pen_files:
                    if fpath.is_file():
                        shutil.copy2(fpath, pen_dst / fpath.name)
                print(f"[OK] Bundled Focus Pen tools into {pen_dst}")
            m80p_src = drv_dir / "tools" / "pen-buttons" / "M80pKeysWdm.c"
            m80p_inf = drv_dir / "tools" / "pen-buttons" / "M80pKeys.inf"
            if not m80p_src.is_file() or not m80p_inf.is_file():
                raise FileNotFoundError(
                    f"Mandatory M80pKeys driver sources missing: src={m80p_src} (exists={m80p_src.is_file()}), "
                    f"inf={m80p_inf} (exists={m80p_inf.is_file()})"
                )
            m80p_out = drv_dir / "out_m80pkeys"
            if m80p_out.exists():
                shutil.rmtree(m80p_out)
            subprocess.check_call([
                sys.executable, str(KIT / "tools" / "win_arm64_build.py"),
                "--name", "M80pKeys",
                "--src", str(m80p_src),
                "--import-lib",
                "ntoskrnl.exe:MmMapLockedPagesSpecifyCache,ZwCreateKey,ZwSetValueKey,IoInitializeTimer,IoStartTimer,IoStopTimer",
                "--inf", str(m80p_inf),
                "--out-dir", str(m80p_out),
            ])
            m80p_pkg = m80p_out / "pkg"
            for req in ("M80pKeys.sys", "M80pKeys.inf", "M80pKeys.cat"):
                if not (m80p_pkg / req).is_file():
                    raise RuntimeError(f"M80pKeys build missing expected artifact: {m80p_pkg / req}")
            m80p_target = DIST / "M80pKeys"
            if m80p_target.exists():
                shutil.rmtree(m80p_target)
            shutil.copytree(m80p_pkg, m80p_target)
            print(f"[OK] Built, signed, and packaged M80pKeys into {m80p_target}")
    # Build FpcFingerprint (WinShengFpc.sys + WinShengFpcEngine.dll + WinShengFpc.cat) when submodule is present,
    # preserving proprietary fpcsheng.elf and helper scripts in dist/drivers/FpcFingerprint/.
    fpc_dir = ROOT / "drivers" / "FpcFingerprint"
    if (fpc_dir / "src" / "WinShengFpc.c").is_file() and (fpc_dir / "src" / "WinShengFpcEngine.c").is_file():
        import struct
        sys.path.insert(0, str(KIT / "tools"))
        import win_arm64_build as wab
        cc = wab.find_tool("WIN_CC", ["/opt/homebrew/opt/llvm/bin/clang", "clang-18", "clang-19", "clang"])
        lld = wab.find_tool("WIN_LLD", ["/opt/homebrew/bin/lld-link", "lld-link-18", "lld-link-19", "lld-link"])
        dlltool = wab.find_tool("WIN_DLLTOOL", ["/opt/homebrew/opt/llvm/bin/llvm-dlltool", "llvm-dlltool-18", "llvm-dlltool"])
        ossl = wab.find_tool("OSSLSIGNCODE", ["/opt/homebrew/bin/osslsigncode", "osslsigncode"])
        key, pem, der = wab.ensure_test_cert(Path.home() / ".winsheng_test_cert")

        fpc_out = fpc_dir / "out" / "arm64_build"
        if fpc_out.exists():
            shutil.rmtree(fpc_out)
        fpc_out.mkdir(parents=True, exist_ok=True)

        def _make_imp(dll_name: str, syms: list[str], idx: int) -> Path:
            stem = dll_name.rsplit(".", 1)[0]
            def_p = fpc_out / f"{stem}_{idx}.def"
            lib_p = fpc_out / f"{stem}_{idx}.lib"
            def_p.write_text(f"LIBRARY {dll_name}\nEXPORTS\n" + "\n".join(f"  {s}" for s in syms) + "\n")
            subprocess.check_call([dlltool, "-m", "arm64", "-d", str(def_p), "-l", str(lib_p)])
            return lib_p

        nt_lib = _make_imp("ntoskrnl.exe", [
            "MmMapIoSpace", "MmUnmapIoSpace", "MmAllocateContiguousMemorySpecifyCache",
            "MmFreeContiguousMemorySpecifyCache", "MmGetPhysicalAddress",
            "ZwCreateFile", "ZwReadFile", "ZwWriteFile", "ZwFlushBuffersFile",
            "ZwDeviceIoControlFile", "ZwClose", "ZwQueryInformationFile", "ZwSetInformationFile",
            "KeDelayExecutionThread", "KeStallExecutionProcessor", "KeQueryPerformanceCounter",
            "KeInitializeEvent", "KeSetEvent", "KeWaitForSingleObject",
            "IoCreateDevice", "IoDeleteDevice", "IoAttachDeviceToDeviceStack", "IoDetachDevice",
            "IoForwardIrpSynchronously", "IofCallDriver", "IofCompleteRequest",
            "IoRegisterDeviceInterface", "IoSetDeviceInterfaceState",
            "PoCallDriver", "PoStartNextPowerIrp",
            "PoRegisterPowerSettingCallback", "PoUnregisterPowerSettingCallback",
            "RtlInitUnicodeString", "RtlFreeUnicodeString",
            "ExAllocatePool2", "ExFreePoolWithTag",
        ], 0)
        k_objs = []
        for sname in ("WinShengFpc.c", "QteeFpc.c", "QcomRpmh.c"):
            obj = fpc_out / (Path(sname).stem + ".obj")
            subprocess.check_call([
                cc, "--target=aarch64-pc-windows-msvc",
                "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-mno-stack-arg-probe",
                "-O2", "-Wall", "-Wextra",
                f"-I{KIT / 'include'}", f"-I{fpc_dir / 'src'}",
                "-c", str(fpc_dir / "src" / sname), "-o", str(obj),
            ])
            k_objs.append(str(obj))
        unsig_sys = fpc_out / "WinShengFpc.sys"
        subprocess.check_call([
            lld, "/NOLOGO", "/DRIVER:WDM", "/SUBSYSTEM:NATIVE,10.00", "/OSVERSION:10.0",
            "/BASE:0x1C0000000", "/DYNAMICBASE", "/HIGHENTROPYVA", "/FIXED:NO",
            "/NXCOMPAT", "/TSAWARE:NO", "/INTEGRITYCHECK", "/INCREMENTAL:NO", "/ENTRY:DriverEntry",
            f"/OUT:{unsig_sys}", *k_objs, str(nt_lib),
        ])
        wab.verify_pe_arm64_sys(unsig_sys)

        eng_obj = fpc_out / "WinShengFpcEngine.obj"
        subprocess.check_call([
            cc, "--target=aarch64-pc-windows-msvc",
            "-ffreestanding", "-fno-builtin", "-fno-stack-protector", "-mno-stack-arg-probe",
            "-O2", "-Wall", "-Wextra",
            f"-I{KIT / 'include'}", f"-I{fpc_dir / 'src'}",
            "-c", str(fpc_dir / "src" / "WinShengFpcEngine.c"), "-o", str(eng_obj),
        ])
        k32_lib = _make_imp("kernel32.dll", ["DeviceIoControl", "GetLastError", "GetProcessHeap", "HeapAlloc", "HeapFree"], 1)
        unsig_dll = fpc_out / "WinShengFpcEngine.dll"
        # Windows 11 ARM64 LdrLoadDll rejects freestanding (no CRT / no LOAD_CONFIG) DLLs
        # with MajorSubsystemVersion >= 6.3 and a non-zero AddressOfEntryPoint (0xC000007B).
        # Use /SUBSYSTEM:WINDOWS,6.00 + /NOENTRY (DllMain only returns TRUE) + /INTEGRITYCHECK.
        subprocess.check_call([
            lld, "/NOLOGO", "/DLL", "/SUBSYSTEM:WINDOWS,6.00", "/OSVERSION:6.0",
            "/DYNAMICBASE", "/HIGHENTROPYVA", "/FIXED:NO", "/NXCOMPAT", "/INTEGRITYCHECK",
            "/INCREMENTAL:NO", "/NOENTRY",
            f"/OUT:{unsig_dll}", str(eng_obj), str(k32_lib),
        ])
        dll_hdr = unsig_dll.read_bytes()
        dll_pe = struct.unpack_from("<I", dll_hdr, 0x3C)[0]
        dll_entry = struct.unpack_from("<I", dll_hdr, dll_pe + 24 + 16)[0]
        dll_maj_sub, dll_min_sub = struct.unpack_from("<HH", dll_hdr, dll_pe + 24 + 48)
        dll_chars = struct.unpack_from("<H", dll_hdr, dll_pe + 24 + 70)[0]
        assert dll_entry == 0, f"Expected /NOENTRY (entry=0), got 0x{dll_entry:X}"
        assert (dll_maj_sub, dll_min_sub) == (6, 0), f"Expected subsystem 6.0, got {dll_maj_sub}.{dll_min_sub}"
        assert dll_chars & 0x0080, "FORCE_INTEGRITY missing on WinShengFpcEngine.dll"

        fpc_dist = DIST / "FpcFingerprint"
        fpc_dist.mkdir(parents=True, exist_ok=True)
        for dst_name, src_pe, desc in (
            ("WinShengFpc.sys", unsig_sys, "WinSheng WinShengFpc Driver"),
            ("WinShengFpcEngine.dll", unsig_dll, "WinSheng WinShengFpc Engine Adapter"),
        ):
            dst_pe = fpc_dist / dst_name
            if dst_pe.exists():
                dst_pe.unlink()
            subprocess.check_call([
                ossl, "sign", "-certs", str(pem), "-key", str(key),
                "-h", "sha256", "-n", desc,
                "-in", str(src_pe), "-out", str(dst_pe),
            ])
        shutil.copy2(fpc_dir / "WinShengFpc.inf", fpc_dist / "WinShengFpc.inf")
        shutil.copy2(der, fpc_dist / "winsheng_test.cer")
        if (fpc_dist / "winsheng_fpc_test.cer").exists():
            shutil.copy2(der, fpc_dist / "winsheng_fpc_test.cer")
        subprocess.check_call([
            sys.executable, str(KIT / "tools" / "make_cat.py"),
            str(fpc_dist), str(fpc_dist / "WinShengFpc.cat"), str(pem), str(key),
        ])
        print(f"[OK] Built, signed, and packaged FpcFingerprint into {fpc_dist}")

    print(f"\n[OK] Packaged modular drivers into {DIST}")
    return 0

if __name__ == "__main__":
    sys.exit(main())
