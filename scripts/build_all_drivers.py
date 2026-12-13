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
    ("NanosicKeyboard", ["src/NanosicKeyboard.c", "src/GeniI2c.c", "src/QcomRpmh.c", "src/Wn8030.c", "src/QcomDevAuth.c"], ["ntoskrnl.exe:IoInvalidateDeviceRelations,ObfReferenceObject,IoGetDeviceInterfaces,ZwOpenKey,ZwQueryValueKey"]),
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
    print(f"\n[OK] Packaged modular drivers into {DIST}")
    return 0

if __name__ == "__main__":
    sys.exit(main())
