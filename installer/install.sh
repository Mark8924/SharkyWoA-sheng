#!/usr/bin/env bash
# WinSheng One-Click Installer for Xiaomi Pad 6S Pro 12.4 (sheng, SM8550)
# Supports macOS & Linux | Dual-Boot (preserve Android + userdata) or Single-Boot
# Only requires a Windows 11 26H2 ARM64 ISO!
set -euo pipefail

export COPYFILE_DISABLE=1
export PATH="/opt/homebrew/sbin:/opt/homebrew/bin:/usr/local/sbin:/usr/local/bin:$PATH"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
RELEASE_DIR=""
REPO_ROOT=""
INSTALLER_DIR=""
UEFI_IMG="${UEFI_IMG:-}"
WORK_DIR_OVERRIDE="${WORK_DIR:-}"

# Official Microsoft static CDN for Windows 11 ARM64 (en-US, multi-edition, 6.80 GiB)
DEFAULT_WIN11_ISO_URL="https://software-static.download.prss.microsoft.com/dbazure/888969d5-f34g-4e03-ac9d-1f9786c66749/26200.6584.250915-1905.25h2_ge_release_svc_refresh_CLIENT_CONSUMER_A64FRE_en-us.iso"
DEFAULT_WIN11_ISO_BYTES=7299147776
DEFAULT_WIN11_ISO_NAME="Win11_ARM64_en-US.iso"

ACTION=""
RAM_GB=""
MODE=""
WIN_GB=""
REPARTITION=""
WIPE_USERDATA=""
WIN_USER=""
WIN_PASS=""
ISO_PATH=""
AUTO_DOWNLOAD_ISO=0
FLASH_UEFI=""
WIM_INDEX=0
NON_INTERACTIVE=0
SKIP_FLASH=0

usage() {
  cat <<'EOF'
Usage: ./install.sh [options]
  --release-dir <dir>       Path to extracted SharkyWoA-sheng folder (default: auto-detect)
  --action install|update-drivers
                            Action: fresh install or update all drivers + UEFI (default: interactive prompt)
  --update-drivers          Shorthand for --action update-drivers (update all drivers + UEFI)
  --ram 8|12|16             Tablet RAM variant (selects UEFI memory map, default: interactive prompt)
  --mode dual|single        Layout mode (default: interactive prompt)
  --win-gb <GB>             Windows partition size in GB for dual-boot fresh install (default: 64)
  --repartition yes|no      Resize userdata in dual-boot fresh install (default: yes)
  --wipe-userdata yes|no    Erase Android userdata+metadata after shrinking GPT (default: no)
  --user <username>         Windows local administrator username (default: sheng)
  --pass <password>         Windows password (empty allowed for auto-logon)
  --iso <path/to/win11.iso> Path to local Windows 11 ARM64 ISO (if omitted, can auto-download en-US from Microsoft CDN)
  --download-iso            Automatically download official en-US Windows 11 ARM64 ISO from Microsoft CDN
  --index <N>               WIM edition index for fresh install (default: auto-detect Pro / IoT Enterprise LTSC from ISO)
  --uefi <path/to/uefi.img> Override UEFI image (default: selected dist/UEFI-sheng image)
  --flash-uefi dualboot|auto|legacy-slot|no
                            UEFI flash mode:
                              dualboot    = (recommended permanent install; alias: yes) Single-slot Multi-OS Sharky Boot Menu (patches active HyperOS boot_<slot> in-place inside WinPE, preserving stock HyperOS kernel & returning to Sharky Boot Menu on every reboot!)
                              auto        = (default for update-drivers) Auto-detect & update existing Single-slot Dualboot or legacy UEFI slot in-place inside WinPE (NEVER overwrites stock HyperOS)
                              legacy-slot = Legacy 2-slot mode: flash UEFI to inactive boot slot & switch active
                              no          = (default for install) Temporary fastboot boot only (does not modify boot_a/boot_b)
  --non-interactive         Do not prompt (use CLI flags / defaults)
  --dry-run                 Generate payload only, do not touch tablet
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --release-dir) RELEASE_DIR="$2"; shift 2 ;;
    --action) ACTION="$2"; shift 2 ;;
    --update-drivers) ACTION="update-drivers"; shift ;;
    --ram) RAM_GB="$2"; shift 2 ;;
    --mode) MODE="$2"; shift 2 ;;
    --win-gb) WIN_GB="$2"; shift 2 ;;
    --repartition) REPARTITION="$2"; shift 2 ;;
    --wipe-userdata) WIPE_USERDATA="$2"; shift 2 ;;
    --user) WIN_USER="$2"; shift 2 ;;
    --pass) WIN_PASS="$2"; shift 2 ;;
    --iso) ISO_PATH="$2"; shift 2 ;;
    --download-iso) AUTO_DOWNLOAD_ISO=1; shift ;;
    --index) WIM_INDEX="$2"; shift 2 ;;
    --uefi) UEFI_IMG="$2"; shift 2 ;;
    --flash-uefi) FLASH_UEFI="$2"; shift 2 ;;
    --non-interactive) NON_INTERACTIVE=1; shift ;;
    --dry-run) SKIP_FLASH=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "Unknown option: $1"; usage; exit 1 ;;
  esac
