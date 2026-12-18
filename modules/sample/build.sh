#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
MOD="$ROOT/modules/sample"
BUILD_DIR="$ROOT/build"
SYSROOT="${PILOT_SYSROOT:-${PILOT_A6700_SYSROOT:-/home/cameraemu/.cache/a6700-kernel-20230712/a6700-original-boot/pilot-merged-root-test}}"
CC="${AARCH64_CC:-aarch64-linux-gnu-gcc-11}"
PYTHON="${PILOT_PYTHON:-python3}"
MODEL="${PILOT_MODEL:-a6700}"
TMP_DIRS=()

cleanup_tmp_dirs() {
    local d
    for d in "${TMP_DIRS[@]:-}"; do
        [ -n "$d" ] && rm -rf "$d"
    done
}
trap cleanup_tmp_dirs EXIT

build_one() {
    local model="$1"
    local out_override="${2:-}"
    local model_macro default_out model_sym

    case "$model" in
        a6700)
            model_macro="PILOT_MODEL_A6700"
            model_sym="pilot_module_model_a6700"
            default_out="$BUILD_DIR/pilot_sample.so"
            ;;
        fx30)
            model_macro="PILOT_MODEL_FX30"
            model_sym="pilot_module_model_fx30"
            default_out="$BUILD_DIR/pilot_sample_fx30.so"
            ;;
        a7c2)
            model_macro="PILOT_MODEL_A7C2"
            model_sym="pilot_module_model_a7c2"
            default_out="$BUILD_DIR/pilot_sample_a7c2.so"
            ;;
        *)
            echo "unsupported PILOT_MODEL: $model (expected a6700, fx30, a7c2, or all)" >&2
            exit 1
            ;;
    esac

    local out="${out_override:-$default_out}"
    local tmp
    tmp="$(mktemp -d /tmp/pilot-sample.XXXXXX)"
    TMP_DIRS+=("$tmp")

    mkdir -p "$(dirname "$out")"
    "$CC" --sysroot="$SYSROOT" -std=c11 -O2 -march=armv8-a -mno-outline-atomics \
        -fno-stack-protector -fPIC -fvisibility=hidden -Wall -Wextra -Werror \
        -D"$model_macro" \
        -I "$ROOT/patch" -I "$ROOT/sdk" -I "$ROOT/modules/menu_ui" \
        -c "$MOD/pilot_sample.c" -o "$tmp/pilot_sample.o"

    "$CC" --sysroot="$SYSROOT" -shared -nostdlib -Wl,-soname,"$(basename "$out")" \
        -Wl,--no-undefined -Wl,--no-as-needed -Wl,--build-id=none \
        -L"$SYSROOT/lib" -o "$out" "$tmp/pilot_sample.o" \
        -l:libpthread.so.0 -l:libdl.so.2 -l:libc.so.6 -lgcc

    local elf_header elf_dynamic elf_symbols
    elf_header="$(readelf -h "$out")"
    elf_dynamic="$(readelf -d "$out")"
    elf_symbols="$(readelf -sW "$out")"
    grep -q AArch64 <<<"$elf_header"
    if grep -q '(TEXTREL)' <<<"$elf_dynamic"; then
        echo "text relocation found in $out" >&2
        exit 1
    fi
    grep -q 'pilot_module_init' <<<"$elf_symbols"
    grep -q "$model_sym" <<<"$elf_symbols"

    "$PYTHON" "$ROOT/tools/verify_module_release.py" sample "$out" --inspect
}

if [ "$MODEL" = "all" ]; then
    build_one a6700
    build_one fx30
    build_one a7c2
else
    build_one "$MODEL" "${1:-}"
fi
