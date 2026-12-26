#!/usr/bin/env bash
set -euo pipefail
MOD="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PILOT="$(cd "$MOD/../.." && pwd)"
PRIV="${AI_WB_PRIVATE_DIR:-}"
TARGET="${AI_WB_TARGET:-a6700_fw200}"
SYSROOT=${PILOT_A6700_SYSROOT:-/home/cameraemu/.cache/a6700-kernel-20230712/a6700-original-boot/pilot-merged-root-test}
CC=${AARCH64_CC:-aarch64-linux-gnu-gcc-11}
THUMB=${PILOT_THUMB_PREFIX:-arm-linux-gnueabihf-}
OUT=${1:-$PILOT/build/pilot_ai_wb.so}
STUB_BIN="$PILOT/build/cp_ai_wb_stub.bin"

if [ -z "$PRIV" ] || [ ! -d "$PRIV/backend" ] || [ ! -d "$PRIV/sdk" ]; then
    echo "ERROR: set AI_WB_PRIVATE_DIR to the private AI WB porting package." >&2
    exit 1
fi

TMP="$(mktemp -d /tmp/pilot-ai-wb.XXXXXX)"
trap 'rm -rf "$TMP"' EXIT

mkdir -p "$(dirname "$OUT")"
"${THUMB}as" --defsym AI_WB_HUB=1 -march=armv7-a -mthumb "$PRIV/backend/cp_ai_wb_stub.S" -o "$TMP/stub.o"
"${THUMB}ld" -Ttext=0 -e cp_ai_wb_stub_start "$TMP/stub.o" -o "$TMP/stub.elf"
"${THUMB}objcopy" -O binary -j .text "$TMP/stub.elf" "$STUB_BIN"
HOOK_OFF="$("${THUMB}nm" "$TMP/stub.elf" | awk '$3=="cp_ai_wb_hook_entry"{print "0x"$1}')"
if [ -z "$HOOK_OFF" ]; then
    echo "ERROR: cp_ai_wb_hook_entry not found in stub.elf" >&2
    exit 1
fi

python3 - "$STUB_BIN" "$TMP/cp_ai_wb_stub_blob.h" "$HOOK_OFF" << 'PY'
import sys
from pathlib import Path
data = Path(sys.argv[1]).read_bytes()
hook_off = sys.argv[3]
lines = [f"#define CP_AI_WB_HOOK_OFF {hook_off}u", f"static const uint8_t kCpAiWbStub[{len(data)}] = {{"]
for i in range(0, len(data), 12):
    lines.append("    " + "".join(f"0x{b:02x}, " for b in data[i:i+12]))
lines.append("};")
Path(sys.argv[2]).write_text("\n".join(lines) + "\n", encoding="ascii")
PY

"$CC" -std=c11 -O2 -march=armv8-a -mno-outline-atomics -fno-stack-protector \
    -fPIC -fvisibility=hidden -Wall -Wextra -Werror \
    -DAI_WB_TARGET_${TARGET^^}=1 \
    -I "$PILOT/patch" -I "$PRIV/sdk" -I "$PILOT/sdk" -I "$MOD" -I "$PRIV/backend" -I "$TMP" \
    -c "$MOD/pilot_ai_wb.c" -o "$TMP/pilot_ai_wb.o"
"$CC" --sysroot="$SYSROOT" -shared -nostdlib -Wl,--no-undefined -Wl,--build-id=none \
    -Wl,-soname,pilot_ai_wb.so -L"$SYSROOT/lib" -o "$OUT" "$TMP/pilot_ai_wb.o" \
    -l:libpthread.so.0 -l:libdl.so.2 -l:libm.so.6 -l:libc.so.6 -lgcc

ls -lh "$OUT" "$STUB_BIN"