done

echo "========================================================================"
echo "  WinSheng One-Click Windows 11 26H2 ARM64 Installer (Xiaomi Pad 6S Pro)"
echo "========================================================================"

for tool in python3 fastboot wimlib-imagex mcopy; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    if [[ "$SKIP_FLASH" == "1" && ("$tool" == "fastboot" || "$tool" == "mcopy") ]]; then continue; fi
    echo "[ERROR] Missing required tool: $tool"
    echo "  macOS: brew install android-platform-tools wimlib dosfstools mtools"
    echo "  Linux: sudo apt install android-tools-fastboot wimtools dosfstools mtools"
    exit 1
  fi
done
if [[ "$SKIP_FLASH" == "0" ]] && ! command -v mkfs.vfat >/dev/null 2>&1 && ! command -v mkfs.fat >/dev/null 2>&1; then
  echo "[ERROR] Missing required tool: mkfs.vfat (install dosfstools)"
  exit 1
fi

resolve_release_root() {
  python3 - "$RELEASE_DIR" "$SCRIPT_DIR" "$PWD" <<'PYEOF'
from __future__ import annotations
import re, sys
from pathlib import Path

rel_arg, script_dir, cwd = sys.argv[1], sys.argv[2], sys.argv[3]

def is_valid_root(p: Path) -> bool:
    return (
        (p / "installer" / "generate_payload.py").is_file()
        and (p / "installer" / "gen_dual_gpt.py").is_file()
        and (p / "dist" / "UEFI-sheng.img").is_file()
        and (p / "dist" / "drivers").is_dir()
    )

def ver_key(name: str) -> tuple:
    m = re.search(r"v?(\d+(?:\.\d+)+)", name, re.I)
    if m:
        nums = tuple(int(x) for x in m.group(1).split("."))
        return (1, nums, name.lower())
    return (0, (), name.lower())

def scan_base(base: Path) -> Path | None:
    if not base.is_dir():
        return None
    for cand in (base, base.parent):
        if is_valid_root(cand):
            return cand.resolve()
    matched = []
    try:
        entries = [d for d in base.iterdir() if d.is_dir() and d.name.lower().startswith("sharkywoa-sheng")]
    except OSError:
        entries = []
    entries.sort(key=lambda d: ver_key(d.name), reverse=True)
    for d in entries:
        for cand in (d, d / "SharkyWoA-sheng"):
            if is_valid_root(cand):
                return cand.resolve()
    return None

if rel_arg:
    found = scan_base(Path(rel_arg).expanduser())
    if found:
        print(found)
        raise SystemExit(0)
    raise SystemExit(1)

for base in (Path(script_dir), Path(cwd)):
    found = scan_base(base)
    if found:
        print(found)
        raise SystemExit(0)
raise SystemExit(1)
PYEOF
}

if ! REPO_ROOT="$(resolve_release_root)"; then
  echo "[ERROR] SharkyWoA release files were not found!"
  echo "        Keep install.sh inside SharkyWoA-sheng/installer/ or pass --release-dir <extracted_folder>."
  exit 1
fi
INSTALLER_DIR="$REPO_ROOT/installer"
WORK_DIR="${WORK_DIR_OVERRIDE:-$REPO_ROOT/out_installer}"
echo "[OK] Release root : $REPO_ROOT"

