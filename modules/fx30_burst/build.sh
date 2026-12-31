#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
# SPDX-License-Identifier: GPL-3.0-only
# Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant
set -euo pipefail
exec bash "$(dirname "$0")/../fx30_common/build.sh" burst "$@"
