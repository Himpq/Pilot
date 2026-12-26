#!/usr/bin/env bash
# Host-side tests only; no camera attached or accessed.
set -euo pipefail
cd "$(dirname "$0")/../../.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
opts=(-std=c11 -O2 -Wall -Wextra -UNDEBUG -ffunction-sections -fdata-sections -Ipatch -Isdk -Imodules/menu_ui)
for case in flex_exposure look_refresh fl23_gamma; do
    "${CC:-cc}" "${opts[@]}" "modules/utils/tests/test_${case}.c" -Wl,--gc-sections -pthread -ldl -o "$out/$case"
    "$out/$case"
    echo "PASS $case"
done
