#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
mod="$root/modules/lcdcal"
source "$mod/tools/build_ap.sh"
source "$mod/tools/build_cp.sh"
dir=$(mktemp -d "${TMPDIR:-/tmp}/pilot-lcdcal.XXXXXX")
trap 'rm -rf "$dir"' EXIT
build_lcdcal_cp "$dir"
build_lcdcal_ap "${1:-$root/build/pilot_lcdcal.so}" pilot_lcdcal.so \
    -I"$dir" -I"$root/modules/menu_ui" "$mod/src/lcdcal.c" "$root/modules/video_modes/video_mode_patches.c"
