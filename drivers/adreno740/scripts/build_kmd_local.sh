#!/usr/bin/env bash
set -euo pipefail
WDK="${WDK_ROOT:-$HOME/.winsheng_wdk/c}"
VER="$(ls "$WDK/Include" | head -n 1)"
CC="${WIN_CC:-/opt/homebrew/opt/llvm/bin/clang}"
LLD="${WIN_LLD:-/opt/homebrew/bin/lld-link}"
RC="${WIN_RC:-/opt/homebrew/opt/llvm/bin/llvm-rc}"
OSSL="${OSSLSIGNCODE:-/opt/homebrew/bin/osslsigncode}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/kmd/src"
OUT="${1:-$ROOT/build_local/v278}"
if [ -z "${CERT_DIR:-}" ]; then
  if [ -d "$ROOT/../../kit/SM8550Kit/certs" ]; then
    CERT_DIR="$ROOT/../../kit/SM8550Kit/certs"
  elif [ -d "$ROOT/../../../SM8550Kit/certs" ]; then
    CERT_DIR="$ROOT/../../../SM8550Kit/certs"
  else
    CERT_DIR="$ROOT/../SM8550Kit/certs"
  fi
fi
mkdir -p "$OUT"
rm -f "$OUT"/*.obj "$OUT"/*.res "$OUT/Adreno740_unsigned.sys" "$OUT/Adreno740.sys"

CFLAGS=(
  --target=aarch64-pc-windows-msvc
  -fms-extensions -fms-compatibility -fms-compatibility-version=19.38
  -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DNTDDI_VERSION=0x0A00000F
  -DPOOL_ZERO_DOWN_LEVEL_SUPPORT=1
  -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe
  -O2 -Wall -Wextra -Wno-unknown-pragmas -Wno-microsoft-anon-tag -Wno-pragma-pack
  -Wno-missing-field-initializers -Wno-unused-parameter -Wno-ignored-attributes
  -Wno-incompatible-pointer-types-discards-qualifiers
  -I"$SRC"
  -I"$SRC/.."
  -isystem "$WDK/Include/$VER/km"
  -isystem "$WDK/Include/$VER/shared"
  -isystem "$WDK/Include/$VER/km/crt"
)

for f in a740_sched.c ddi.c disp.c disp_mpo.c dp.c eng.c hw.c log.c msm.c; do
  "$CC" "${CFLAGS[@]}" -c "$SRC/$f" -o "$OUT/${f%.c}.obj"
done
"$CC" --target=aarch64-pc-windows-msvc -c "$SRC/smc_arm64.S" -o "$OUT/smc_arm64.obj"
RES_ARGS=()
if [ -f "$SRC/adreno740.rc" ] && [ -x "$RC" ]; then
  "$RC" -FO "$OUT/adreno740.res" -- "$SRC/adreno740.rc"
  RES_ARGS=("$OUT/adreno740.res")
fi

"$LLD" /NOLOGO /DRIVER /SUBSYSTEM:NATIVE,10.00 /OSVERSION:10.0 \
  /BASE:0x1C0000000 /DYNAMICBASE /HIGHENTROPYVA /FIXED:NO /NXCOMPAT \
  /TSAWARE:NO /INTEGRITYCHECK /INCREMENTAL:NO /MERGE:.rdata=.text \
  /ENTRY:GsDriverEntry \
  /OUT:"$OUT/Adreno740_unsigned.sys" \
  "$OUT"/*.obj \
  "${RES_ARGS[@]}" \
  "$WDK/Lib/$VER/km/arm64/ntoskrnl.lib" \
  "$WDK/Lib/$VER/km/arm64/hal.lib" \
  "$WDK/Lib/$VER/km/arm64/displib.lib" \
  "$WDK/Lib/$VER/km/arm64/libcntpr.lib" \
  "$WDK/Lib/$VER/km/arm64/bufferoverflowfastfailk.lib"

rm -f "$OUT/Adreno740.sys"
"$OSSL" sign -certs "$CERT_DIR/winsheng_test.pem" -key "$CERT_DIR/winsheng_test.key" \
  -h sha256 -n "WinSheng Adreno740 WDDM 2.7 KMD" \
  -in "$OUT/Adreno740_unsigned.sys" -out "$OUT/Adreno740.sys"

python3 - "$OUT/Adreno740.sys" << 'PY'
import sys, struct, hashlib
p = sys.argv[1]
d = open(p, "rb").read()
pe = struct.unpack_from("<I", d, 0x3c)[0]
mach = struct.unpack_from("<H", d, pe+4)[0]
sub = struct.unpack_from("<H", d, pe+24+68)[0]
dllc = struct.unpack_from("<H", d, pe+24+70)[0]
print(f"[OK] {p}: {len(d):,} B | mach=0x{mach:04x} sub={sub} dllc=0x{dllc:04x} | sha256={hashlib.sha256(d).hexdigest()}")
assert mach == 0xaa64 and sub == 1 and dllc == 0x01e0
PY
