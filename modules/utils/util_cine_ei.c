/* Pilot Utils sub-tool: Cine EI RAMPATCH (Complete Step 1-8)
 *
 * Target: Sony ILCE-6700 (FW 2.00) appFw.so (model_index == 4)
 *   Step 1: Log shooting menu columns (cols3/cols4), persist_unit +0xB/+0xC, item_state
 *   Step 2: 7 support bits + 114 atomic counter/flag pairs (unordered_map lookup)
 *   Step 3: HIGH anchor pair (0x8D915E8/0x8D915EC: 26 -> 19)
 *   Step 4: Title-reader Base ISO fix (4 single-instruction sites)
 *   Step 5: Consistency fix (5 sites + 176B near RX island + optional EI normalization)
 *   Step 6: Common ISO single BL replacement (0x223A618)
 *   Step 7: LV FooterTouch EI route (3 sites + 80B near RX island)
 *   Step 8: Base Request ISO coupling (2 sites + 560B near RX island + 4KB RW stats page)
 *
 * Revert runs strictly in reverse order (Step 8 -> Step 1). Allocated RX islands
 * are retained and reused on re-apply so no concurrent thread can ever return into
 * an unmapped page.
 */

#define _GNU_SOURCE
#include "pilot_utils.h"
#include "pilot_mod_util.h"
#include "cine_ei_tables.h"
#include "cine_ei_ui_table.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* Layout inside the single shared 4KB RX trampoline page:
 *   +0x000 .. +0x0AF : Step 5 island (176 B)
 *   +0x100 .. +0x14F : Step 7 island (80 B)
 *   +0x200 .. +0x42F : Step 8 island (560 B)
 *   +0x500 .. +0x5C7 : V14 BB+CP ISO bridge (200 B)
 */
#define CEI_SHARED_S5_OFF  0x000ull
#define CEI_SHARED_S7_OFF  0x100ull
#define CEI_SHARED_S8_OFF  0x200ull
#define CEI_SHARED_V14_OFF 0x500ull
#define CEI_SHARED_TOTAL   (CEI_SHARED_V14_OFF + CEI_V14_ISLAND_SIZE)

static char g_cei_err[128];

/* --- Runtime state retained across apply / revert --- */
typedef struct CineEiRuntime {
    int      applied;
    uint64_t base;

    /* Step 0 (UI source + footer + compiled defaults) */
    int      s0_applied;

    /* Step 1 saved values */
    int      s1_applied;
    uint8_t  s1_cols3_orig[CEI_S1_COLS_LEN];
    uint8_t  s1_cols4_orig[CEI_S1_COLS_LEN];
    uint64_t s1_persist_unit;
    uint8_t  s1_avail_b_orig;
    uint8_t  s1_avail_c_orig;
    uint64_t s1_item_addr;
    uint8_t  s1_item_orig;

    /* Step 2 saved values */
    int      s2_applied;
    uint64_t s2_support_sites[CEI_S2_SUPPORT_COUNT];
    uint32_t s2_saved_counts[CEI_S2_PAIR_COUNT];
    uint8_t  s2_saved_flags[CEI_S2_PAIR_COUNT];

    /* Step 3 saved values */
    int      s3_applied;
    uint32_t s3_anchor_a_orig;
    uint32_t s3_anchor_b_orig;

    /* Step 4..8 + V14 flags & retained islands */
    int      s4_applied;
    int      s5_applied;
    int      s6_applied;
    int      s7_applied;
    int      s8_applied;
    int      v14_applied;

    uint64_t s5_island;
    uint64_t s7_island;
    uint64_t s8_island;
    uint64_t s8_stats;
    uint64_t v14_island;
} CineEiRuntime;

static CineEiRuntime g_cei;

/* --- Memory read/write helpers --- */
static uint64_t rd_le(uint64_t addr, uint32_t width)
{
    uint64_t v = 0;
    const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)addr;
    for (uint32_t i = 0; i < width; ++i)
        v |= ((uint64_t)p[i]) << (i * 8u);
    return v;
}

