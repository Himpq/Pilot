#!/usr/bin/env bash
# Shared by the module and host fixtures.
lcdcal_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
if [[ -z ${PYTHON:-} ]]; then
    PYTHON=python3
    for env in "$lcdcal_dir/../../.venv" "$lcdcal_dir/../../../../.venv"; do
        if [[ -x $env/bin/python ]]; then PYTHON="$env/bin/python"; break; fi
    done
fi

build_lcdcal_cp() {
    local dir=$1
    shift
    zig cc -target thumb-freestanding-eabi -mcpu=cortex_a15 -Oz -mfloat-abi=soft \
        -ffreestanding "$@" \
        -fno-stack-protector -fno-unwind-tables -Wall -Werror \
        -c "$lcdcal_dir/src/display_cp.c" -o "$dir/display_cp.o"
    "$PYTHON" "$lcdcal_dir/tools/display_object.py" "$dir/display_cp.o" "$dir/display_object.h"
}
