#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: GPL-3.0-only
# Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant
# Shared FX30 single-source modules. Keep the per-module build.sh entry points.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
name=${1:-}
flags=(-O2)
libs=()
model=PILOT_MODEL_FX30
case "$name" in
  fan) ;;
  burst) flags=(-O3 -ffunction-sections -fdata-sections -Wl,--gc-sections); libs=(-l:libpthread.so.0) ;;
  *) echo "Unsupported module: $name" >&2; exit 2 ;;
esac
base=pilot_${name#pilot_}
out=${2:-$root/fx30_$name/build/$base.so}
mkdir -p "$(dirname "$out")"
dest=$out
stage=$(mktemp -d "$(dirname "$out")/.pilot-build.XXXXXX")
out="$stage/$base.so"
trap 'rm -f -- "$out"; rmdir -- "$stage"' EXIT
sdk="$root/.."
source="$root/fx30_$name/$base.c"
"${AARCH64_CC:-aarch64-linux-gnu-gcc}" -std=c11 "${flags[@]}" -march=armv8-a -mno-outline-atomics \
  -fno-stack-protector -fPIC -fvisibility=hidden -Wall -Wextra -Werror -D"$model" \
  -I"$sdk/patch" -I"$sdk/modules/menu_ui" -shared -nostdlib \
  -Wl,-soname,$base.so,--no-undefined,--no-as-needed,--build-id=none,-z,max-page-size=0x1000 \
  "$source" -L"${PILOT_A6700_SYSROOT:?}/lib" \
  "${libs[@]}" -l:libdl.so.2 -l:libc.so.6 -lgcc -o "$out"
if [[ $name == burst ]]; then
  "${AARCH64_STRIP:-aarch64-linux-gnu-strip}" --strip-unneeded "$out"
fi
readelf -h "$out" | grep AArch64 >/dev/null
readelf --dyn-syms -W "$out" | grep ' pilot_module_init$' >/dev/null
if [[ $name == precapture ]]; then
  readelf -W --dyn-syms "$out" | grep ' pilot_precapture_shift_attach_v1$' >/dev/null
fi
if readelf -d "$out" | grep '(TEXTREL)' >/dev/null; then
  echo "Text relocation in $out" >&2; exit 1
fi
# Missing camera libraries can silently select the toolchain's newer libc.
# Do not publish an incompatible module, including on single-module builds.
versions=$(readelf -W --version-info "$out" | awk '/Name: GLIBC_/ {print $3}' | sort -u)
if [[ -n $versions && $versions != GLIBC_2.17 ]]; then
  echo "Unsupported GLIBC requirements in $out: $versions (FX30 requires GLIBC_2.17)" >&2
  exit 1
fi
mv -f -- "$out" "$dest"
rmdir -- "$stage"
trap - EXIT
out=$dest
sha256sum "$out"
stat -c '%n %s bytes' "$out"
