#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: GPL-3.0-only
# Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant
# Offline host fixtures only. No camera, firmware dump or network required.
set -euo pipefail
cd "$(dirname "$0")/../.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
python3 -B tools/pilot_tool/models.py --check
for name in raw raw_selectors raw_syncwrite fan burst; do
    cc -std=c11 -O2 -Wall -Wextra -Werror -DPILOT_MODEL_FX30 -Ipatch -Imodules/menu_ui \
        "modules/tests/test_$name.c" -rdynamic -pthread -ldl -lm -o "$t/$name"
    "$t/$name"
done
# Compare both runtime identity arrays with the CP patch map.
python3 -IB - <<'PY'
import hashlib, json, re
from pathlib import Path
cp = json.loads(Path('targets/fx30/patch.json').read_text())['cp']['patch']
header = Path('modules/fx30_common/cp_uipc.h').read_text()
assert cp['target']['patched_sha256'] == 'db3a6565e77861a6bc4f485d29808869c64b076e9b406add9f7970743c7250e7'
for patch, name in zip(cp['patches'], ('hook_patched', 'handler')):
    array = header.split('fx30_cp_uipc_' + name + '[', 1)[1].split('{', 1)[1].split('}', 1)[0]
    assert bytes(int(v, 16) for v in re.findall(r'0x[0-9a-fA-F]+', array)) == bytes.fromhex(patch['after'])
assert len(cp['patches']) == 2
handler = bytes.fromhex(cp['patches'][1]['after'])
assert hashlib.sha256(handler).hexdigest() == 'ebe3924d894ef231e32f738b66aebb3b008350cc4a90470b9e24f48b5f247281'
print('OK: device CP handler and runtime identities')
PY
