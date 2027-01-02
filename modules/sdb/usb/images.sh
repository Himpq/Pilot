#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: MIT
# Pilot: https://github.com/Himpq/Pilot
# Convert the verified gadget modules into the arrays used by sdb_usb.h.
set -euo pipefail
cd "$1"
sha256sum --check --strict SHA256SUMS >&2
for name in u_ether usb_f_ecm g_ether usb_f_ncm g_ncm; do
    printf 'static const unsigned char image_%s[] = {\n' "$name"
    od -An -v -tu1 "$name.ko" | awk '{$1=$1; print $0 ","}' OFS=,
    echo '};'
done
