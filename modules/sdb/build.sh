#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: MIT
# Pilot: https://github.com/Himpq/Pilot
# Build pilot_sdb for Sony ILCE-6700 2.00 and ILCE-7CM2 (A7 C II) 2.01.
#
#   bash modules/sdb/build.sh                         # a6700 Wi-Fi + USB -> build/pilot_sdb.so
#   PILOT_MODEL=a7c2 bash modules/sdb/build.sh        # a7c2  -> build/pilot_sdb_a7c2.so
#   PILOT_MODEL=all bash modules/sdb/build.sh         # both default artifacts
#   PILOT_MODEL=a7c2 bash modules/sdb/build.sh /path/to/pilot_sdb_a7c2.so
#
# Set PILOT_SYSROOT (or model-specific PILOT_A6700_SYSROOT / PILOT_A7C2_SYSROOT)
# and optionally PILOT_CC for the cross toolchain.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
MODULE_DIR="$ROOT/modules/sdb"
BUILD_DIR="$ROOT/build"

build_one() {
    local model="$1"
    local out_override="${2:-}"
    local CC="${PILOT_CC:-${AARCH64_CC:-}}"
    local model_flags=() model_sym default_out sysroot out soname

    if [ -z "$CC" ]; then
        if command -v aarch64-linux-gnu-gcc-11 >/dev/null 2>&1; then
            CC="aarch64-linux-gnu-gcc-11"
        elif command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
            CC="aarch64-linux-gnu-gcc"
        else
            echo "aarch64-linux-gnu-gcc not found (set PILOT_CC)" >&2
            exit 1
        fi
    fi
    command -v "$CC" >/dev/null 2>&1 || { echo "compiler $CC not found" >&2; exit 1; }

    case "$model" in
        a6700)
            model_flags=(-DPILOT_MODEL_A6700 -DPILOT_SDB_USB -I"${3:?A6700 needs the verified USB images}")
            model_sym="pilot_module_model_a6700"
            default_out="$BUILD_DIR/pilot_sdb.so"
            sysroot="${PILOT_SYSROOT:-${PILOT_A6700_SYSROOT:-/home/cameraemu/.cache/a6700-kernel-20230712/a6700-original-boot/pilot-merged-root-test}}"
            ;;
        a7c2)
            model_flags=(-DPILOT_MODEL_A7C2)
            model_sym="pilot_module_model_a7c2"
            default_out="$BUILD_DIR/pilot_sdb_a7c2.so"
            sysroot="${PILOT_SYSROOT:-${PILOT_A7C2_SYSROOT:-/opt/a7c2-sysroot}}"
            ;;
        *)
            echo "Unsupported PILOT_MODEL=$model (expected a6700, a7c2, or all)" >&2
            exit 1
            ;;
    esac

    local sysroot_flags=()
    if [ -d "$sysroot/usr/include" ]; then
        # Do not pass --sysroot here: Debian's cross GCC 15 puts its own
        # aarch64-linux-gnu headers ahead of the sysroot and redirects
        # sscanf/strtol to glibc 2.38+ __isoc23_* symbols.  Explicit -I/-L puts
        # the camera sysroot first.
        sysroot_flags=(-I"$sysroot/usr/include")
    elif [ -d "$sysroot/lib" ]; then
        # Runtime-only camera rootfs (e.g. A6700) has lib/ without usr/include.
        sysroot_flags=(--sysroot="$sysroot")
    else
        echo "sysroot $sysroot has neither usr/include nor lib (set PILOT_SYSROOT or PILOT_${model^^}_SYSROOT)" >&2
        exit 1
    fi
    out="${out_override:-$default_out}"
    soname="$(basename "$out")"
    mkdir -p "$(dirname "$out")"

    "$CC" "${sysroot_flags[@]}" \
        -std=c11 -O2 -march=armv8-a -mno-outline-atomics \
        -fno-stack-protector -fPIC -fvisibility=hidden \
        -Wall -Wextra -Werror \
        "${model_flags[@]}" \
        -I"$ROOT/sdk" -I"$ROOT/patch" -I"$ROOT/modules/menu_ui" \
        -I"$MODULE_DIR" -I"$ROOT/tools/runtime" \
        "$MODULE_DIR/pilot_sdb.c" "$ROOT/tools/runtime/pilot_sha256.c" \
        -shared -nostdlib -Wl,--no-undefined -Wl,--no-as-needed \
        -Wl,--build-id=none -Wl,-soname,"$soname" \
        -L"$sysroot/lib" -L"$sysroot/usr/lib" -o "$out" \
        -l:libpthread.so.0 -l:libdl.so.2 -l:libc.so.6 -lgcc

    readelf -h "$out" | grep -q AArch64 || { echo "not AArch64: $out" >&2; exit 1; }
    if readelf -d "$out" | grep -q '(TEXTREL)'; then
        echo "TEXTREL found in $out" >&2
        exit 1
    fi
    for sym in pilot_module_init "$model_sym"; do
        readelf --dyn-syms -W "$out" | grep -qF "$sym" || {
            echo "missing exported symbol: $sym in $out" >&2
            exit 1
        }
    done
    if readelf --dyn-syms -W "$out" | grep -q '__isoc23_'; then
        echo "glibc 2.38+ (__isoc23_*) symbols found in $out" >&2
        exit 1
    fi
    local max_glibc
    max_glibc="$(readelf -VW "$out" | grep -oE 'GLIBC_[0-9]+\.[0-9]+' | sed 's/^GLIBC_//' | sort -uV | tail -1 || true)"
    if [ -n "$max_glibc" ] && [ "$(printf '%s\n' "$max_glibc" 2.25 | sort -V | tail -1)" != "2.25" ]; then
        echo "glibc requirement GLIBC_$max_glibc exceeds camera glibc 2.25 in $out" >&2
        exit 1
    fi
    local meta_count
    meta_count="$(grep -ao '@PILOT_META@id=pilot_sdb;ver=0.2.1;' "$out" | wc -l | tr -d '[:space:]')"
    if [ "$meta_count" != "1" ]; then
        echo "expected exactly one PILOT_META marker in $out, found ${meta_count:-0}" >&2
        exit 1
    fi

    echo "model:        $model"
    echo "compiler:     $CC"
    echo "sysroot:      $sysroot"
    echo "glibc max:    ${max_glibc:-none}"
    echo "soname:       $soname"
    sha256sum "$out"
    stat -c '%n %s bytes' "$out"
}