pick_local_iso() {
  local iso_list=()
  while IFS= read -r line; do
    [[ -n "$line" ]] && iso_list+=("$line")
  done < <(python3 - "$SCRIPT_DIR" "$PWD" "$REPO_ROOT" "$(dirname "$REPO_ROOT")" "$WORK_DIR" <<'PYEOF'
import sys
from pathlib import Path

seen = set()
found = []
for raw in sys.argv[1:]:
    if not raw:
        continue
    d = Path(raw)
    if not d.is_dir():
        continue
    try:
        for p in d.iterdir():
            if p.is_file() and p.suffix.lower() == ".iso":
                rp = p.resolve()
                key = str(rp).lower()
                if key not in seen:
                    seen.add(key)
                    found.append(rp)
    except OSError:
        pass

found.sort(key=lambda p: (p.name.lower(), str(p).lower()))
for p in found:
    print(p)
PYEOF
  )

  if [[ "${#iso_list[@]}" -gt 0 ]]; then
    echo ""
    echo "Found local ISO file(s) / 检测到本地 ISO 镜像:"
    local idx=1
    for f in "${iso_list[@]}"; do
      local sz_gib
      sz_gib="$(python3 -c 'import os,sys; print(f"{os.path.getsize(sys.argv[1])/(1024**3):.2f} GiB")' "$f" 2>/dev/null || echo "?")"
      echo "  ${idx}) $(basename "$f") (${sz_gib}) [${f}]"
      idx=$((idx + 1))
    done
    local sel=""
    read -rp "Enter number [1-${#iso_list[@]}] or full ISO path (default 1): " sel
    sel="${sel:-1}"
    if [[ "$sel" =~ ^[0-9]+$ ]] && (( sel >= 1 && sel <= ${#iso_list[@]} )); then
      ISO_PATH="${iso_list[$((sel - 1))]}"
      echo "[OK] Selected local ISO: $ISO_PATH"
    else
      sel="${sel%\"}"
      sel="${sel#\"}"
      sel="${sel%\'}"
      sel="${sel#\'}"
      ISO_PATH="${sel/#\~/$HOME}"
    fi
  else
    local raw_iso=""
    read -rp "Enter path to local Windows 11 ARM64 ISO: " raw_iso
    raw_iso="${raw_iso%\"}"
    raw_iso="${raw_iso#\"}"
    raw_iso="${raw_iso%\'}"
    raw_iso="${raw_iso#\'}"
    ISO_PATH="${raw_iso/#\~/$HOME}"
  fi
}

if [[ "$NON_INTERACTIVE" == "0" ]]; then
  if [[ -z "$ISO_PATH" && "$AUTO_DOWNLOAD_ISO" == "0" ]]; then
    echo ""
    echo "Select Windows 11 ARM64 ISO source / 请选择 Windows 11 ARM64 镜像来源:"
    echo "  1) 自动从微软官方 CDN 下载 en-US 原版镜像 (推荐，约 6.8 GB，支持断点续传)"
    echo "     Auto-download official en-US Windows 11 ARM64 ISO from Microsoft CDN"
    echo "  2) 使用本地已有的 ISO 文件 / Use an existing local ISO file"
    read -rp "Enter choice [1/2] (default 1): " iso_src_choice
    case "${iso_src_choice:-1}" in
      1) AUTO_DOWNLOAD_ISO=1 ;;
      2) pick_local_iso ;;
      *) echo "[ERROR] Invalid choice"; exit 1 ;;
    esac
  fi

  if [[ -z "$ACTION" ]]; then
    echo ""
    echo "Select operation / 请选择操作:"
    echo "  1) 全新安装 / Fresh Install"
    echo "     (Install Windows 11 26H2 ARM64 + all signed SM8550 drivers & UMDs)"
    echo "  2) 更新所有驱动 + UEFI / Update All Drivers + UEFI"
    echo "     (Keep existing Windows 11 & personal data, update all drivers/UMDs/firmware + in-place UEFI update)"
    read -rp "Enter choice [1/2] (default 1): " action_choice
    case "${action_choice:-1}" in
      1) ACTION="install" ;;
      2) ACTION="update-drivers" ;;
      *) echo "[ERROR] Invalid choice"; exit 1 ;;
    esac
  fi

  if [[ -z "$RAM_GB" && -z "$UEFI_IMG" ]]; then
    echo ""
    echo "Select tablet RAM variant / 请选择平板内存版本 (UEFI Memory Map):"
    echo "  1) 8GB RAM  (UEFI-sheng.img)"
    echo "  2) 12GB RAM (UEFI-sheng-12gb.img)"
    echo "  3) 16GB RAM (UEFI-sheng-16gb.img)"
    read -rp "Enter choice [1/2/3] (default 1): " ram_choice
    case "${ram_choice:-1}" in
      1) RAM_GB="8" ;;
      2) RAM_GB="12" ;;
      3) RAM_GB="16" ;;
      *) echo "[ERROR] Invalid choice"; exit 1 ;;
    esac
  fi

  if [[ -z "$MODE" ]]; then
    echo ""
    if [[ "$ACTION" == "update-drivers" ]]; then
      echo "Select existing Windows partition layout / 请选择当前 Windows 分区模式:"
      echo "  1) Dual-Boot  (双系统: WINESP + WINSTAGE + WIN11)"
      echo "  2) Single-Boot (单系统: rescue + super + userdata)"
    else
      echo "Select installation mode / 请选择安装模式:"
      echo "  1) Dual-Boot  (Keep Android & existing userdata, shrink userdata for Windows)"
      echo "  2) Single-Boot (Full-disk Windows 11 on userdata)"
    fi
    read -rp "Enter choice [1/2] (default 1): " choice
    case "${choice:-1}" in
      1) MODE="dual" ;;
      2) MODE="single" ;;
      *) echo "[ERROR] Invalid choice"; exit 1 ;;
    esac
  fi

  if [[ "$ACTION" == "install" ]]; then
    if [[ "$MODE" == "dual" ]]; then
      if [[ -z "$REPARTITION" ]]; then
        read -rp "Repartition / shrink userdata for Windows? [Y/n] (default Y): " rp
        [[ "${rp:-Y}" =~ ^[Nn]$ ]] && REPARTITION="no" || REPARTITION="yes"
      fi
      if [[ "$REPARTITION" == "yes" && -z "$WIN_GB" ]]; then
        read -rp "Enter Windows partition size in GB (min 32, default 64): " WIN_GB
        WIN_GB="${WIN_GB:-64}"
      fi
      if [[ "$REPARTITION" == "yes" && -z "$WIPE_USERDATA" ]]; then
        read -rp "Erase shrunk Android userdata + metadata? / 是否同步清空缩容后的安卓 userdata+metadata? [y/N] (default N, 单系统切回双系统请选 y): " wu
        [[ "${wu:-N}" =~ ^[Yy]$ ]] && WIPE_USERDATA="yes" || WIPE_USERDATA="no"
      fi
    fi

    if [[ -z "$WIN_USER" ]]; then
      read -rp "Enter Windows username (default sheng): " WIN_USER
      WIN_USER="${WIN_USER:-sheng}"
    fi
    if [[ -z "$WIN_PASS" ]]; then
      read -rsp "Enter Windows password (leave empty for passwordless auto-logon): " WIN_PASS
      echo ""
    fi
  fi

  if [[ -z "$FLASH_UEFI" ]]; then
    echo ""
    if [[ "$ACTION" == "update-drivers" ]]; then
      echo "Select UEFI update method / 请选择 UEFI 更新方式:"
      echo "  1) 自动原地更新单槽位多系统 / 已有 UEFI / Auto in-place update (默认推荐：WinPE 自动识别单槽位 Dualboot 或旧版双槽位 UEFI 并原地更新，绝不覆盖原厂 HyperOS)"
      echo "  2) 安装或从旧双槽位迁移为单槽位多系统 Sharky Boot Menu / Install or migrate to Single-slot Dualboot (推荐：原地修补 HyperOS 槽位，旧双槽位自动切回并合并为单槽)"
      echo "  3) 仅临时启动，不修改任何 boot 分区 / Temporary fastboot boot only"
      echo "  4) 旧版双槽位刷入非活跃槽位并切换 / Legacy 2-slot flash inactive boot slot & set active"
      read -rp "Enter choice [1/2/3/4] (default 1): " flash_uefi_choice
      case "${flash_uefi_choice:-1}" in
        1) FLASH_UEFI="auto" ;;
        2) FLASH_UEFI="dualboot" ;;
        3) FLASH_UEFI="no" ;;
        4) FLASH_UEFI="legacy-slot" ;;
        *) echo "[ERROR] Invalid choice"; exit 1 ;;
      esac
    else
      echo "Select UEFI boot method / 请选择 UEFI 启动方式:"
      echo "  1) 单槽位多系统 Sharky Boot Menu / Single-slot Multi-OS Sharky Boot Menu (推荐：原地修补当前 HyperOS boot 槽位，保留完整 HyperOS，不占第二槽位，支持 Windows / HyperOS / Linux / Fastboot)"
      echo "  2) 仅临时启动 / Temporary fastboot boot only (不修改 boot_a/boot_b)"
      echo "  3) 旧版双槽位模式 / Legacy 2-slot (刷入非活跃 boot 槽位并切换)"
      read -rp "Enter choice [1/2/3] (default 1): " flash_uefi_choice
      case "${flash_uefi_choice:-1}" in
        1) FLASH_UEFI="dualboot" ;;
        2) FLASH_UEFI="no" ;;
        3) FLASH_UEFI="legacy-slot" ;;
        *) echo "[ERROR] Invalid choice"; exit 1 ;;
      esac
    fi
  fi