static void put_u32_le(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_u64_le(uint8_t *dst, uint64_t v)
{
    for (uint32_t i = 0; i < 8u; ++i)
        dst[i] = (uint8_t)((v >> (i * 8u)) & 0xFFu);
}

static int is_rw_data(const PilotApProcMaps *maps, uint64_t addr, size_t len)
{
    int r = pilot_ap_find_region(maps, addr, len);
    return r >= 0 && ((maps->entries[r].prot & 3u) == 3u) &&
           ((maps->entries[r].prot & 4u) == 0u);
}

static int check_guards_skip_sites(const PilotApProcMaps *maps,
                                   uint64_t base,
                                   const CineEiGuard20 *guards,
                                   size_t guard_count,
                                   const CineEiSite32 *sites,
                                   size_t site_count)
{
    for (size_t g = 0; g < guard_count; ++g) {
        for (uint32_t n = 0; n < 20u; ++n) {
            uint64_t off = guards[g].offset + n;
            int skip = 0;
            for (size_t s = 0; s < site_count; ++s) {
                if (off >= sites[s].offset && off < sites[s].offset + 4ull) {
                    skip = 1;
                    break;
                }
            }
            if (skip)
                continue;
            uint64_t addr = base + off;
            if (pilot_ap_find_region(maps, addr, 1u) < 0) {
                snprintf(g_cei_err, sizeof(g_cei_err), "GUARD_UNMAPPED(g=%zu,off=0x%llx)",
                         g, (unsigned long long)off);
                return 0;
            }
            uint8_t got = *(const volatile uint8_t *)(uintptr_t)addr;
            if (got != guards[g].bytes[n]) {
                snprintf(g_cei_err, sizeof(g_cei_err), "GUARD_MISMATCH(g=%zu,off=0x%llx,got=%02x,exp=%02x)",
                         g, (unsigned long long)off, (unsigned)got, (unsigned)guards[g].bytes[n]);
                return 0;
            }
        }
    }
    return 1;
}

/* --- Engine readiness check (shared with boot wait) --- */
static int check_engine_idle_basic(const PilotApProcMaps *maps, uint64_t base)
{
    if (pilot_ap_find_region(maps, base + 0x4F21310ull, 4u) < 0 ||
        rd_le(base + 0x4F21310ull, 4u) != 4u) {
        return 0;
    }
    if (pilot_ap_find_region(maps, base + 0x8D22478ull, 8u) < 0)
        return 0;
    uint64_t mgr = rd_le(base + 0x8D22478ull, 8u);
    if (!mgr || pilot_ap_find_region(maps, mgr, 0x80u) < 0)
        return 0;
    if (rd_le(mgr + 0x78ull, 1u) != 1u ||
        rd_le(mgr + 8ull, 1u) != 0u ||
        rd_le(mgr + 9ull, 1u) != 0u) {
        return 0;
    }
    if (pilot_ap_find_region(maps, base + 0x8D986F8ull, 8u) < 0 ||
        rd_le(base + 0x8D986F8ull, 4u) != 0u ||
        rd_le(base + 0x8D986FCull, 4u) != 0u) {
        return 0;
    }
    for (uint32_t i = 0; i < CEI_S2_GROUP_COUNT; ++i) {
        uint64_t r = base + 0x8D0E448ull + (uint64_t)k_cei_s2_groups[i].exclusion * 24ull;
        if (pilot_ap_find_region(maps, r, 24u) < 0 ||
            rd_le(r, 4u) != k_cei_s2_groups[i].exclusion ||
            rd_le(r + 16ull, 1u) != 0u ||
            rd_le(r + 19ull, 1u) != 0u) {
            return 0;
        }
    }
    return 1;
}

int util_cine_ei_wait_ready(const PilotApi *api, uint32_t max_tries, uint32_t step_ms)
{
    (void)api;
    PilotApProcMaps maps;
    for (uint32_t t = 0; t < max_tries; ++t) {
        if (pilot_ap_load_maps(&maps) && maps.appfw_base &&
            check_engine_idle_basic(&maps, maps.appfw_base)) {
            return 1;
        }
        pm_sleep_ms(step_ms);
    }
    return 0;
}

/* =========================================================================
 * Step 0: UI source (shooting_ei_text_visible, main1 slots, 0x506..0x50A col3),
 *         footer geometry (footer_x, footer_width), and compiled defaults (65 items)
 * ========================================================================= */
static int step0_ui_static_apply(const PilotApProcMaps *maps, uint64_t base)
{
    for (uint32_t i = 0; i < CEI_UI_STATIC_COUNT; ++i) {
        const CineEiStaticPatch *p = &k_cei_ui_static[i];
        uint64_t addr = base + p->rva;
        if (pilot_ap_find_region(maps, addr, p->len) < 0) {
            snprintf(g_cei_err, sizeof(g_cei_err), "UI_UNMAPPED(i=%u,rva=0x%llx)",
                     i, (unsigned long long)p->rva);
            return 0;
        }
        if (memcmp((const void *)(uintptr_t)addr, p->before, p->len) != 0 &&
            memcmp((const void *)(uintptr_t)addr, p->after, p->len) != 0) {
            snprintf(g_cei_err, sizeof(g_cei_err), "UI_MISMATCH(i=%u,rva=0x%llx)",
                     i, (unsigned long long)p->rva);
            return 0;
        }
    }

    for (uint32_t i = 0; i < CEI_UI_STATIC_COUNT; ++i) {
        const CineEiStaticPatch *p = &k_cei_ui_static[i];
        uint64_t addr = base + p->rva;
        if (memcmp((const void *)(uintptr_t)addr, p->after, p->len) == 0)
            continue;
        int r = pilot_ap_find_region(maps, addr, p->len);
        int orig_prot = (maps->entries[r].prot & 1u ? PROT_READ : 0) |
                        (maps->entries[r].prot & 2u ? PROT_WRITE : 0) |
                        (maps->entries[r].prot & 4u ? PROT_EXEC : 0);
        if (!pilot_ap_patch_ro_bytes(addr, p->after, p->len, orig_prot)) {
            snprintf(g_cei_err, sizeof(g_cei_err), "UI_WRITE(i=%u,rva=0x%llx)",
                     i, (unsigned long long)p->rva);
            for (uint32_t j = i; j > 0u; --j) {
                const CineEiStaticPatch *rp = &k_cei_ui_static[j - 1u];
                uint64_t raddr = base + rp->rva;
                int rr = pilot_ap_find_region(maps, raddr, rp->len);
                if (rr >= 0) {
                    int rprot = (maps->entries[rr].prot & 1u ? PROT_READ : 0) |
                                (maps->entries[rr].prot & 2u ? PROT_WRITE : 0) |
                                (maps->entries[rr].prot & 4u ? PROT_EXEC : 0);
                    (void)pilot_ap_patch_ro_bytes(raddr, rp->before, rp->len, rprot);
                }
            }
            return 0;
        }
    }
    g_cei.s0_applied = 1;
    return 1;
}

static void step0_ui_static_revert(const PilotApProcMaps *maps, uint64_t base)
{
    if (!g_cei.s0_applied)
        return;
    for (uint32_t i = CEI_UI_STATIC_COUNT; i > 0u; --i) {
        const CineEiStaticPatch *p = &k_cei_ui_static[i - 1u];
        uint64_t addr = base + p->rva;
        int r = pilot_ap_find_region(maps, addr, p->len);
        if (r < 0)
            continue;
        int orig_prot = (maps->entries[r].prot & 1u ? PROT_READ : 0) |
                        (maps->entries[r].prot & 2u ? PROT_WRITE : 0) |
                        (maps->entries[r].prot & 4u ? PROT_EXEC : 0);
        (void)pilot_ap_patch_ro_bytes(addr, p->before, p->len, orig_prot);
    }
    g_cei.s0_applied = 0;
}

/* =========================================================================
 * Step 1: Decode getter (ADRP + 3x ADD + RET), patch cols3/cols4 & flags
 * ========================================================================= */
static int decode_step1_getter(const PilotApProcMaps *maps, uint64_t base, uint64_t *out_unit)
{
    uint64_t pc = base + CEI_S1_GETTER_OFF;
    if (pilot_ap_find_region(maps, pc, 20u) < 0)
        return 0;
    uint32_t w0 = (uint32_t)rd_le(pc + 0u, 4u);
    uint32_t w1 = (uint32_t)rd_le(pc + 4u, 4u);
    uint32_t w2 = (uint32_t)rd_le(pc + 8u, 4u);
    uint32_t w3 = (uint32_t)rd_le(pc + 12u, 4u);
    uint32_t w4 = (uint32_t)rd_le(pc + 16u, 4u);

    /* ADRP x0, ... ; ADD x0, x0, #... ; ADD x0, x0, #... ; ADD x0, x0, #... ; RET */
    if ((w0 & 0x9F00001Fu) != 0x90000000u)
        return 0;
    if ((w4 != 0xD65F03C0u))
        return 0;
    uint32_t adds[3] = { w1, w2, w3 };
    for (int i = 0; i < 3; ++i) {
        if ((adds[i] & 0xFF00001Fu) != 0x91000000u)
            return 0;
    }

    int64_t immhi = (int64_t)((w0 >> 5) & 0x7FFFFu);
    if (immhi & 0x40000LL)
        immhi -= 0x80000LL;
    int64_t immlo = (int64_t)((w0 >> 29) & 3u);
    int64_t page_off = ((immhi << 2) | immlo) << 12;
    uint64_t addr = (pc & ~0xFFFull) + (uint64_t)page_off;

    for (int i = 0; i < 3; ++i) {
        uint64_t imm12 = (adds[i] >> 10) & 0xFFFu;
        uint32_t sh = (adds[i] >> 22) & 1u;
        addr += sh ? (imm12 << 12) : imm12;
    }

    if (pilot_ap_find_region(maps, addr, 0x10u) < 0 || !is_rw_data(maps, addr, 0x10u))
        return 0;
    *out_unit = addr;
    return 1;
}

static int step1_apply(const PilotApProcMaps *maps, uint64_t base)
{
    uint64_t unit = 0;
    if (!decode_step1_getter(maps, base, &unit))
        return 0;

    uint64_t c3 = base + CEI_S1_COLS3_OFF;
    uint64_t c4 = base + CEI_S1_COLS4_OFF;
    int r3 = pilot_ap_find_region(maps, c3, CEI_S1_COLS_LEN);
    int r4 = pilot_ap_find_region(maps, c4, CEI_S1_COLS_LEN);
    if (r3 < 0 || r4 < 0)
        return 0;

    memcpy(g_cei.s1_cols3_orig, (const void *)(uintptr_t)c3, CEI_S1_COLS_LEN);
    memcpy(g_cei.s1_cols4_orig, (const void *)(uintptr_t)c4, CEI_S1_COLS_LEN);

    int p3 = (maps->entries[r3].prot & 1u ? PROT_READ : 0) |
             (maps->entries[r3].prot & 2u ? PROT_WRITE : 0) |
             (maps->entries[r3].prot & 4u ? PROT_EXEC : 0);
    int p4 = (maps->entries[r4].prot & 1u ? PROT_READ : 0) |
             (maps->entries[r4].prot & 2u ? PROT_WRITE : 0) |
             (maps->entries[r4].prot & 4u ? PROT_EXEC : 0);

    if (!pilot_ap_patch_ro_bytes(c3, k_cei_s1_cols_ones, CEI_S1_COLS_LEN, p3))
        return 0;
    if (!pilot_ap_patch_ro_bytes(c4, k_cei_s1_cols_ones, CEI_S1_COLS_LEN, p4)) {
        (void)pilot_ap_patch_ro_bytes(c3, g_cei.s1_cols3_orig, CEI_S1_COLS_LEN, p3);
        return 0;
    }

    g_cei.s1_persist_unit = unit;
    g_cei.s1_avail_b_orig = (uint8_t)rd_le(unit + 0x0Bull, 1u);
    g_cei.s1_avail_c_orig = (uint8_t)rd_le(unit + 0x0Cull, 1u);
    __atomic_store_n((uint8_t *)(uintptr_t)(unit + 0x0Bull), 0u, __ATOMIC_RELEASE);
    __atomic_store_n((uint8_t *)(uintptr_t)(unit + 0x0Cull), 0u, __ATOMIC_RELEASE);

    g_cei.s1_item_addr = 0;
    if (pilot_ap_find_region(maps, base + CEI_S1_ITEM_PTR_OFF, 8u) >= 0) {
        uint64_t obj = rd_le(base + CEI_S1_ITEM_PTR_OFF, 8u);
        if (obj) {
            uint64_t item_addr = obj + CEI_S1_ITEM_FIELD_OFF;
            if (is_rw_data(maps, item_addr, 1u)) {
                g_cei.s1_item_addr = item_addr;
                g_cei.s1_item_orig = (uint8_t)rd_le(item_addr, 1u);
                __atomic_store_n((uint8_t *)(uintptr_t)item_addr, 1u, __ATOMIC_RELEASE);
            }
        }
    }

    g_cei.s1_applied = 1;
    return 1;
}

static void step1_revert(const PilotApProcMaps *maps, uint64_t base)
{
    if (!g_cei.s1_applied)
        return;
    if (g_cei.s1_item_addr && is_rw_data(maps, g_cei.s1_item_addr, 1u))
        __atomic_store_n((uint8_t *)(uintptr_t)g_cei.s1_item_addr, g_cei.s1_item_orig, __ATOMIC_RELEASE);
    if (g_cei.s1_persist_unit && is_rw_data(maps, g_cei.s1_persist_unit, 0x10u)) {
        __atomic_store_n((uint8_t *)(uintptr_t)(g_cei.s1_persist_unit + 0x0Bull),
                         g_cei.s1_avail_b_orig, __ATOMIC_RELEASE);
        __atomic_store_n((uint8_t *)(uintptr_t)(g_cei.s1_persist_unit + 0x0Cull),
                         g_cei.s1_avail_c_orig, __ATOMIC_RELEASE);
    }
    uint64_t c3 = base + CEI_S1_COLS3_OFF;
    uint64_t c4 = base + CEI_S1_COLS4_OFF;
    int r3 = pilot_ap_find_region(maps, c3, CEI_S1_COLS_LEN);
    int r4 = pilot_ap_find_region(maps, c4, CEI_S1_COLS_LEN);
    if (r3 >= 0) {
        int p3 = (maps->entries[r3].prot & 1u ? PROT_READ : 0) |
                 (maps->entries[r3].prot & 2u ? PROT_WRITE : 0) |
                 (maps->entries[r3].prot & 4u ? PROT_EXEC : 0);
        (void)pilot_ap_patch_ro_bytes(c3, g_cei.s1_cols3_orig, CEI_S1_COLS_LEN, p3);
    }
    if (r4 >= 0) {
        int p4 = (maps->entries[r4].prot & 1u ? PROT_READ : 0) |
                 (maps->entries[r4].prot & 2u ? PROT_WRITE : 0) |
                 (maps->entries[r4].prot & 4u ? PROT_EXEC : 0);
        (void)pilot_ap_patch_ro_bytes(c4, g_cei.s1_cols4_orig, CEI_S1_COLS_LEN, p4);
    }
    g_cei.s1_applied = 0;
}

/* =========================================================================
 * Step 2: unordered_map support bits + 114 atomic counter/flag pairs
 * ========================================================================= */
static int umap_find(const PilotApProcMaps *maps, uint64_t root, uint32_t key, uint64_t *answer)
{
    *answer = 0;
    if (pilot_ap_find_region(maps, root, 16u) < 0)
        return 0;
    uint64_t table = rd_le(root, 8u);
    uint64_t n = rd_le(root + 8ull, 8u);
    if (!n || n > 65536ull || !table)
        return 0;
    uint64_t bucket = (uint64_t)key % n;
    if (table > UINT64_MAX - bucket * 8ull)
        return 0;
    uint64_t at = table + bucket * 8ull;
    if (pilot_ap_find_region(maps, at, 8u) < 0)
        return 0;
    uint64_t pred = rd_le(at, 8u);
    if (!pred)
        return 1;
    if (pilot_ap_find_region(maps, pred, 8u) < 0)
        return 0;
    uint64_t node = rd_le(pred, 8u);
    for (uint32_t step = 0; step < 32u && node; ++step) {
        if (pilot_ap_find_region(maps, node, 16u) < 0)
            return 0;
        uint32_t actual = (uint32_t)rd_le(node + 8ull, 4u);
        if ((uint64_t)actual % n != bucket)
            return 1;
        if (actual == key) {
            *answer = node;
            return 1;
        }
        node = rd_le(node, 8u);
    }
    return node == 0u;
}

static int step2_find_sites(const PilotApProcMaps *maps, uint64_t base, uint64_t out_sites[CEI_S2_SUPPORT_COUNT])
{
    uint64_t node = 0;
    static const uint64_t k_override_roots[4] = {
        0x138BD8C0ull, 0x138BD8F8ull, 0x138BD930ull, 0x138BD968ull
    };
    for (uint32_t i = 0; i < 5u; ++i) {
        if (!umap_find(maps, base + 0x138BD888ull, 0x506u + i, &node) ||
            !node || pilot_ap_find_region(maps, node + 12ull, 1u) < 0) {
            return 0;
        }
        out_sites[i] = node + 12ull;
        for (uint32_t k = 0; k < 4u; ++k) {
            if (!umap_find(maps, base + k_override_roots[k], 0x506u + i, &node) || node != 0u)
                return 0;
        }
    }
    if (!umap_find(maps, base + 0x138BD930ull, 0x467u, &node) ||
        !node || pilot_ap_find_region(maps, node, 72u) < 0) {
        return 0;
    }
    uint64_t inner = node + 16ull;
    for (uint32_t i = 0; i < 2u; ++i) {
        if (!umap_find(maps, inner, i, &node) || !node || rd_le(node + 12ull, 1u) != 1u)
            return 0;
    }
    for (uint32_t i = 0; i < 2u; ++i) {
        if (!umap_find(maps, inner, 2u + i, &node) ||
            !node || pilot_ap_find_region(maps, node + 12ull, 1u) < 0) {
            return 0;
        }
        out_sites[5u + i] = node + 12ull;
    }
    for (uint32_t i = 0; i < CEI_S2_SUPPORT_COUNT; ++i) {
        if (rd_le(out_sites[i], 1u) > 1u)
            return 0;
        for (uint32_t j = 0; j < i; ++j) {
            if (out_sites[j] == out_sites[i])
                return 0;
        }
    }
    return 1;
}

static int step2_group_guards(const PilotApProcMaps *maps, uint64_t base)
{
    uint64_t node = 0;
    for (uint32_t i = 0; i < CEI_S2_GROUP_COUNT; ++i) {
        const CineEiGroup *g = &k_cei_s2_groups[i];
        if (!umap_find(maps, base + 0x138BD850ull, g->pid, &node) || !node ||
            pilot_ap_find_region(maps, node, 24u) < 0 ||
            rd_le(node + 16ull, 8u) != base + g->descriptor) {
            return 0;
        }
        if (pilot_ap_find_region(maps, base + g->descriptor, 16u + 8u * g->size) < 0 ||
            rd_le(base + g->descriptor + 8ull, 4u) != g->size ||
            rd_le(base + g->descriptor, 8u) != base + g->parent) {
            return 0;
        }
    }
    for (uint32_t i = 0; i < CEI_S2_PAIR_COUNT; ++i) {
        const CineEiPair *p = &k_cei_s2_pairs[i];
        if (pilot_ap_find_region(maps, base + p->flag_slot, 8u) < 0 ||
            rd_le(base + p->flag_slot, 8u) != base + p->flag) {
            return 0;
        }
        if (!is_rw_data(maps, base + p->counter, 4u) ||
            !is_rw_data(maps, base + p->flag, 1u)) {
            return 0;
        }
    }
    return 1;
}

static int s2_is_log_value_pair(uint32_t i)
{
    return k_cei_s2_pairs[i].pid == 0x467u &&
           (k_cei_s2_pairs[i].node == 0x25F1u || k_cei_s2_pairs[i].node == 0x25F2u);
}

static uint8_t s2_desired_flag(uint32_t i, uint32_t count_val, int restore_baseline)
{
    if (restore_baseline && s2_is_log_value_pair(i) &&
        g_cei.s2_saved_flags[i] == 0u && g_cei.s2_saved_counts[i] == 1u && count_val == 1u) {
        return 0u;
    }
    return (uint8_t)(count_val != 0u);
}

static int s2_derive_flag(uint64_t base, uint32_t i, int restore_baseline)
{
    volatile uint32_t *cp = (volatile uint32_t *)(uintptr_t)(base + k_cei_s2_pairs[i].counter);
    volatile uint8_t  *fp = (volatile uint8_t  *)(uintptr_t)(base + k_cei_s2_pairs[i].flag);
    for (uint32_t n = 0; n < 4u; ++n) {
        uint32_t v = __atomic_load_n(cp, __ATOMIC_ACQUIRE);
        if (v > 4096u)
            return 0;
        __atomic_store_n(fp, s2_desired_flag(i, v, restore_baseline), __ATOMIC_RELEASE);
        if (__atomic_load_n(cp, __ATOMIC_ACQUIRE) == v)
            return 1;
    }
    return 0;
}

static int s2_support_all_eq(const uint64_t sites[CEI_S2_SUPPORT_COUNT], uint8_t val)
{
    for (uint32_t i = 0; i < CEI_S2_SUPPORT_COUNT; ++i) {
        if (rd_le(sites[i], 1u) != val)
            return 0;
    }
    return 1;
}

static void s2_reverse_partial(uint64_t base, uint32_t changed, int applying)
{
    for (uint32_t idx = changed; idx > 0u; --idx) {
        uint32_t j = idx - 1u;
        volatile uint32_t *cp = (volatile uint32_t *)(uintptr_t)(base + k_cei_s2_pairs[j].counter);
        for (uint32_t k = 0; k < 8u; ++k) {
            uint32_t old = __atomic_load_n(cp, __ATOMIC_ACQUIRE);
            if (old > 4095u || (!applying && old == 0u))
                break;
            uint32_t next = applying ? (old + 1u) : (old - 1u);
            if (__atomic_compare_exchange_n(cp, &old, next, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
                break;
        }
        (void)s2_derive_flag(base, j, applying);
    }
    for (uint32_t i = 0; i < CEI_S2_SUPPORT_COUNT; ++i) {
        __atomic_store_n((uint8_t *)(uintptr_t)g_cei.s2_support_sites[i],
                         (uint8_t)(!applying), __ATOMIC_RELEASE);
    }
}

static int step2_apply(const PilotApProcMaps *maps, uint64_t base)
{
    if (!check_guards_skip_sites(maps, base, k_cei_s2_guards, ARRAY_LEN(k_cei_s2_guards),
                                 k_cei_s5_sites, 1u)) {
        return 0;
    }
    uint64_t sites[CEI_S2_SUPPORT_COUNT];
    if (!step2_find_sites(maps, base, sites) || !step2_group_guards(maps, base))
        return 0;
    for (uint32_t i = 0; i < CEI_S2_SUPPORT_COUNT; ++i) {
        if (!is_rw_data(maps, sites[i], 1u))
            return 0;
    }
    if (!s2_support_all_eq(sites, 0u))
        return 0;

    for (uint32_t i = 0; i < CEI_S2_PAIR_COUNT; ++i) {
        uint32_t v = (uint32_t)rd_le(base + k_cei_s2_pairs[i].counter, 4u);
        uint32_t f = (uint32_t)rd_le(base + k_cei_s2_pairs[i].flag, 1u);
        uint32_t log_slot = (k_cei_s2_pairs[i].node == 0x25F1u) ? 5u : 6u;
        int visible_log = s2_is_log_value_pair(i) && v == 1u && f == 0u &&
                          rd_le(sites[log_slot], 1u) == 0u;
        if (v == 0u || v > 4095u || f > 1u || (!visible_log && f != (uint32_t)(v != 0u)))
            return 0;
        g_cei.s2_saved_counts[i] = v;
        g_cei.s2_saved_flags[i] = (uint8_t)f;
    }
    memcpy(g_cei.s2_support_sites, sites, sizeof(sites));

    uint32_t changed = 0;
    for (uint32_t i = 0; i < CEI_S2_PAIR_COUNT; ++i) {
        volatile uint32_t *cp = (volatile uint32_t *)(uintptr_t)(base + k_cei_s2_pairs[i].counter);
        uint32_t expected = g_cei.s2_saved_counts[i];
        uint32_t next = expected - 1u;
        if (!__atomic_compare_exchange_n(cp, &expected, next, 0,
                                         __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            s2_reverse_partial(base, changed, 1);
            return 0;
        }
        changed++;
        if (!s2_derive_flag(base, i, 0)) {
            s2_reverse_partial(base, changed, 1);
            return 0;
        }
    }
    for (uint32_t i = 0; i < CEI_S2_SUPPORT_COUNT; ++i) {
        __atomic_store_n((uint8_t *)(uintptr_t)g_cei.s2_support_sites[i], 1u, __ATOMIC_RELEASE);
    }

    g_cei.s2_applied = 1;
    return 1;
}

static void step2_revert(const PilotApProcMaps *maps, uint64_t base)
{
    if (!g_cei.s2_applied)
        return;
    for (uint32_t i = 0; i < CEI_S2_SUPPORT_COUNT; ++i) {
        if (is_rw_data(maps, g_cei.s2_support_sites[i], 1u))
            __atomic_store_n((uint8_t *)(uintptr_t)g_cei.s2_support_sites[i], 0u, __ATOMIC_RELEASE);
    }
    for (uint32_t i = 0; i < CEI_S2_PAIR_COUNT; ++i) {
        uint64_t caddr = base + k_cei_s2_pairs[i].counter;
        if (!is_rw_data(maps, caddr, 4u))
            continue;
        volatile uint32_t *cp = (volatile uint32_t *)(uintptr_t)caddr;
        for (uint32_t k = 0; k < 8u; ++k) {
            uint32_t old = __atomic_load_n(cp, __ATOMIC_ACQUIRE);
            if (old >= 4095u)
                break;
            if (__atomic_compare_exchange_n(cp, &old, old + 1u, 0,
                                            __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                break;
            }
        }
        (void)s2_derive_flag(base, i, 1);
    }
    g_cei.s2_applied = 0;
}

/* =========================================================================
 * Step 3: HIGH anchor pair (0x8D915E8/0x8D915EC: 26 -> 19)
 * ========================================================================= */
static int step3_apply(const PilotApProcMaps *maps, uint64_t base)
{
    uint64_t a = base + 0x8D915E8ull;
    if (!is_rw_data(maps, a, 8u))
        return 0;
    uint32_t va = (uint32_t)rd_le(a, 4u);
    uint32_t vb = (uint32_t)rd_le(a + 4ull, 4u);
    if (va != vb || (va != 26u && va != 19u))
        return 0;
    g_cei.s3_anchor_a_orig = va;
    g_cei.s3_anchor_b_orig = vb;
    __atomic_store_n((uint32_t *)(uintptr_t)a, 19u, __ATOMIC_SEQ_CST);
    __atomic_store_n((uint32_t *)(uintptr_t)(a + 4ull), 19u, __ATOMIC_SEQ_CST);
    g_cei.s3_applied = 1;
    return 1;
}

static void step3_revert(const PilotApProcMaps *maps, uint64_t base)
{
    if (!g_cei.s3_applied)
        return;
    uint64_t a = base + 0x8D915E8ull;
    if (is_rw_data(maps, a, 8u)) {
        __atomic_store_n((uint32_t *)(uintptr_t)a, g_cei.s3_anchor_a_orig, __ATOMIC_SEQ_CST);
        __atomic_store_n((uint32_t *)(uintptr_t)(a + 4ull), g_cei.s3_anchor_b_orig, __ATOMIC_SEQ_CST);
    }
    g_cei.s3_applied = 0;
}

/* =========================================================================
 * Step 4: Title-reader Base ISO fix (4 single-instruction sites)
 * ========================================================================= */
static int step4_apply(const PilotApProcMaps *maps, uint64_t base)
{
    if (!check_guards_skip_sites(maps, base, k_cei_s4_guards, ARRAY_LEN(k_cei_s4_guards),
                                 k_cei_s4_sites, CEI_S4_SITE_COUNT)) {
        return 0;
    }
    for (uint32_t i = 0; i < CEI_S4_SITE_COUNT; ++i) {
        if (!pilot_ap_patch_code_u32(base + k_cei_s4_sites[i].offset,
                                  k_cei_s4_sites[i].original,
                                  k_cei_s4_sites[i].desired)) {
            for (uint32_t j = i; j > 0u; --j) {
                (void)pilot_ap_patch_code_u32(base + k_cei_s4_sites[j - 1u].offset,
                                           k_cei_s4_sites[j - 1u].desired,
                                           k_cei_s4_sites[j - 1u].original);
            }
            return 0;
        }
    }
    g_cei.s4_applied = 1;
    return 1;
}

static void step4_revert(uint64_t base)
{
    if (!g_cei.s4_applied)
        return;
    for (uint32_t i = CEI_S4_SITE_COUNT; i > 0u; --i) {
        (void)pilot_ap_patch_code_u32(base + k_cei_s4_sites[i - 1u].offset,
                                   k_cei_s4_sites[i - 1u].desired,
                                   k_cei_s4_sites[i - 1u].original);
    }
    g_cei.s4_applied = 0;
}

/* =========================================================================
 * Step 5: Consistency fix (5 sites + 176B near RX island)
 * ========================================================================= */
static int s5_validate_island(uint64_t addr, void *ctx)
{
    uint64_t base = *(const uint64_t *)ctx;
    uint32_t w0 = 0, w1 = 0;
    return pilot_ap_encode_branch(base + k_cei_s5_sites[0].offset,
                               addr + CEI_S5_ISLAND_ELIGIBILITY, 0, &w0) &&
           pilot_ap_encode_branch(base + k_cei_s5_sites[1].offset,
                               addr + CEI_S5_ISLAND_SETTER, 0, &w1);
}

static uint32_t s5_site_desired(uint64_t base, uint64_t island, uint32_t idx)
{
    uint32_t w = k_cei_s5_sites[idx].desired;
    if (idx == 0u)
        (void)pilot_ap_encode_branch(base + k_cei_s5_sites[0].offset,
                                  island + CEI_S5_ISLAND_ELIGIBILITY, 0, &w);
    else if (idx == 1u)
        (void)pilot_ap_encode_branch(base + k_cei_s5_sites[1].offset,
                                  island + CEI_S5_ISLAND_SETTER, 0, &w);
    return w;
}

static uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Unconditionally sanitize stock compiled-default RAM values (base=2 INVALID,
 * quick/high=25 out-of-range, lat=255) so entering Cine EI from Off/Flexible
 * never inherits an invalid Base ISO or out-of-range EI (which causes black LV). */
static void s5_normalize_ram_state(const PilotApProcMaps *maps, uint64_t base)
{
    if (!is_rw_data(maps, base + 0x8D36D58ull, 8u) ||
        !is_rw_data(maps, base + 0x8D37994ull, 8u) ||
        !is_rw_data(maps, base + 0x8D379A4ull, 8u) ||
        !is_rw_data(maps, base + 0x8D379CCull, 8u) ||
        !is_rw_data(maps, base + 0x8D379F4ull, 8u) ||
        !is_rw_data(maps, base + 0x8D37A1Cull, 8u)) {
        return;
    }

    uint32_t log_v = (uint32_t)rd_le(base + 0x8D36D58ull, 4u);

    /* 1. Sanitize Base ISO: stock boots with 2 (INVALID) -> normalize to 0 (LOW). */
    uint32_t base_v = (uint32_t)rd_le(base + 0x8D37994ull, 4u);
    if (base_v > 1u || rd_le(base + 0x8D37998ull, 4u) != base_v) {
        base_v = 0u;
        __atomic_store_n((uint32_t *)(uintptr_t)(base + 0x8D37994ull), base_v, __ATOMIC_SEQ_CST);
        __atomic_store_n((uint32_t *)(uintptr_t)(base + 0x8D37998ull), base_v, __ATOMIC_SEQ_CST);
        for (uint32_t k = 4u; k <= 12u; k += 4u) {
            uint64_t eaddr = base + 0x8D0E448ull + 0x2BBull * 24ull + k;
            if (is_rw_data(maps, eaddr, 4u))
                __atomic_store_n((uint32_t *)(uintptr_t)eaddr, 0x2609u + base_v, __ATOMIC_SEQ_CST);
        }
    }

    /* 2. Sanitize Quick threshold into [6..14] (default 10 ~ 1600). */
    uint32_t t = (uint32_t)rd_le(base + 0x8D379A4ull, 4u);
    if (t < 6u || t > 14u || rd_le(base + 0x8D379A8ull, 4u) != t) {
        t = clamp_u32(t, 6u, 14u);
        if (t < 6u || t > 14u)
            t = 10u;
        __atomic_store_n((uint32_t *)(uintptr_t)(base + 0x8D379A4ull), t, __ATOMIC_SEQ_CST);
        __atomic_store_n((uint32_t *)(uintptr_t)(base + 0x8D379A8ull), t, __ATOMIC_SEQ_CST);
        for (uint32_t k = 4u; k <= 12u; k += 4u) {
            uint64_t eaddr = base + 0x8D0E448ull + 0x466ull * 24ull + k;
            if (is_rw_data(maps, eaddr, 4u))
                __atomic_store_n((uint32_t *)(uintptr_t)eaddr, 0x31C2u + t, __ATOMIC_SEQ_CST);
        }
    }

    /* 3. Clamp Quick [1..18], Low [1..13], High [6..18] and sync engine caches. */
    uint32_t vals[3] = {
        clamp_u32((uint32_t)rd_le(base + 0x8D379CCull, 4u), 1u, 18u),
        clamp_u32((uint32_t)rd_le(base + 0x8D379F4ull, 4u), 1u, 13u),
        clamp_u32((uint32_t)rd_le(base + 0x8D37A1Cull, 4u), 6u, 18u),
    };
    static const uint64_t cells[3] = { 0x8D379CCull, 0x8D379F4ull, 0x8D37A1Cull };
    static const uint32_t ids[3]   = { 0x463u, 0x464u, 0x465u };
    static const uint32_t nodes[3] = { 0x3171u, 0x318Cu, 0x31A7u };

    for (uint32_t i = 0; i < 3u; ++i) {
        __atomic_store_n((uint32_t *)(uintptr_t)(base + cells[i]), vals[i], __ATOMIC_SEQ_CST);
        __atomic_store_n((uint32_t *)(uintptr_t)(base + cells[i] + 4ull), vals[i], __ATOMIC_SEQ_CST);
        for (uint32_t k = 4u; k <= 12u; k += 4u) {
            uint64_t eaddr = base + 0x8D0E448ull + (uint64_t)ids[i] * 24ull + k;
            if (is_rw_data(maps, eaddr, 4u))
                __atomic_store_n((uint32_t *)(uintptr_t)eaddr, nodes[i] + vals[i], __ATOMIC_SEQ_CST);
        }
    }

    /* 4. Recompute derived latitudes, active global EI, and base sensitivity bank. */
    uint32_t qlat = (log_v == 2u)
        ? (vals[0] < t ? vals[0] - 1u : vals[0] - 6u)
        : (base_v == 1u ? vals[2] - 6u : vals[1] - 1u);
    uint32_t active = (log_v == 2u) ? vals[0] : (base_v == 1u ? vals[2] : vals[1]);
    uint32_t bank = (log_v == 2u) ? ((vals[0] >= t) ? 2u : 1u) : ((base_v == 1u) ? 2u : 1u);

    static const uint64_t pair_offs[5] = {
        0x8D91754ull, 0x8D91770ull, 0x8D9178Cull, 0x8D915C0ull, 0x8D91620ull
    };
    uint32_t pair_vals[5] = { qlat, vals[1] - 1u, vals[2] - 6u, active + 7u, bank };
    for (uint32_t i = 0; i < 5u; ++i) {
        if (is_rw_data(maps, base + pair_offs[i], 8u)) {
            __atomic_store_n((uint32_t *)(uintptr_t)(base + pair_offs[i]), pair_vals[i], __ATOMIC_SEQ_CST);
            __atomic_store_n((uint32_t *)(uintptr_t)(base + pair_offs[i] + 4ull), pair_vals[i], __ATOMIC_SEQ_CST);
        }
    }
}

static int s5_build_island(uint64_t base, uint8_t out[CEI_S5_ISLAND_SIZE])
{
    memcpy(out, k_cei_s5_island_blob, CEI_S5_ISLAND_SIZE);
    put_u64_le(out + CEI_S5_ISLAND_COUNTER_LIT, base + 0x8CF60C0ull);
    put_u64_le(out + CEI_S5_ISLAND_ANCHOR_LIT,  base + 0x8D915E8ull);
    return 1;
}

static int step5_apply(const PilotApProcMaps *maps, uint64_t base)
{
    if (!check_guards_skip_sites(maps, base, k_cei_s5_guards, ARRAY_LEN(k_cei_s5_guards),
                                 k_cei_s5_sites, CEI_S5_SITE_COUNT)) {
        return 0;
    }

    if (!g_cei.s5_island) {
        uint64_t first = (base + 0x2EF2624ull > (1ULL << 27))
            ? ((base + 0x2EF2624ull - (1ULL << 27) + PILOT_AP_PAGE_SIZE - 1ULL) & ~(PILOT_AP_PAGE_SIZE - 1ULL))
            : PILOT_AP_PAGE_SIZE;
        uint64_t last = (base + 0x2CA6838ull + (1ULL << 27) - PILOT_AP_PAGE_SIZE) & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        uint64_t isl = 0;
        PilotApAllocDiag diag;
        if (!pilot_ap_alloc_near_page(maps, first, last, s5_validate_island, &base, &isl, &diag)) {
            snprintf(g_cei_err, sizeof(g_cei_err),
                     "ALLOC(m=%u,g=%u,t=%u,h=0x%llx,r=0x%llx,e=%d)",
                     maps->count, diag.gaps_seen, diag.tries,
                     (unsigned long long)diag.last_hint,
                     (unsigned long long)diag.last_ret, diag.last_errno);
            return 0;
        }

        uint8_t blob[CEI_S5_ISLAND_SIZE];
        (void)s5_build_island(base, blob);
        memcpy((void *)(uintptr_t)isl, blob, CEI_S5_ISLAND_SIZE);
        pilot_ap_flush_icache(isl, CEI_S5_ISLAND_SIZE);
        if (mprotect((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE,
                     PROT_READ | PROT_EXEC) != 0) {
            snprintf(g_cei_err, sizeof(g_cei_err), "MPROT_RX(e=%d)", errno);
            (void)munmap((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE);
            return 0;
        }
        g_cei.s5_island = isl;
    }

    s5_normalize_ram_state(maps, base);

    static const uint32_t k_order[CEI_S5_SITE_COUNT] = { 1u, 2u, 3u, 4u, 0u };
    for (uint32_t k = 0; k < CEI_S5_SITE_COUNT; ++k) {
        uint32_t idx = k_order[k];
        uint32_t want = s5_site_desired(base, g_cei.s5_island, idx);
        if (!want || !pilot_ap_patch_code_u32(base + k_cei_s5_sites[idx].offset,
                                           k_cei_s5_sites[idx].original, want)) {
            uint32_t got = (uint32_t)rd_le(base + k_cei_s5_sites[idx].offset, 4u);
            snprintf(g_cei_err, sizeof(g_cei_err), "PATCH(idx=%u,got=0x%08x,exp=0x%08x)",
                     idx, got, k_cei_s5_sites[idx].original);
            for (uint32_t j = k; j > 0u; --j) {
                uint32_t ridx = k_order[j - 1u];
                uint32_t rwant = s5_site_desired(base, g_cei.s5_island, ridx);
                (void)pilot_ap_patch_code_u32(base + k_cei_s5_sites[ridx].offset,
                                           rwant, k_cei_s5_sites[ridx].original);
            }
            return 0;
        }
    }
    g_cei.s5_applied = 1;
    return 1;
}

static void step5_revert(uint64_t base)
{
    if (!g_cei.s5_applied)
        return;
    static const uint32_t k_rev[CEI_S5_SITE_COUNT] = { 0u, 4u, 3u, 2u, 1u };
    for (uint32_t k = 0; k < CEI_S5_SITE_COUNT; ++k) {
        uint32_t idx = k_rev[k];
        uint32_t want = s5_site_desired(base, g_cei.s5_island, idx);
        (void)pilot_ap_patch_code_u32(base + k_cei_s5_sites[idx].offset,
                                   want, k_cei_s5_sites[idx].original);
    }
    g_cei.s5_applied = 0;
}

/* =========================================================================
 * Step 6: Common ISO single BL replacement
 * ========================================================================= */
static int step6_apply(const PilotApProcMaps *maps, uint64_t base)
{
    const CineEiSite32 s6 = { CEI_S6_SITE_OFF, CEI_S6_ORIGINAL, CEI_S6_PATCHED };
    if (!check_guards_skip_sites(maps, base, k_cei_s6_guards, ARRAY_LEN(k_cei_s6_guards),
                                 &s6, 1u)) {
        return 0;
    }
    if (!pilot_ap_patch_code_u32(base + CEI_S6_SITE_OFF, CEI_S6_ORIGINAL, CEI_S6_PATCHED))
        return 0;
    g_cei.s6_applied = 1;
    return 1;
}

static void step6_revert(uint64_t base)
{
    if (!g_cei.s6_applied)
        return;
    (void)pilot_ap_patch_code_u32(base + CEI_S6_SITE_OFF, CEI_S6_PATCHED, CEI_S6_ORIGINAL);
    g_cei.s6_applied = 0;
}

/* =========================================================================
 * Step 7: LV FooterTouch EI route (3 sites + 80B near RX island)
 * ========================================================================= */
static int s7_validate_island(uint64_t addr, void *ctx)
{
    uint64_t base = *(const uint64_t *)ctx;
    uint32_t w = 0;
    return pilot_ap_encode_branch(base + k_cei_s7_sites[0].offset, addr + CEI_S7_ISLAND_ROUTE, 1, &w) &&
           pilot_ap_encode_branch(base + k_cei_s7_sites[1].offset, addr + CEI_S7_ISLAND_WHITE, 0, &w) &&
           pilot_ap_encode_branch(base + k_cei_s7_sites[2].offset, addr + CEI_S7_ISLAND_FOCUS, 0, &w) &&
           pilot_ap_encode_branch(addr + 0x10ull, base + 0x22D85C8ull, 1, &w) &&
           pilot_ap_encode_branch(addr + 0x18ull, base + 0x19DB8C0ull, 0, &w) &&
           pilot_ap_encode_branch(addr + 0x2Cull, base + 0x19DBBD4ull, 0, &w) &&
           pilot_ap_encode_branch(addr + 0x34ull, base + 0x19DB9D8ull, 0, &w) &&
           pilot_ap_encode_branch(addr + 0x44ull, base + 0x292CAE8ull, 0, &w) &&
           pilot_ap_encode_branch(addr + 0x4Cull, base + 0x292CAA8ull, 0, &w);
}

static int s7_build_island(uint64_t base, uint64_t island, uint8_t out[CEI_S7_ISLAND_SIZE])
{
    for (uint32_t i = 0; i < 20u; ++i)
        put_u32_le(out + i * 4u, k_cei_s7_island_template[i]);

    uint32_t w = 0;
    if (!pilot_ap_encode_branch(island + 0x10ull, base + 0x22D85C8ull, 1, &w)) return 0;
    put_u32_le(out + 0x10u, w);
    if (!pilot_ap_encode_branch(island + 0x18ull, base + 0x19DB8C0ull, 0, &w)) return 0;
    put_u32_le(out + 0x18u, w);
    if (!pilot_ap_encode_branch(island + 0x2Cull, base + 0x19DBBD4ull, 0, &w)) return 0;
    put_u32_le(out + 0x2Cu, w);
    if (!pilot_ap_encode_branch(island + 0x34ull, base + 0x19DB9D8ull, 0, &w)) return 0;
    put_u32_le(out + 0x34u, w);
    if (!pilot_ap_encode_branch(island + 0x44ull, base + 0x292CAE8ull, 0, &w)) return 0;
    put_u32_le(out + 0x44u, w);
    if (!pilot_ap_encode_branch(island + 0x4Cull, base + 0x292CAA8ull, 0, &w)) return 0;
    put_u32_le(out + 0x4Cu, w);
    return 1;
}

static uint32_t s7_site_desired(uint64_t base, uint64_t island, uint32_t idx)
{
    uint32_t w = 0;
    if (idx == 0u)
        (void)pilot_ap_encode_branch(base + k_cei_s7_sites[0].offset, island + CEI_S7_ISLAND_ROUTE, 1, &w);
    else if (idx == 1u)
        (void)pilot_ap_encode_branch(base + k_cei_s7_sites[1].offset, island + CEI_S7_ISLAND_WHITE, 0, &w);
    else if (idx == 2u)
        (void)pilot_ap_encode_branch(base + k_cei_s7_sites[2].offset, island + CEI_S7_ISLAND_FOCUS, 0, &w);
    return w;
}

static int step7_apply(const PilotApProcMaps *maps, uint64_t base)
{
    if (!check_guards_skip_sites(maps, base, k_cei_s7_guards, ARRAY_LEN(k_cei_s7_guards),
                                 k_cei_s7_sites, CEI_S7_SITE_COUNT)) {
        return 0;
    }

    if (!g_cei.s7_island) {
        if (base < CEI_S7_RANGE_LOW) {
            snprintf(g_cei_err, sizeof(g_cei_err), "BASE_TOO_LOW");
            return 0;
        }
        uint64_t first = (base - CEI_S7_RANGE_LOW) & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        uint64_t last  = (base + CEI_S7_RANGE_HIGH) & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        uint64_t isl = 0;
        PilotApAllocDiag diag;
        if (!pilot_ap_alloc_near_page(maps, first, last, s7_validate_island, &base, &isl, &diag)) {
            snprintf(g_cei_err, sizeof(g_cei_err),
                     "ALLOC(m=%u,g=%u,t=%u,h=0x%llx,r=0x%llx,e=%d)",
                     maps->count, diag.gaps_seen, diag.tries,
                     (unsigned long long)diag.last_hint,
                     (unsigned long long)diag.last_ret, diag.last_errno);
            return 0;
        }

        uint8_t blob[CEI_S7_ISLAND_SIZE];
        if (!s7_build_island(base, isl, blob)) {
            snprintf(g_cei_err, sizeof(g_cei_err), "BUILD_ISLAND");
            (void)munmap((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE);
            return 0;
        }
        memcpy((void *)(uintptr_t)isl, blob, CEI_S7_ISLAND_SIZE);
        pilot_ap_flush_icache(isl, CEI_S7_ISLAND_SIZE);
        if (mprotect((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE,
                     PROT_READ | PROT_EXEC) != 0) {
            snprintf(g_cei_err, sizeof(g_cei_err), "MPROT_RX(e=%d)", errno);
            (void)munmap((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE);
            return 0;
        }
        g_cei.s7_island = isl;
    }

    for (uint32_t i = 0; i < CEI_S7_SITE_COUNT; ++i) {
        uint32_t want = s7_site_desired(base, g_cei.s7_island, i);
        if (!want || !pilot_ap_patch_code_u32(base + k_cei_s7_sites[i].offset,
                                           k_cei_s7_sites[i].original, want)) {
            for (uint32_t j = i; j > 0u; --j) {
                uint32_t rwant = s7_site_desired(base, g_cei.s7_island, j - 1u);
                (void)pilot_ap_patch_code_u32(base + k_cei_s7_sites[j - 1u].offset,
                                           rwant, k_cei_s7_sites[j - 1u].original);
            }
            return 0;
        }
    }
    g_cei.s7_applied = 1;
    return 1;
}

static void step7_revert(uint64_t base)
{
    if (!g_cei.s7_applied)
        return;
    for (uint32_t i = CEI_S7_SITE_COUNT; i > 0u; --i) {
        uint32_t want = s7_site_desired(base, g_cei.s7_island, i - 1u);
        (void)pilot_ap_patch_code_u32(base + k_cei_s7_sites[i - 1u].offset,
                                   want, k_cei_s7_sites[i - 1u].original);
    }
    g_cei.s7_applied = 0;
}

/* =========================================================================
 * Step 8: Base Request ISO coupling (2 sites + 560B near RX island + stats)
 * ========================================================================= */
static int s8_validate_island(uint64_t addr, void *ctx)
{
    uint64_t base = *(const uint64_t *)ctx;
    uint32_t w = 0;
    for (uint32_t i = 0; i < CEI_S8_SITE_COUNT; ++i) {
        if (!pilot_ap_encode_branch(base + k_cei_s8_sites[i].offset,
                                 addr + k_cei_s8_entries[i], 0, &w)) {
            return 0;
        }
        if (!pilot_ap_encode_branch(addr + k_cei_s8_exits[i],
                                 base + k_cei_s8_sites[i].offset + 4ull, 0, &w)) {
            return 0;
        }
    }
    return 1;
}

static int s8_allocation_window(uint64_t base, uint64_t *first, uint64_t *last)
{
    int64_t lower = 0;
    int64_t upper = 0x7FFFFFFFFFFFF000LL;
    for (uint32_t i = 0; i < CEI_S8_SITE_COUNT; ++i) {
        int64_t pc = (int64_t)(base + k_cei_s8_sites[i].offset);
        int64_t entry = (int64_t)k_cei_s8_entries[i];
        int64_t exit_off = (int64_t)k_cei_s8_exits[i];
        int64_t a = pc - (1LL << 27) - entry;
        int64_t b = pc + (1LL << 27) - 4LL - entry;
        int64_t c = pc + 4LL - exit_off - ((1LL << 27) - 4LL);
        int64_t d = pc + 4LL - exit_off + (1LL << 27);
        if (a > lower) lower = a;
        if (c > lower) lower = c;
        if (b < upper) upper = b;
        if (d < upper) upper = d;
    }
    if (lower < (int64_t)PILOT_AP_PAGE_SIZE)
        lower = (int64_t)PILOT_AP_PAGE_SIZE;
    *first = ((uint64_t)lower + PILOT_AP_PAGE_SIZE - 1ULL) & ~(PILOT_AP_PAGE_SIZE - 1ULL);
    *last  = ((uint64_t)upper) & ~(PILOT_AP_PAGE_SIZE - 1ULL);
    return *first <= *last && *last <= UINT64_MAX - PILOT_AP_PAGE_SIZE;
}

static int s8_build_island(uint64_t base, uint64_t island, uint64_t stats,
                           uint8_t out[CEI_S8_ISLAND_SIZE])
{
    memcpy(out, k_cei_s8_island_template, CEI_S8_ISLAND_SIZE);
    for (uint32_t i = 0; i < CEI_S8_SITE_COUNT; ++i) {
        uint32_t w = 0;
        if (!pilot_ap_encode_branch(island + k_cei_s8_exits[i],
                                 base + k_cei_s8_sites[i].offset + 4ull, 0, &w)) {
            return 0;
        }
        put_u32_le(out + k_cei_s8_exits[i], w);
    }
    put_u64_le(out + CEI_S8_STATS_PRIMARY_LIT, stats + 16ull);
    put_u64_le(out + CEI_S8_STATS_MANUAL_LIT,  stats + 80ull);
    return 1;
}

static uint32_t s8_site_desired(uint64_t base, uint64_t island, uint32_t idx)
{
    uint32_t w = 0;
    (void)pilot_ap_encode_branch(base + k_cei_s8_sites[idx].offset,
                              island + k_cei_s8_entries[idx], 0, &w);
    return w;
}

static int step8_apply(const PilotApProcMaps *maps, uint64_t base)
{
    if (!check_guards_skip_sites(maps, base, k_cei_s8_guards, ARRAY_LEN(k_cei_s8_guards),
                                 k_cei_s8_sites, CEI_S8_SITE_COUNT)) {
        return 0;
    }

    if (!g_cei.s8_island || !g_cei.s8_stats) {
        uint64_t first = 0, last = 0;
        if (!s8_allocation_window(base, &first, &last)) {
            snprintf(g_cei_err, sizeof(g_cei_err), "BAD_WINDOW");
            return 0;
        }
        uint64_t isl = 0;
        PilotApAllocDiag diag;
        if (!pilot_ap_alloc_near_page(maps, first, last, s8_validate_island, &base, &isl, &diag)) {
            snprintf(g_cei_err, sizeof(g_cei_err),
                     "ALLOC(m=%u,g=%u,t=%u,h=0x%llx,r=0x%llx,e=%d)",
                     maps->count, diag.gaps_seen, diag.tries,
                     (unsigned long long)diag.last_hint,
                     (unsigned long long)diag.last_ret, diag.last_errno);
            return 0;
        }

        void *sp = mmap(NULL, (size_t)PILOT_AP_PAGE_SIZE, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (sp == MAP_FAILED) {
            snprintf(g_cei_err, sizeof(g_cei_err), "ALLOC_STATS(e=%d)", errno);
            (void)munmap((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE);
            return 0;
        }
        uint64_t stats = (uint64_t)(uintptr_t)sp;
        memset(sp, 0, (size_t)PILOT_AP_PAGE_SIZE);

        uint8_t blob[CEI_S8_ISLAND_SIZE];
        if (!s8_build_island(base, isl, stats, blob)) {
            snprintf(g_cei_err, sizeof(g_cei_err), "BUILD_ISLAND");
            (void)munmap(sp, (size_t)PILOT_AP_PAGE_SIZE);
            (void)munmap((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE);
            return 0;
        }
        memcpy((void *)(uintptr_t)isl, blob, CEI_S8_ISLAND_SIZE);
        pilot_ap_flush_icache(isl, CEI_S8_ISLAND_SIZE);
        if (mprotect((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE,
                     PROT_READ | PROT_EXEC) != 0) {
            snprintf(g_cei_err, sizeof(g_cei_err), "MPROT_RX(e=%d)", errno);
            (void)munmap(sp, (size_t)PILOT_AP_PAGE_SIZE);
            (void)munmap((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE);
            return 0;
        }
        g_cei.s8_island = isl;
        g_cei.s8_stats  = stats;
    }

    for (uint32_t i = 0; i < CEI_S8_SITE_COUNT; ++i) {
        uint32_t want = s8_site_desired(base, g_cei.s8_island, i);
        if (!want || !pilot_ap_patch_code_u32(base + k_cei_s8_sites[i].offset,
                                           k_cei_s8_sites[i].original, want)) {
            for (uint32_t j = i; j > 0u; --j) {
                uint32_t rwant = s8_site_desired(base, g_cei.s8_island, j - 1u);
                (void)pilot_ap_patch_code_u32(base + k_cei_s8_sites[j - 1u].offset,
                                           rwant, k_cei_s8_sites[j - 1u].original);
            }
            return 0;
        }
    }
    g_cei.s8_applied = 1;
    return 1;
}

static void step8_revert(uint64_t base)
{
    if (!g_cei.s8_applied)
        return;
    for (uint32_t i = CEI_S8_SITE_COUNT; i > 0u; --i) {
        uint32_t want = s8_site_desired(base, g_cei.s8_island, i - 1u);
        (void)pilot_ap_patch_code_u32(base + k_cei_s8_sites[i - 1u].offset,
                                   want, k_cei_s8_sites[i - 1u].original);
    }
    g_cei.s8_applied = 0;
}

/* =========================================================================
 * V14: BB (0x34B7554) + Shared CP ISO encoder (0x34E7434) normalization
 * ========================================================================= */
static int v14_validate_island(uint64_t addr, void *ctx)
{
    uint64_t base = *(const uint64_t *)ctx;
    uint32_t w = 0;
    return pilot_ap_encode_branch(base + k_cei_v14_sites[0].offset, addr + CEI_V14_BB_ENTRY, 0, &w) &&
           pilot_ap_encode_branch(base + k_cei_v14_sites[1].offset, addr + CEI_V14_CP_ENTRY, 0, &w) &&
           pilot_ap_encode_branch(addr + CEI_V14_BB_EXIT, base + k_cei_v14_sites[0].offset + 4ull, 0, &w) &&
           pilot_ap_encode_branch(addr + CEI_V14_CP_EXIT, base + k_cei_v14_sites[1].offset + 4ull, 0, &w) &&
           pilot_ap_encode_branch(addr + CEI_V14_CP_BL, addr, 1, &w) &&
           pilot_ap_encode_adrp(addr + 0x00ull, base + 0x4F21000ull, 9u, &w) &&
           pilot_ap_encode_adrp(addr + 0x10ull, base + 0x8D3D000ull, 9u, &w) &&
           pilot_ap_encode_adrp(addr + 0x20ull, base + 0x8D36000ull, 9u, &w) &&
           pilot_ap_encode_adrp(addr + 0x48ull, base + 0x8D91000ull, 9u, &w) &&
           pilot_ap_encode_adrp(addr + 0x6Cull, base + 0x8D37000ull, 9u, &w);
}

static int v14_build_island(uint64_t base, uint64_t island, uint8_t out[CEI_V14_ISLAND_SIZE])
{
    memcpy(out, k_cei_v14_island_template, CEI_V14_ISLAND_SIZE);
    uint32_t w = 0;
    static const struct { uint32_t slot; uint64_t page_rva; } k_adrps[5] = {
        { 0x00u, 0x4F21000ull }, /* model_index */
        { 0x10u, 0x8D3D000ull }, /* shooting_mode */
        { 0x20u, 0x8D36000ull }, /* log_a/b */
        { 0x48u, 0x8D91000ull }, /* base_sensitivity_a/b */
        { 0x6Cu, 0x8D37000ull }, /* base_a/b */
    };
    for (uint32_t i = 0; i < 5u; ++i) {
        if (!pilot_ap_encode_adrp(island + k_adrps[i].slot, base + k_adrps[i].page_rva, 9u, &w))
            return 0;
        put_u32_le(out + k_adrps[i].slot, w);
    }
    if (!pilot_ap_encode_branch(island + CEI_V14_BB_EXIT, base + k_cei_v14_sites[0].offset + 4ull, 0, &w))
        return 0;
    put_u32_le(out + CEI_V14_BB_EXIT, w);
    if (!pilot_ap_encode_branch(island + CEI_V14_CP_BL, island, 1, &w))
        return 0;
    put_u32_le(out + CEI_V14_CP_BL, w);
    if (!pilot_ap_encode_branch(island + CEI_V14_CP_EXIT, base + k_cei_v14_sites[1].offset + 4ull, 0, &w))
        return 0;
    put_u32_le(out + CEI_V14_CP_EXIT, w);
    return 1;
}

static uint32_t v14_site_desired(uint64_t base, uint64_t island, uint32_t idx)
{
    uint32_t w = 0;
    uint32_t ent = (idx == 0u) ? CEI_V14_BB_ENTRY : CEI_V14_CP_ENTRY;
    (void)pilot_ap_encode_branch(base + k_cei_v14_sites[idx].offset, island + ent, 0, &w);
    return w;
}

static int step14_apply(const PilotApProcMaps *maps, uint64_t base)
{
    for (uint32_t i = 0; i < CEI_V14_SITE_COUNT; ++i) {
        if (pilot_ap_find_region(maps, base + k_cei_v14_sites[i].offset, 4u) < 0) {
            snprintf(g_cei_err, sizeof(g_cei_err), "UNMAPPED(idx=%u)", i);
            return 0;
        }
        uint32_t got = (uint32_t)rd_le(base + k_cei_v14_sites[i].offset, 4u);
        if (got != k_cei_v14_sites[i].original) {
            snprintf(g_cei_err, sizeof(g_cei_err), "SITE_MISMATCH(idx=%u,got=0x%08x,exp=0x%08x)",
                     i, got, k_cei_v14_sites[i].original);
            return 0;
        }
    }

    if (!g_cei.v14_island) {
        uint64_t first = (base + k_cei_v14_sites[1].offset > (1ULL << 27))
            ? ((base + k_cei_v14_sites[1].offset - (1ULL << 27) + PILOT_AP_PAGE_SIZE - 1ULL) & ~(PILOT_AP_PAGE_SIZE - 1ULL))
            : PILOT_AP_PAGE_SIZE;
        uint64_t last = (base + k_cei_v14_sites[0].offset + (1ULL << 27) - PILOT_AP_PAGE_SIZE) & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        uint64_t isl = 0;
        PilotApAllocDiag diag;
        if (!pilot_ap_alloc_near_page(maps, first, last, v14_validate_island, &base, &isl, &diag)) {
            snprintf(g_cei_err, sizeof(g_cei_err), "ALLOC(g=%u,t=%u,e=%d)",
                     diag.gaps_seen, diag.tries, diag.last_errno);
            return 0;
        }
        uint8_t blob[CEI_V14_ISLAND_SIZE];
        if (!v14_build_island(base, isl, blob)) {
            (void)munmap((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE);
            return 0;
        }
        memcpy((void *)(uintptr_t)isl, blob, CEI_V14_ISLAND_SIZE);
        pilot_ap_flush_icache(isl, CEI_V14_ISLAND_SIZE);
        if (mprotect((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE,
                     PROT_READ | PROT_EXEC) != 0) {
            (void)munmap((void *)(uintptr_t)isl, (size_t)PILOT_AP_PAGE_SIZE);
            return 0;
        }
        g_cei.v14_island = isl;
    }

    for (uint32_t i = 0; i < CEI_V14_SITE_COUNT; ++i) {
        uint32_t want = v14_site_desired(base, g_cei.v14_island, i);
        if (!want || !pilot_ap_patch_code_u32(base + k_cei_v14_sites[i].offset,
                                           k_cei_v14_sites[i].original, want)) {
            for (uint32_t j = i; j > 0u; --j) {
                uint32_t rwant = v14_site_desired(base, g_cei.v14_island, j - 1u);
                (void)pilot_ap_patch_code_u32(base + k_cei_v14_sites[j - 1u].offset,
                                           rwant, k_cei_v14_sites[j - 1u].original);
            }
            return 0;
        }
    }
    g_cei.v14_applied = 1;
    return 1;
}

static void step14_revert(uint64_t base)
{
    if (!g_cei.v14_applied)
        return;
    for (uint32_t i = CEI_V14_SITE_COUNT; i > 0u; --i) {
        uint32_t want = v14_site_desired(base, g_cei.v14_island, i - 1u);
        (void)pilot_ap_patch_code_u32(base + k_cei_v14_sites[i - 1u].offset,
                                   want, k_cei_v14_sites[i - 1u].original);
    }
    g_cei.v14_applied = 0;
}

/* Try to allocate a single shared 4KB RX page holding Step 5 (+0x000),
 * Step 7 (+0x100), Step 8 (+0x200), and V14 (+0x500) islands together (1480 B). */
static int shared_validate_island(uint64_t addr, void *ctx)
{
    uint64_t base = *(const uint64_t *)ctx;
    return s5_validate_island(addr + CEI_SHARED_S5_OFF, &base) &&
           s7_validate_island(addr + CEI_SHARED_S7_OFF, &base) &&
           s8_validate_island(addr + CEI_SHARED_S8_OFF, &base) &&
           v14_validate_island(addr + CEI_SHARED_V14_OFF, &base);
}

static int ensure_shared_islands(const PilotApProcMaps *maps, uint64_t base)
{
    if (g_cei.s5_island && g_cei.s7_island && g_cei.s8_island && g_cei.v14_island && g_cei.s8_stats)
        return 1;
    if (g_cei.s5_island || g_cei.s7_island || g_cei.s8_island || g_cei.v14_island)
        return 0; /* already partially allocated individually */

    uint64_t s8_first = 0, s8_last = 0;
    if (!s8_allocation_window(base, &s8_first, &s8_last))
        return 0;

    uint64_t s5_first = (base + 0x2EF2624ull > (1ULL << 27))
        ? ((base + 0x2EF2624ull - (1ULL << 27) + PILOT_AP_PAGE_SIZE - 1ULL) & ~(PILOT_AP_PAGE_SIZE - 1ULL))
        : PILOT_AP_PAGE_SIZE;
    uint64_t s5_last = (base + 0x2CA6838ull + (1ULL << 27) - PILOT_AP_PAGE_SIZE) & ~(PILOT_AP_PAGE_SIZE - 1ULL);

    uint64_t s7_first = (base > CEI_S7_RANGE_LOW)
        ? ((base - CEI_S7_RANGE_LOW) & ~(PILOT_AP_PAGE_SIZE - 1ULL))
        : PILOT_AP_PAGE_SIZE;
    uint64_t s7_last = (base + CEI_S7_RANGE_HIGH) & ~(PILOT_AP_PAGE_SIZE - 1ULL);

    uint64_t v14_first = (base + k_cei_v14_sites[1].offset > (1ULL << 27))
        ? ((base + k_cei_v14_sites[1].offset - (1ULL << 27) + PILOT_AP_PAGE_SIZE - 1ULL) & ~(PILOT_AP_PAGE_SIZE - 1ULL))
        : PILOT_AP_PAGE_SIZE;
    uint64_t v14_last = (base + k_cei_v14_sites[0].offset + (1ULL << 27) - PILOT_AP_PAGE_SIZE) & ~(PILOT_AP_PAGE_SIZE - 1ULL);

    uint64_t first = s5_first;
    if (s7_first > first) first = s7_first;
    if (s8_first > first) first = s8_first;
    if (v14_first > first) first = v14_first;
    uint64_t last = s5_last;
    if (s7_last < last) last = s7_last;
    if (s8_last < last) last = s8_last;
    if (v14_last < last) last = v14_last;
    if (first > last)
        return 0;

    uint64_t page = 0;
    PilotApAllocDiag diag;
    PilotApHookHub *hub = pilot_ap_hub_acquire();
    int allocated = hub
        ? pilot_ap_pool_alloc(hub, maps, first, last, (size_t)CEI_SHARED_TOTAL, 256u,
                              shared_validate_island, &base, &page, &diag)
        : pilot_ap_alloc_near_page(maps, first, last, shared_validate_island, &base, &page, &diag);
    if (!allocated)
        return 0;

    void *sp = mmap(NULL, (size_t)PILOT_AP_PAGE_SIZE, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (sp == MAP_FAILED)
        return 0;
    uint64_t stats = (uint64_t)(uintptr_t)sp;
    memset(sp, 0, (size_t)PILOT_AP_PAGE_SIZE);

    uint8_t b5[CEI_S5_ISLAND_SIZE];
    uint8_t b7[CEI_S7_ISLAND_SIZE];
    uint8_t b8[CEI_S8_ISLAND_SIZE];
    uint8_t b14[CEI_V14_ISLAND_SIZE];
    if (!s5_build_island(base, b5) ||
        !s7_build_island(base, page + CEI_SHARED_S7_OFF, b7) ||
        !s8_build_island(base, page + CEI_SHARED_S8_OFF, stats, b8) ||
        !v14_build_island(base, page + CEI_SHARED_V14_OFF, b14)) {
        (void)munmap(sp, (size_t)PILOT_AP_PAGE_SIZE);
        return 0;
    }

    uint8_t combined[CEI_SHARED_TOTAL];
    memset(combined, 0, sizeof(combined));
    memcpy(combined + CEI_SHARED_S5_OFF,  b5,  CEI_S5_ISLAND_SIZE);
    memcpy(combined + CEI_SHARED_S7_OFF,  b7,  CEI_S7_ISLAND_SIZE);
    memcpy(combined + CEI_SHARED_S8_OFF,  b8,  CEI_S8_ISLAND_SIZE);
    memcpy(combined + CEI_SHARED_V14_OFF, b14, CEI_V14_ISLAND_SIZE);

    if (hub) {
        if (!pilot_ap_pool_write(hub, page, combined, sizeof(combined))) {
            (void)munmap(sp, (size_t)PILOT_AP_PAGE_SIZE);
            return 0;
        }
    } else {
        memcpy((void *)(uintptr_t)page, combined, sizeof(combined));
        pilot_ap_flush_icache(page, (size_t)CEI_SHARED_TOTAL);
        if (mprotect((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE,
                     PROT_READ | PROT_EXEC) != 0) {
            (void)munmap(sp, (size_t)PILOT_AP_PAGE_SIZE);
            (void)munmap((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE);
            return 0;
        }
    }

    g_cei.s5_island  = page + CEI_SHARED_S5_OFF;
    g_cei.s7_island  = page + CEI_SHARED_S7_OFF;
    g_cei.s8_island  = page + CEI_SHARED_S8_OFF;
    g_cei.v14_island = page + CEI_SHARED_V14_OFF;
    g_cei.s8_stats   = stats;
    return 1;
}

/* =========================================================================
 * Public PilotUtilTool interface
 * ========================================================================= */
static PilotUtilState inspect_cine_ei_state(const PilotApProcMaps *maps, uint64_t base)
{
    if (!base)
        return PILOT_UTIL_STATE_UNAVAIL;
    if (pilot_ap_find_region(maps, base + 0x4F21310ull, 4u) < 0 ||
        rd_le(base + 0x4F21310ull, 4u) != 4u) {
        return PILOT_UTIL_STATE_UNAVAIL;
    }

    if (g_cei.applied && g_cei.base == base)
        return PILOT_UTIL_STATE_APPLIED;

    /* Detect permanent AP patch (V3/V12/BB/V14) or external RAM patch by
     * checking representative Step 4 / Step 6 / Step 8 code sites. */
    uint32_t w4 = (uint32_t)rd_le(base + k_cei_s4_sites[0].offset, 4u);
    uint32_t w6 = (uint32_t)rd_le(base + CEI_S6_SITE_OFF, 4u);
    uint32_t w8 = (uint32_t)rd_le(base + k_cei_s8_sites[0].offset, 4u);

    if (w4 == k_cei_s4_sites[0].original &&
        w6 == CEI_S6_ORIGINAL &&
        w8 == k_cei_s8_sites[0].original) {
        return PILOT_UTIL_STATE_ORIGINAL;
    }
    if (w4 == k_cei_s4_sites[0].desired && w6 == CEI_S6_PATCHED)
        return PILOT_UTIL_STATE_PREPATCHED;
    return PILOT_UTIL_STATE_CONFLICT;
}

static PilotUtilState cine_ei_status(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    PilotApProcMaps maps;
    if (!pilot_ap_load_maps(&maps) || !maps.appfw_base) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "appFw.so not mapped");
        return PILOT_UTIL_STATE_UNAVAIL;
    }
    PilotUtilState st = inspect_cine_ei_state(&maps, maps.appfw_base);
    if (detail && detail_cap) {
        const char *tag = (st == PILOT_UTIL_STATE_ORIGINAL) ? "ORIGINAL" :
                          (st == PILOT_UTIL_STATE_APPLIED) ? "APPLIED_1_8" :
                          (st == PILOT_UTIL_STATE_PREPATCHED) ? "PREPATCHED_AP" :
                          (st == PILOT_UTIL_STATE_UNAVAIL) ? "UNAVAIL" : "CONFLICT";
        snprintf(detail, detail_cap, "base=0x%llx state=%s s5=0x%llx s7=0x%llx s8=0x%llx",
                 (unsigned long long)maps.appfw_base, tag,
                 (unsigned long long)g_cei.s5_island,
                 (unsigned long long)g_cei.s7_island,
                 (unsigned long long)g_cei.s8_island);
    }
    return st;
}

static void cine_ei_rollback_all(const PilotApProcMaps *maps, uint64_t base)
{
    step14_revert(base);
    step8_revert(base);
    step7_revert(base);
    step6_revert(base);
    step5_revert(base);
    step4_revert(base);
    step3_revert(maps, base);
    step2_revert(maps, base);
    step1_revert(maps, base);
    step0_ui_static_revert(maps, base);
    g_cei.applied = 0;
}

#include "cine_ei_exit.h"

static int cine_ei_apply(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    PilotApProcMaps maps;
    if (!pilot_ap_load_maps(&maps) || !maps.appfw_base) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "APPFW_NOT_FOUND");
        return 0;
    }
    uint64_t base = maps.appfw_base;
    PilotUtilState st = inspect_cine_ei_state(&maps, base);
    if (st == PILOT_UTIL_STATE_APPLIED) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "ALREADY_APPLIED");
        return 1;
    }
    if (st == PILOT_UTIL_STATE_PREPATCHED) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "ALREADY_PREPATCHED_AP");
        return 1;
    }
    if (st != PILOT_UTIL_STATE_ORIGINAL) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "FIRMWARE_OR_STATE_CONFLICT");
        return 0;
    }
    if (!check_engine_idle_basic(&maps, base)) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "ENGINE_NOT_IDLE_OR_RECORDING");
        return 0;
    }

    g_cei.base = base;
    g_cei_err[0] = '\0';

    if (!step0_ui_static_apply(&maps, base)) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "STEP0_UI_FAIL:%s", g_cei_err);
        return 0;
    }
    if (!step1_apply(&maps, base)) {
        cine_ei_rollback_all(&maps, base);
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "STEP1_FAIL:%s", g_cei_err);
        return 0;
    }
    if (!step2_apply(&maps, base)) {
        cine_ei_rollback_all(&maps, base);
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "STEP2_FAIL:%s", g_cei_err);
        return 0;
    }
    if (!step3_apply(&maps, base)) {
        cine_ei_rollback_all(&maps, base);
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "STEP3_FAIL:%s", g_cei_err);
        return 0;
    }
    if (!step4_apply(&maps, base)) {
        cine_ei_rollback_all(&maps, base);
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "STEP4_FAIL:%s", g_cei_err);
        return 0;
    }
    /* Refresh maps and try allocating one shared 4KB RX page for Step 5/7/8
     * (falls back to per-step allocation if the joint window has no gap). */
    if (!pilot_ap_load_maps(&maps)) {
        cine_ei_rollback_all(&maps, base);
        if (detail && detail_cap) snprintf(detail, detail_cap, "STEP5_MAPS_FAIL");
        return 0;
    }
    (void)ensure_shared_islands(&maps, base);
    if (!step5_apply(&maps, base)) {
        cine_ei_rollback_all(&maps, base);
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "STEP5_FAIL:%s", g_cei_err);
        return 0;
    }
    if (!step6_apply(&maps, base)) {
        cine_ei_rollback_all(&maps, base);
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "STEP6_FAIL:%s", g_cei_err);
        return 0;
    }
    if (!pilot_ap_load_maps(&maps) || !step7_apply(&maps, base)) {
        cine_ei_rollback_all(&maps, base);
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "STEP7_FAIL:%s", g_cei_err);
        return 0;
    }
    if (!pilot_ap_load_maps(&maps) || !step8_apply(&maps, base)) {
        cine_ei_rollback_all(&maps, base);
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "STEP8_FAIL:%s", g_cei_err);
        return 0;
    }
    if (!pilot_ap_load_maps(&maps) || !step14_apply(&maps, base)) {
        cine_ei_rollback_all(&maps, base);
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "V14_FAIL:%s", g_cei_err);
        return 0;
    }

    /* Re-submit active Log mode (2/3) and install read-only w295 observer
     * to compare cold-boot vs. post-menu-return state. */
    uint32_t log_mode = 0u;
    int log_ref = cei_refresh_active_log(&maps, base, &log_mode);
    int diag_on = cei_diag_hook_install(&maps, base);

    g_cei.applied = 1;
    if (detail && detail_cap) {
        snprintf(detail, detail_cap,
                 "APPLY_1_8_V14_OK s5=0x%llx s7=0x%llx s8=0x%llx v14=0x%llx log=%u ref=%d diag=%d",
                 (unsigned long long)g_cei.s5_island,
                 (unsigned long long)g_cei.s7_island,
                 (unsigned long long)g_cei.s8_island,
                 (unsigned long long)g_cei.v14_island,
                 log_mode, log_ref, diag_on);
    }
    return 1;
}