# The USB builder sources build_one after generating and verifying the drivers.
if [[ ${BASH_SOURCE[0]} != "$0" ]]; then
    return
fi

model=${PILOT_MODEL:-a6700}
if [[ $model == all && -n ${1:-} ]]; then
    echo "PILOT_MODEL=all does not accept an output path" >&2
    exit 1
fi

if [[ $model == a6700 || $model == all ]]; then
    out=${1:-$BUILD_DIR/pilot_sdb.so}
    if [[ -n ${PILOT_CC:-${AARCH64_CC:-}} || -n ${PILOT_SYSROOT:-${PILOT_A6700_SYSROOT:-}} ]]; then
        # An explicit cross toolchain consumes the same verified images.
        mkdir -p "$BUILD_DIR"
        images=$(mktemp -d "$BUILD_DIR/sdb-images.XXXXXX")
        trap 'rm -rf "$images"' EXIT
        bash "$MODULE_DIR/usb/build.sh" --images "$images"
        build_one a6700 "$out" "$images"
    elif [[ $model == all && -z ${PILOT_A7C2_SYSROOT:-} && ! -d /opt/a7c2-sysroot ]]; then
        # Both targets use the same glibc 2.25 ABI. Keep per-model flags and checks.
        exec bash "$MODULE_DIR/usb/build.sh" "$out" all
    else
        bash "$MODULE_DIR/usb/build.sh" "$out"
    fi
    [[ $model == all ]] || exit 0
    model=a7c2
fi
build_one "$model" "${1:-}"