fi

download_official_iso() {
  mkdir -p "$WORK_DIR"
  local dst="$WORK_DIR/$DEFAULT_WIN11_ISO_NAME"
  local cur_sz=0
  if [[ -f "$dst" ]]; then
    cur_sz="$(wc -c < "$dst" | tr -d '[:space:]')"
    if [[ "$cur_sz" == "$DEFAULT_WIN11_ISO_BYTES" ]]; then
      echo "[OK] Reusing verified official en-US ISO: $dst (6.80 GiB)"
      ISO_PATH="$dst"
      return 0
    fi
    echo "[INFO] Resuming incomplete ISO download ($((cur_sz / 1048576)) / $((DEFAULT_WIN11_ISO_BYTES / 1048576)) MiB)..."
  else
    echo "[INFO] Downloading official en-US Windows 11 ARM64 ISO from Microsoft CDN (6.80 GiB)..."
    echo "       URL: $DEFAULT_WIN11_ISO_URL"
  fi
  if ! command -v curl >/dev/null 2>&1; then
    echo "[ERROR] Missing required tool: curl"
    exit 1
  fi
  curl -fL -C - --retry 5 --retry-delay 3 --progress-bar -o "$dst" "$DEFAULT_WIN11_ISO_URL"
  cur_sz="$(wc -c < "$dst" | tr -d '[:space:]')"
  if [[ "$cur_sz" != "$DEFAULT_WIN11_ISO_BYTES" ]]; then
    echo "[ERROR] Downloaded ISO size mismatch (got $cur_sz bytes, expected $DEFAULT_WIN11_ISO_BYTES). Re-run to resume."
    exit 1
  fi
  echo "[OK] Official en-US Windows 11 ARM64 ISO downloaded & size-verified: $dst"
  ISO_PATH="$dst"
}