static int cine_ei_revert(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    PilotApProcMaps maps;
    if (!pilot_ap_load_maps(&maps) || !maps.appfw_base) {
        if (detail && detail_cap)
            snprintf(detail, detail_cap, "APPFW_NOT_FOUND");
        return 0;
    }
    uint64_t base = maps.appfw_base;
    if (!g_cei.applied) {
        PilotUtilState st = inspect_cine_ei_state(&maps, base);
        if (st == PILOT_UTIL_STATE_ORIGINAL) {
            if (detail && detail_cap) snprintf(detail, detail_cap, "ALREADY_ORIGINAL");
            return 1;
        }
        if (st == PILOT_UTIL_STATE_PREPATCHED) {
            if (detail && detail_cap) snprintf(detail, detail_cap, "PREPATCHED_AP_CANNOT_REVERT");
            return 0;
        }
        if (detail && detail_cap) snprintf(detail, detail_cap, "NOT_OWNED_CONFLICT");
        return 0;
    }

    if (!check_engine_idle_basic(&maps, base)) {
        if (detail && detail_cap) snprintf(detail, detail_cap, "STOP_RECORDING_TO_REVERT");
        return 0;
    }

    if (!cei_prepare_exit(&maps, base, detail, detail_cap))
        return 0;
    cei_diag_hook_remove(&maps, base);
    cine_ei_rollback_all(&maps, base);
    return 1;
}

const PilotUtilTool g_util_cine_ei = {
    .id     = "cine_ei",
    .apply  = cine_ei_apply,
    .revert = cine_ei_revert,
    .status = cine_ei_status,
};
