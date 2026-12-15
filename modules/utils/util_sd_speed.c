/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
/* Pilot Utils sub-tool: SD Card Speed Limit Bypass (MPR-only)
 *
 * Target: Sony ILCE-6700 (FW 2.00) libmpr.so
 *   RateCheck::GetMediaTransferRateInh @ libmpr.so + 0x0E3F0C (5 instructions / 20 B)
 *   Forces *ok = 1, *inhBit = 0, return 0 without touching appFw.so.
 */

#define _GNU_SOURCE
#include "pilot_utils.h"
#include "pilot_mod_util.h"

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#define MPR_SITE_COUNT 5u
static const uint64_t k_mpr_site_off[MPR_SITE_COUNT] = {
    0x0E3F0Cull, 0x0E3F10ull, 0x0E3F14ull, 0x0E3F18ull, 0x0E3F1Cull
};
static const uint32_t k_mpr_site_stock[MPR_SITE_COUNT] = {
    0xD10A03FFu, /* sub sp, sp, #0x280 */
    0x53001C00u, /* uxtb w0, w0 */
    0x51010404u, /* sub w4, w0, #0x41 */
    0xA9BC7BFDu, /* stp x29, x30, [sp, #-0x40]! */
    0x53001C84u  /* uxtb w4, w4 */
};
static const uint32_t k_mpr_site_patch[MPR_SITE_COUNT] = {
    0x52800024u, /* mov w4, #1 */
    0x39000044u, /* strb w4, [x2]   (*ok = 1) */
    0xB900007Fu, /* str wzr, [x3]   (*inhBit = 0) */
    0x52800000u, /* mov w0, #0      (return 0) */
    0xD65F03C0u  /* ret */
};

#define MPR_CTX_COUNT 6u
static const uint64_t k_mpr_ctx_off[MPR_CTX_COUNT] = {
    0x0E3EECull, 0x0E3EF0ull, 0x0E3EF8ull,
    0x0E3EFCull, 0x0E3F04ull, 0x0E3F08ull
};
static const uint32_t k_mpr_ctx_word[MPR_CTX_COUNT] = {
    0x72001C5Fu, 0x54000080u, 0x1A9F27E0u,
    0xD65F03C0u, 0x1A9F87E0u, 0xD65F03C0u
};

static int g_sd_owned = 0;

static int verify_mpr_context(const PilotApProcMaps *maps, uint64_t base)
{
    for (uint32_t i = 0; i < MPR_CTX_COUNT; ++i) {
        uint64_t addr = base + k_mpr_ctx_off[i];
        if (pilot_ap_find_region(maps, addr, 4u) < 0)
            return 0;
        if (*(const volatile uint32_t *)(uintptr_t)addr != k_mpr_ctx_word[i])
            return 0;
    }
    return 1;
}

static PilotUtilState inspect_sd_state(const PilotApProcMaps *maps, uint64_t base)
{
    if (!base)
        return PILOT_UTIL_STATE_UNAVAIL;
    if (!verify_mpr_context(maps, base))
        return PILOT_UTIL_STATE_CONFLICT;

    uint32_t stock_hits = 0;
    uint32_t patch_hits = 0;
    for (uint32_t i = 0; i < MPR_SITE_COUNT; ++i) {
        uint64_t addr = base + k_mpr_site_off[i];
        if (pilot_ap_find_region(maps, addr, 4u) < 0)
            return PILOT_UTIL_STATE_CONFLICT;
        uint32_t w = *(const volatile uint32_t *)(uintptr_t)addr;
        if (w == k_mpr_site_stock[i])
            stock_hits++;
        else if (w == k_mpr_site_patch[i])
            patch_hits++;
    }
    if (stock_hits == MPR_SITE_COUNT)
        return PILOT_UTIL_STATE_ORIGINAL;
    if (patch_hits == MPR_SITE_COUNT)
        return g_sd_owned ? PILOT_UTIL_STATE_APPLIED : PILOT_UTIL_STATE_PREPATCHED;
    return PILOT_UTIL_STATE_CONFLICT;
}