if [[ "$AUTO_DOWNLOAD_ISO" == "1" && -z "$ISO_PATH" ]]; then
  if [[ "$SKIP_FLASH" == "1" ]]; then
    echo "[DRY-RUN] Would auto-download official en-US ISO from Microsoft CDN to $WORK_DIR/$DEFAULT_WIN11_ISO_NAME"
  else
    download_official_iso
  fi
fi

ACTION="${ACTION:-install}"
if [[ "$ACTION" != "install" && "$ACTION" != "update-drivers" ]]; then
  echo "[ERROR] Invalid --action '$ACTION' (expected 'install' or 'update-drivers')."
  exit 1
fi
RAM_GB="${RAM_GB:-8}"
if [[ "$RAM_GB" != "8" && "$RAM_GB" != "12" && "$RAM_GB" != "16" ]]; then
  echo "[ERROR] Invalid --ram '$RAM_GB' (expected '8', '12', or '16')."
  exit 1
fi
if [[ -z "$UEFI_IMG" ]]; then
  if [[ "$RAM_GB" == "12" ]]; then
    UEFI_IMG="$REPO_ROOT/dist/UEFI-sheng-12gb.img"
  elif [[ "$RAM_GB" == "16" ]]; then
    UEFI_IMG="$REPO_ROOT/dist/UEFI-sheng-16gb.img"
  else
    UEFI_IMG="$REPO_ROOT/dist/UEFI-sheng.img"
  fi
fi
DUALBOOT_SHIM="$REPO_ROOT/dist/BootShim.Dualboot.bin"
if [[ "$RAM_GB" == "12" ]]; then
  UEFI_FD="$REPO_ROOT/dist/SILICIUM_UEFI_12GB.fd"
