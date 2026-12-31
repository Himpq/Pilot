#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags=(-Wall -Wextra -Werror -I../../sdk -I../../patch -I../menu_ui -I../pilot_canvas -I.)
for target in A6700:200 A7C2:201; do
    gcc "${flags[@]}" -DPILOT_MODEL_${target%:*} -DSIGMA_FW_${target#*:} \
        -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections \
        -Wl,--export-dynamic-symbol=pilot_ui_get_language_code_v1 \
        tests/test_localization.c -ldl -pthread -o "$tmp/localization"
    "$tmp/localization"
done