static int write_mpr_sites(uint64_t base, const uint32_t *words)
{
    uint64_t start = base + k_mpr_site_off[0];
    uint64_t page = start & ~(PILOT_AP_PAGE_SIZE - 1ULL);
    uint64_t end = base + k_mpr_site_off[MPR_SITE_COUNT - 1u] + 4ULL;
    size_t span = (size_t)(((end - page) + PILOT_AP_PAGE_SIZE - 1ULL) & ~(PILOT_AP_PAGE_SIZE - 1ULL));

    if (mprotect((void *)(uintptr_t)page, span, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        return 0;

    for (uint32_t i = 0; i < MPR_SITE_COUNT; ++i) {
        volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)(base + k_mpr_site_off[i]);
        __atomic_store_n(dst, words[i], __ATOMIC_SEQ_CST);
    }
    pilot_ap_flush_icache(start, (size_t)(end - start));

    int restored = (mprotect((void *)(uintptr_t)page, span, PROT_READ | PROT_EXEC) == 0);
    if (!restored)
        return 0;

    for (uint32_t i = 0; i < MPR_SITE_COUNT; ++i) {
        uint32_t got = *(const volatile uint32_t *)(uintptr_t)(base + k_mpr_site_off[i]);
        if (got != words[i])
            return 0;
    }
    return 1;
}

static PilotUtilState sd_speed_status(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    PilotApProcMaps maps;
    if (!pilot_ap_load_maps(&maps) || !maps.libmpr_base) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "libmpr.so not mapped");
        return PILOT_UTIL_STATE_UNAVAIL;
    }
    PilotUtilState st = inspect_sd_state(&maps, maps.libmpr_base);
    if (detail && detail_cap) {
        const char *tag = (st == PILOT_UTIL_STATE_ORIGINAL) ? "ORIGINAL" :
                          (st == PILOT_UTIL_STATE_APPLIED) ? "APPLIED" :
                          (st == PILOT_UTIL_STATE_PREPATCHED) ? "PREPATCHED" : "CONFLICT";
        snprintf(detail, detail_cap, "base=0x%llx state=%s",
                 (unsigned long long)maps.libmpr_base, tag);
    }
    return st;
}

static int sd_speed_apply(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    PilotApProcMaps maps;
    if (!pilot_ap_load_maps(&maps) || !maps.libmpr_base) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "LIBMPR_NOT_FOUND");
        return 0;
    }
    PilotUtilState st = inspect_sd_state(&maps, maps.libmpr_base);
    if (st == PILOT_UTIL_STATE_APPLIED || st == PILOT_UTIL_STATE_PREPATCHED) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, st == PILOT_UTIL_STATE_PREPATCHED
                     ? "ALREADY_PREPATCHED" : "ALREADY_APPLIED");
        return 1;
    }
    if (st != PILOT_UTIL_STATE_ORIGINAL) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "SIGNATURE_CONFLICT");
        return 0;
    }
    if (!write_mpr_sites(maps.libmpr_base, k_mpr_site_patch)) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "MPROTECT_OR_VERIFY_FAIL");
        return 0;
    }
    g_sd_owned = 1;
    if (detail && detail_cap)
        snprintf(detail, detail_cap, "APPLY_OK base=0x%llx",
                 (unsigned long long)maps.libmpr_base);
    return 1;
}

static int sd_speed_revert(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    PilotApProcMaps maps;
    if (!pilot_ap_load_maps(&maps) || !maps.libmpr_base) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "LIBMPR_NOT_FOUND");
        return 0;
    }
    PilotUtilState st = inspect_sd_state(&maps, maps.libmpr_base);
    if (st == PILOT_UTIL_STATE_ORIGINAL) {
        g_sd_owned = 0;
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "ALREADY_ORIGINAL");
        return 1;
    }
    if (st == PILOT_UTIL_STATE_PREPATCHED) {
        /* Persistently patched in libmpr.so before Pilot loaded; still allow
         * temporary in-RAM revert to stock instructions if user toggles OFF. */
        if (!write_mpr_sites(maps.libmpr_base, k_mpr_site_stock)) {
            if (detail && detail_cap)
                snprintf(detail, detail_cap, "REVERT_PREPATCHED_FAIL");
            return 0;
        }
        g_sd_owned = 0;
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "REVERT_OK_FROM_PREPATCHED");
        return 1;
    }
    if (st != PILOT_UTIL_STATE_APPLIED) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "SIGNATURE_CONFLICT");
        return 0;
    }
    if (!write_mpr_sites(maps.libmpr_base, k_mpr_site_stock)) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "MPROTECT_OR_VERIFY_FAIL");
        return 0;
    }
    g_sd_owned = 0;
    if (detail && detail_cap)
        snprintf(detail, detail_cap, "REVERT_OK");
    return 1;
}

const PilotUtilTool g_util_sd_speed = {
    .id     = "sd_speed",
    .apply  = sd_speed_apply,
    .revert = sd_speed_revert,
    .status = sd_speed_status,
};