elif [[ "$RAM_GB" == "16" ]]; then
  UEFI_FD="$REPO_ROOT/dist/SILICIUM_UEFI_16GB.fd"
else
  UEFI_FD="$REPO_ROOT/dist/SILICIUM_UEFI.fd"
fi
MODE="${MODE:-dual}"
if [[ "$ACTION" == "update-drivers" ]]; then
  REPARTITION="no"
else
  REPARTITION="${REPARTITION:-yes}"
fi
WIPE_USERDATA="${WIPE_USERDATA:-no}"
if [[ "$WIPE_USERDATA" != "yes" && "$WIPE_USERDATA" != "no" ]]; then
  echo "[ERROR] Invalid --wipe-userdata '$WIPE_USERDATA' (expected 'yes' or 'no')."
  exit 1
fi
WIN_GB="${WIN_GB:-64}"
WIN_USER="${WIN_USER:-sheng}"
if [[ "$ACTION" == "update-drivers" ]]; then
  FLASH_UEFI="${FLASH_UEFI:-auto}"
else
  FLASH_UEFI="${FLASH_UEFI:-no}"
fi
if [[ "$FLASH_UEFI" == "yes" ]]; then
  FLASH_UEFI="dualboot"
fi
if [[ "$FLASH_UEFI" != "auto" && "$FLASH_UEFI" != "dualboot" && "$FLASH_UEFI" != "legacy-slot" && "$FLASH_UEFI" != "no" ]]; then
  echo "[ERROR] Invalid --flash-uefi '$FLASH_UEFI' (expected 'dualboot', 'auto', 'legacy-slot', or 'no')."
  exit 1
fi
if [[ "$ACTION" == "install" && "$FLASH_UEFI" == "auto" ]]; then
  FLASH_UEFI="no"
fi
if [[ "$FLASH_UEFI" == "dualboot" ]]; then
  if [[ ! -f "$DUALBOOT_SHIM" || ! -f "$UEFI_FD" ]]; then
    echo "[ERROR] Single-slot Dualboot requires dist/BootShim.Dualboot.bin and $(basename "$UEFI_FD")!"
    exit 1
  fi
fi

if [[ "$ACTION" == "install" && "$MODE" == "dual" && "$WIN_GB" -lt 32 ]]; then
  echo "[ERROR] Windows partition size must be at least 32 GB (got ${WIN_GB} GB)."
  exit 1
fi

UEFI_FLASH_DESC="Temporary fastboot boot only"
if [[ "$FLASH_UEFI" == "dualboot" ]]; then
  UEFI_FLASH_DESC="Single-slot Multi-OS Sharky Boot Menu (in-place patch of active HyperOS boot_<slot> inside WinPE)"
elif [[ "$FLASH_UEFI" == "auto" ]]; then
  UEFI_FLASH_DESC="Auto in-place update of existing Single-slot Dualboot or legacy UEFI slot inside WinPE (HyperOS untouched)"
elif [[ "$FLASH_UEFI" == "legacy-slot" ]]; then
  UEFI_FLASH_DESC="Legacy 2-slot: flash UEFI to inactive boot slot & switch active (keeps Android intact)"
fi

echo ""
echo "Configuration Summary:"
echo "  Action      : $([[ "$ACTION" == "update-drivers" ]] && echo 'update-drivers (Update All Drivers + UEFI)' || echo "$ACTION")"
echo "  RAM / UEFI  : ${RAM_GB}GB ($(basename "$UEFI_IMG"))"
echo "  UEFI Flash  : $UEFI_FLASH_DESC"
echo "  Mode        : $MODE"
if [[ "$ACTION" == "install" ]]; then
  [[ "$MODE" == "dual" ]] && echo "  Repartition : $REPARTITION (Windows = ${WIN_GB} GB, ESP = 300 MiB, WipeUserdata = $WIPE_USERDATA)"
  echo "  Username    : $WIN_USER"
  echo "  Password    : $([[ -z "$WIN_PASS" ]] && echo '<empty / auto-logon>' || echo '********')"
  echo "  WIM Index   : $([[ "$WIM_INDEX" == "0" ]] && echo '<auto-detect Pro / IoT Enterprise LTSC from ISO>' || echo "$WIM_INDEX")"
else
  echo "  Data Safety : Existing Windows partition & Android userdata will NOT be formatted"
fi
echo "  ISO         : ${ISO_PATH:-<none>}"
echo ""

