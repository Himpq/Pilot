#!/usr/bin/env bash
# Build only in a disposable arm64 container. No access to devices or networking.
set -euo pipefail
pilot=$(cd "$(dirname "$0")/../../.." && pwd)
root=${A6700_ROOT:-$(cd "$pilot/../.." && pwd)}
fw=$root/fw-out/firmware.tar_unpacked/0700_part_image/dev
out=${USB_BUILD_DIR:-$pilot/build/sdb-usb}
archive=$root/emulation/build/sony-ilce6700-ver200-linux-kernel.tar.gz
map=$root/emulation/build/kernel-analysis-a6700/System.map
timeconst=$root/analysis/evidence/ap-resident-abi-kbuild-offline-20261108-u1/snapshots/generated/include/generated/timeconst.h
for file in "$archive" "$map" "$timeconst" "$fw/nflasha15_unpacked/kmod/libcomposite.ko" "$fw/nflasha7_unpacked/lib/libc-2.25.so" "$fw/nflasha15_unpacked/lib/appFw.so"; do
    [[ -f $file ]] || { echo "Missing $file" >&2; exit 1; }
done
# Keep generated kernel assets separate from the installable SDB module.
target=${1:-$out/pilot_sdb.so}
if [[ $target == --images ]]; then
    out=${2:?Missing USB image output directory}
    name=""
    model=a6700
else
    name=$(basename "$target")
    model=${2:-a6700}
fi
mkdir -p "$out"
out=$(cd "$out" && pwd)
docker run --rm --platform linux/arm64 --network none \
  -v "$pilot:/pilot:ro" -v "$out:/out" -v "$archive:/kernel.tar.gz:ro" \
  -v "$map:/System.map:ro" -v "$timeconst:/timeconst.h:ro" \
  -v "$fw/nflasha7_unpacked/lib:/stock-lib:ro" \
  -v "$fw/nflasha15_unpacked/kmod:/stock-kmod:ro" \
  -v "$fw/nflasha15_unpacked/lib/appFw.so:/appFw.so:ro" \
  "${USB_BUILD_IMAGE:-rust:1-bookworm}" bash /pilot/modules/sdb/usb/kbuild.sh "$name" "$model"
if [[ -n $name && ! $target -ef $out/$name ]]; then
    mkdir -p "$(dirname "$target")"
    cp "$out/$name" "$target"
fi
if [[ $model == all ]]; then
    cp "$out/pilot_sdb_a7c2.so" "$pilot/build/pilot_sdb_a7c2.so"
fi
