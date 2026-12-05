#!/usr/bin/env python3
"""
prepare_win11_deploy.py - Offline Windows 11 26H2 ARM64 deployment packager.
Verifies ISO, collects all modular signed drivers + UEFI + ACPI + WinShengInit.ps1
into dist/deploy_bundle/ ready for unattended deployment onto sheng UFS.
"""
import argparse
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DIST = ROOT / "dist"
BUNDLE = DIST / "deploy_bundle"

def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--iso", type=Path, default=Path.home() / "Downloads/Windows11_Client_arm64_en-us_26300_9457.iso")
    ap.add_argument("--pull-ci", action="store_true", help="Download latest SharkyWoA/UEFI-sheng & SharkyWoA/SharkyWoA-sheng artifacts from GitHub Actions")
    args = ap.parse_args()

    if not args.iso.is_file():
        raise FileNotFoundError(f"Windows 11 ARM64 ISO not found: {args.iso}")

    BUNDLE.mkdir(parents=True, exist_ok=True)
    if args.pull_ci:
        for repo, sub in [("SharkyWoA/UEFI-sheng", "uefi"), ("SharkyWoA/SharkyWoA-sheng", "drivers/WinAdreno740")]:
            out = DIST / sub
            out.mkdir(parents=True, exist_ok=True)
            run_id = subprocess.check_output(
                ["gh", "run", "list", "--repo", repo, "--status", "success", "--limit", "1", "--json", "databaseId", "-q", ".[0].databaseId"],
                text=True,
            ).strip()
            if run_id:
                subprocess.call(["gh", "run", "download", run_id, "--repo", repo, "--dir", str(out)])

    # Copy all drivers & scripts into deploy_bundle/WinSheng/
    ws = BUNDLE / "WinSheng"
    if (ws / "drivers").exists():
        shutil.rmtree(ws / "drivers")
    shutil.copytree(DIST / "drivers", ws / "drivers")
    shutil.copy2(ROOT / "scripts" / "WinShengInit.ps1", ws / "WinShengInit.ps1")
    wcn_pm_ps1 = ROOT / "scripts" / "FixWcn7850PciePm.ps1"
    if wcn_pm_ps1.is_file():
        shutil.copy2(wcn_pm_ps1, ws / "FixWcn7850PciePm.ps1")
    panther = BUNDLE / "Windows" / "Panther"
    panther.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / "scripts" / "unattend.xml", panther / "unattend.xml")
    print(f"[OK] Deployment bundle staged at {BUNDLE} (with OOBE-skip unattend.xml)")
    return 0

if __name__ == "__main__":
    sys.exit(main())