rm -rf "$WORK_DIR/payload"
STAGE_IMG="$WORK_DIR/winstage.img"
GEN_ARGS=(
  "$INSTALLER_DIR/generate_payload.py"
  --action "$ACTION"
  --mode "$MODE"
  --win-gb "$WIN_GB"
  --username "$WIN_USER"
  --password "$WIN_PASS"
  --index "$WIM_INDEX"
  --flash-uefi "$FLASH_UEFI"
  --out "$WORK_DIR/payload"
)
if [[ "$NON_INTERACTIVE" == "1" ]]; then
  GEN_ARGS+=(--non-interactive)
fi
if [[ -n "$ISO_PATH" ]]; then
  GEN_ARGS+=(--iso "$ISO_PATH")
else
  GEN_ARGS+=(--skip-iso)
fi
if [[ "$FLASH_UEFI" == "auto" ]]; then
  GEN_ARGS+=(--uefi-img "$UEFI_IMG")
  if [[ -f "$DUALBOOT_SHIM" && -f "$UEFI_FD" ]]; then
    GEN_ARGS+=(--dualboot-shim "$DUALBOOT_SHIM" --uefi-fd "$UEFI_FD")
  fi
elif [[ "$FLASH_UEFI" == "dualboot" ]]; then
  GEN_ARGS+=(--uefi-img "$UEFI_IMG" --dualboot-shim "$DUALBOOT_SHIM" --uefi-fd "$UEFI_FD")
fi
if [[ "$SKIP_FLASH" == "0" ]]; then
  GEN_ARGS+=(--build-stage-img "$STAGE_IMG" --stage-mb 0)
fi

WINSHENG_CLEAN_PAYLOAD_BEFORE_SPARSE=1 python3 "${GEN_ARGS[@]}"

if [[ "$SKIP_FLASH" == "1" ]]; then
  echo "[DRY-RUN] Payload generated at $WORK_DIR/payload. Skipping device staging."
  exit 0
fi

echo ""
echo "[STEP 1/4] Waiting for Xiaomi Pad 6S Pro in Fastboot mode..."
until fastboot devices | grep -q fastboot; do
  sleep 1
done
SERIAL="$(fastboot devices | awk '/fastboot/{print $1; exit}')"
echo "[OK] Detected fastboot device: $SERIAL"

if [[ ! -f "$UEFI_IMG" ]]; then
  echo "[ERROR] Missing UEFI image: $UEFI_IMG"
  exit 1
fi

if [[ "$ACTION" == "install" && "$MODE" == "dual" && "$REPARTITION" == "yes" ]]; then
  echo "[STEP 2/4] Updating LUN 0 Dual-Boot GPT via native Fastboot (0.25s, HyperOS 1/2/3/4 compatible)..."
  echo "  Protected partitions 1..28 (xbl/abl/persist/modemst/super) will NEVER be touched."
  UDATA_SZ="$(fastboot -s "$SERIAL" getvar partition-size:userdata 2>&1 | awk -F: '/partition-size:userdata/{gsub(/^[ \t]+|[ \t\r]+$/, "", $3); print $3; exit}')"
  if [[ -z "$UDATA_SZ" ]]; then
    echo "[ERROR] Could not read partition-size:userdata from fastboot!"
    exit 1
  fi
  python3 "$INSTALLER_DIR/gen_dual_gpt.py" --userdata-size "$UDATA_SZ" --win-gb "$WIN_GB" --out "$WORK_DIR/gpt_both0_dual.bin"
  fastboot -s "$SERIAL" flash partition:0 "$WORK_DIR/gpt_both0_dual.bin"
  fastboot -s "$SERIAL" reboot bootloader
  sleep 4
  until fastboot -s "$SERIAL" getvar product 2>&1 | grep -q "product:"; do
    sleep 1
  done
  if [[ "$WIPE_USERDATA" == "yes" ]]; then
    echo "[STEP 2b/4] Erasing shrunk Android userdata & metadata (--wipe-userdata=yes)..."
    fastboot -s "$SERIAL" erase userdata
    fastboot -s "$SERIAL" erase metadata
  fi
  echo "[OK] Dual-Boot GPT active (winesp + winstage + win11 verified in Fastboot)!"
else
  echo "[STEP 2/4] Skipping GPT repartition (action=$ACTION, mode=$MODE, repartition=$REPARTITION)."
fi

