/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
/* Verify short entry-point fingerprints against FX30 6.01 before using its ABI.
 * FNV-1a of 96 RX bytes is a compatibility check, not authentication. */
#pragma once
#include "pilot.h"

struct fx_anchor { uint32_t off, fingerprint; };
static inline int fx_check_anchors(const PilotApi *api, uintptr_t base,
                                   const struct fx_anchor *list, size_t n)
{
    if (!base || !api->memory_read || !(api->feature_flags & PILOT_FEATURE_APPFW_MEMORY))
        return 0;
    for (size_t i = 0; i < n; ++i) {
        uint8_t buf[96];
        if (api->memory_read(base + list[i].off, buf, sizeof(buf)) != PILOT_STATUS_OK)
            return 0;
        uint32_t h = 2166136261u;
        for (size_t j = 0; j < sizeof(buf); ++j) h = (h ^ buf[j]) * 16777619u;
        if (h != list[i].fingerprint) return 0;
    }
    return 1;
}