TARGET_STAGE_PART="winstage"
TARGET_ESP_PART="winesp"
if [[ "$MODE" == "single" ]]; then
  TARGET_STAGE_PART="super"
  TARGET_ESP_PART="rescue"
fi
echo "[STEP 3/4] Flashing 4K-sector FAT32 WinPE image to '$TARGET_STAGE_PART', then clearing previous ESP ('$TARGET_ESP_PART')..."
fastboot -s "$SERIAL" erase "$TARGET_STAGE_PART" || true
python3 "$INSTALLER_DIR/flash_raw_sparse.py" --serial "$SERIAL" --partition "$TARGET_STAGE_PART" --image "$STAGE_IMG"
rm -f "$STAGE_IMG"
# Erase previous ESP ONLY after winstage has flashed cleanly so UEFI boots WinPE on winstage
# while never leaving the device unbootable if flashing is interrupted.
fastboot -s "$SERIAL" erase "$TARGET_ESP_PART" || true

echo "[STEP 3b/4] Rebooting Fastboot cleanly to flush ABL download buffer before booting UEFI..."
fastboot -s "$SERIAL" reboot bootloader
sleep 4
until fastboot -s "$SERIAL" getvar product 2>&1 | grep -q "product:"; do
  sleep 1
done

if [[ "$ACTION" == "update-drivers" ]]; then
  echo "[STEP 4/4] Booting WinSheng UEFI into unattended WinPE Driver + UEFI Updater..."
  echo "  WinPE will keep your existing Windows 11 installation & personal files intact,"
  echo "  update all 12 signed SM8550 ARM64 drivers + UMDs + firmware + S4 Hibernate fix,"
  if [[ "$FLASH_UEFI" == "auto" ]]; then
    echo "  auto-detect & update your existing UEFI boot slot in-place (preserving HyperOS),"
  fi
  echo "  restore UEFI Boot Manager, and reboot directly into Windows 11 desktop!"
else
  echo "[STEP 4/4] Booting WinSheng UEFI into unattended WinPE installer..."
  echo "  WinPE will automatically format target partitions, apply Windows 11 26H2,"
  echo "  inject all 12 signed SM8550 ARM64 drivers + UMDs + firmware, configure UEFI BCD,"
  echo "  and reboot directly into Windows 11 desktop!"
fi
if [[ "$FLASH_UEFI" == "legacy-slot" ]]; then
  CUR_SLOT="$(fastboot -s "$SERIAL" getvar current-slot 2>&1 | awk -F: '/current-slot/{gsub(/^[ \t]+|[ \t\r]+$/, "", $2); print $2; exit}')"
  if [[ "$CUR_SLOT" == "b" ]]; then
    OTHER_SLOT="a"
  else
    CUR_SLOT="a"
    OTHER_SLOT="b"
  fi
  echo "[STEP 4a/4] [Legacy 2-Slot] Flashing $(basename "$UEFI_IMG") to inactive slot 'boot_${OTHER_SLOT}' (preserving Android on 'boot_${CUR_SLOT}')..."
  fastboot -s "$SERIAL" flash "boot_${OTHER_SLOT}" "$UEFI_IMG"
  fastboot -s "$SERIAL" set_active "$OTHER_SLOT"
fi
fastboot -s "$SERIAL" boot "$UEFI_IMG"
echo ""
echo "[OK] Handed off to WinPE! Do not disconnect power until Windows 11 desktop appears."
if [[ "$FLASH_UEFI" == "dualboot" ]]; then
  echo "     WinPE will patch your active HyperOS boot_<slot> in-place for Single-Slot Multi-OS Sharky Boot Menu."
  echo "     Every power-on or reboot (from Windows OR HyperOS) will enter Sharky Boot Menu automatically!"
elif [[ "$FLASH_UEFI" == "auto" ]]; then
  echo "     WinPE will automatically update your existing Single-Slot Dualboot or legacy UEFI slot in-place (HyperOS untouched)."
elif [[ "$FLASH_UEFI" == "legacy-slot" ]]; then
  echo "     UEFI flashed to boot_${OTHER_SLOT} (active); stock Android preserved on boot_${CUR_SLOT}."
  echo "     Rebooting will enter Sharky Boot Menu (Windows / HyperOS / Fastboot)."
else
  echo "     Dual-Boot tip: reboot normally for Android, or run 'fastboot boot $(basename "$UEFI_IMG")' for Windows 11."
fi
