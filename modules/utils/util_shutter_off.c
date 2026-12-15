/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 * Shutter Close on Off research: https://github.com/Mehanna98/Project-Wildcard-a6700
 */
/* Pilot Utils sub-tool: Shutter Close on Power Off + Silent联动 (ILCE-6700 FW 2.00)
 *
 * Ports Powerful6700's 0x6b2 (Shutter Close on Power Off) & 0x4bb (Silent link)
 * to pure runtime RAM patching (zero flash writes):
 *   1. appFw.so .rodata model availability initializers (0x3f17334, 0x3f1773c)
 *   2. appFw.so .data current product menu permissions (7x uint16_t)
 *   3. Runtime unordered_map (0x138BD888) support bits for 0x04bb & 0x06b2
 *   4. Runtime prohibition counters (0x8cf60c0 + 4*node) & availability flags
 *      for parent + enum[0..1] of 0x04bb & 0x06b2 (6 pairs total)
 */

#define _GNU_SOURCE
#include "pilot_utils.h"
#include "pilot_mod_util.h"

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

#define SHUTTER_SUPPORT_MAP_OFF  0x138BD888ull
#define SHUTTER_PID_NODES_PTR    0x04E958F8ull
#define SHUTTER_NODE_TABLE_OFF   0x0389E170ull
#define SHUTTER_COUNTER_BASE_OFF 0x08CF60C0ull

#define SHUTTER_PID_SILENT_LINK  0x04BBu
#define SHUTTER_PID_POWER_OFF    0x06B2u

#define SHUTTER_DESC_04BB_OFF    0x048F2F68ull
#define SHUTTER_FLAG_04BB_OFF    0x08D37374ull
#define SHUTTER_NODE_04BB        0x08DDu

#define SHUTTER_DESC_06B2_OFF    0x048C9E90ull
#define SHUTTER_FLAG_06B2_OFF    0x08D39590ull
#define SHUTTER_NODE_06B2        0x0A1Fu

typedef struct ShutterRoSite {
    uint64_t off;
    uint32_t guard_off;
    uint32_t guard_pid;
} ShutterRoSite;

static const ShutterRoSite k_shutter_ro_sites[2] = {
    { 0x03F17334ull, 0x03F17330ull, SHUTTER_PID_SILENT_LINK },
    { 0x03F1773Cull, 0x03F17738ull, SHUTTER_PID_POWER_OFF   },
};

/* File offsets >= 0x4489aa0 map to vaddr = file_off + 0x10000 in appFw.so. */
static const uint64_t k_shutter_menu_vaddrs[7] = {
    0x04BEEB90ull, /* file 0x4bdeb90 */
    0x04C2D8F2ull, /* file 0x4c1d8f2 */
    0x04C2FF9Aull, /* file 0x4c1ff9a */
    0x04C3003Aull, /* file 0x4c2003a */
    0x04C362BAull, /* file 0x4c262ba */
    0x04C3D95Aull, /* file 0x4c2d95a */
    0x04C3D9FAull, /* file 0x4c2d9fa */
};

#define SHUTTER_MAX_PAIRS 6u

typedef struct ShutterPair {
    uint64_t counter_addr;
    uint64_t flag_addr;
    uint32_t orig_count;
    uint8_t  orig_flag;
} ShutterPair;

typedef struct ShutterRuntime {
    int         applied;
    uint64_t    base;
    uint64_t    support_sites[2];
    uint8_t     ro_orig[2];
    uint16_t    menu_orig[7];
    uint32_t    pair_count;
    ShutterPair pairs[SHUTTER_MAX_PAIRS];
} ShutterRuntime;

static ShutterRuntime g_shutter;

static uint64_t rd_le(uint64_t addr, uint32_t width)
{
    uint64_t v = 0;
    const volatile uint8_t *p = (const volatile uint8_t *)(uintptr_t)addr;
    for (uint32_t i = 0; i < width; ++i)
        v |= ((uint64_t)p[i]) << (i * 8u);
    return v;
}

static int is_rw_data(const PilotApProcMaps *maps, uint64_t addr, size_t len)
{
    int idx = pilot_ap_find_region(maps, addr, len);
    if (idx < 0)
        return 0;
    return (maps->entries[idx].prot & 0x3u) == 0x3u; /* R + W */
}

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

static int verify_static_sites(const PilotApProcMaps *maps, uint64_t base)
{
    for (uint32_t i = 0; i < ARRAY_LEN(k_shutter_ro_sites); ++i) {
        uint64_t g_addr = base + k_shutter_ro_sites[i].guard_off;
        uint64_t v_addr = base + k_shutter_ro_sites[i].off;
        if (pilot_ap_find_region(maps, g_addr, 4u) < 0 ||
            pilot_ap_find_region(maps, v_addr, 1u) < 0) {
            return 0;
        }
        if ((uint32_t)rd_le(g_addr, 4u) != k_shutter_ro_sites[i].guard_pid)
            return 0;
        if ((uint8_t)rd_le(v_addr, 1u) > 1u)
            return 0;
    }
    for (uint32_t i = 0; i < ARRAY_LEN(k_shutter_menu_vaddrs); ++i) {
        uint64_t m_addr = base + k_shutter_menu_vaddrs[i];
        if (pilot_ap_find_region(maps, m_addr, 2u) < 0)
            return 0;
        if ((uint16_t)rd_le(m_addr, 2u) > 1u)
            return 0;
    }
    return 1;
}

static int find_support_sites(const PilotApProcMaps *maps, uint64_t base, uint64_t out_sites[2])
{
    static const uint32_t k_pids[2] = { SHUTTER_PID_SILENT_LINK, SHUTTER_PID_POWER_OFF };
    for (uint32_t i = 0; i < 2u; ++i) {
        uint64_t node = 0;
        if (!umap_find(maps, base + SHUTTER_SUPPORT_MAP_OFF, k_pids[i], &node) ||
            !node || !is_rw_data(maps, node + 12ull, 1u)) {
            return 0;
        }
        if (rd_le(node + 12ull, 1u) > 1u)
            return 0;
        out_sites[i] = node + 12ull;
    }
    return 1;
}

static int collect_pid_pairs(const PilotApProcMaps *maps, uint64_t base,
                             uint32_t pid, uint32_t parent_node,
                             uint64_t parent_flag_off, uint64_t desc_off,
                             ShutterPair *out, uint32_t *io_count)
{
    if (*io_count >= SHUTTER_MAX_PAIRS)
        return 0;

    uint64_t p_cnt = base + SHUTTER_COUNTER_BASE_OFF + (uint64_t)parent_node * 4ull;
    uint64_t p_flg = base + parent_flag_off;
    if (!is_rw_data(maps, p_cnt, 4u) || !is_rw_data(maps, p_flg, 1u))
        return 0;

    out[*io_count].counter_addr = p_cnt;
    out[*io_count].flag_addr    = p_flg;
    (*io_count)++;

    uint64_t desc = base + desc_off;
    if (pilot_ap_find_region(maps, desc, 32u) < 0 ||
        rd_le(desc, 8u) != p_flg ||
        rd_le(desc + 8ull, 4u) != 2u) {
        return 0;
    }

    if (pilot_ap_find_region(maps, base + SHUTTER_PID_NODES_PTR, 8u) < 0)
        return 0;
    uint64_t pid_map = rd_le(base + SHUTTER_PID_NODES_PTR, 8u);
    uint64_t map_node = 0;
    if (!umap_find(maps, pid_map, pid, &map_node) || !map_node ||
        pilot_ap_find_region(maps, map_node, 0x28u) < 0) {
        return 0;
    }

    uint32_t seen_mask = 0;
    uint64_t elem = rd_le(map_node + 0x20ull, 8u);
    for (uint32_t step = 0; step < 16u && elem; ++step) {
        if (pilot_ap_find_region(maps, elem, 16u) < 0)
            return 0;
        uint32_t enode = (uint32_t)rd_le(elem + 0x0Cull, 4u);
        uint64_t tbl_entry = base + SHUTTER_NODE_TABLE_OFF + (uint64_t)enode * 8ull;
        if (pilot_ap_find_region(maps, tbl_entry, 8u) < 0)
            return 0;
        uint32_t etype = (uint32_t)rd_le(tbl_entry, 4u);
        uint32_t eval  = (uint32_t)rd_le(tbl_entry + 4ull, 4u);
        if (etype == 4u && eval < 2u && !(seen_mask & (1u << eval))) {
            if (*io_count >= SHUTTER_MAX_PAIRS)
                return 0;
            uint64_t e_cnt = base + SHUTTER_COUNTER_BASE_OFF + (uint64_t)enode * 4ull;
            uint64_t e_flg = rd_le(desc + 16ull + (uint64_t)eval * 8ull, 8u);
            if (!is_rw_data(maps, e_cnt, 4u) || !is_rw_data(maps, e_flg, 1u))
                return 0;
            out[*io_count].counter_addr = e_cnt;
            out[*io_count].flag_addr    = e_flg;
            (*io_count)++;
            seen_mask |= (1u << eval);
        }
        elem = rd_le(elem, 8u);
    }
    return seen_mask == 0x3u;
}

static int write_prot_val(const PilotApProcMaps *maps, uint64_t addr, uint16_t val, size_t width)
{
    int idx = pilot_ap_find_region(maps, addr, width);
    if (idx < 0)
        return 0;
    uint8_t orig_prot = maps->entries[idx].prot;
    int restore = 0;
    if ((orig_prot & 0x2u) == 0u) {
        int want_prot = PROT_READ | PROT_WRITE | ((orig_prot & 0x4u) ? PROT_EXEC : 0);
        uint64_t page = addr & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        uint64_t end = (addr + width + PILOT_AP_PAGE_SIZE - 1ULL) & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        if (mprotect((void *)(uintptr_t)page, (size_t)(end - page), want_prot) != 0)
            return 0;
        restore = 1;
    }
    if (width == 1u) {
        __atomic_store_n((volatile uint8_t *)(uintptr_t)addr, (uint8_t)val, __ATOMIC_SEQ_CST);
    } else {
        __atomic_store_n((volatile uint16_t *)(uintptr_t)addr, val, __ATOMIC_SEQ_CST);
    }
    if (restore) {
        int rest_prot = ((orig_prot & 0x1u) ? PROT_READ : 0) | ((orig_prot & 0x4u) ? PROT_EXEC : 0);
        uint64_t page = addr & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        uint64_t end = (addr + width + PILOT_AP_PAGE_SIZE - 1ULL) & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        (void)mprotect((void *)(uintptr_t)page, (size_t)(end - page), rest_prot);
    }
    return 1;
}

static PilotUtilState shutter_off_status(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    PilotApProcMaps maps;
    if (!pilot_ap_load_maps(&maps) || !maps.appfw_base) {
        snprintf(detail, detail_cap, "no_appfw_map");
        return PILOT_UTIL_STATE_UNAVAIL;
    }
    uint64_t base = maps.appfw_base;
    if (!verify_static_sites(&maps, base)) {
        snprintf(detail, detail_cap, "static_guard_mismatch");
        return PILOT_UTIL_STATE_CONFLICT;
    }

    uint64_t sup[2] = {0};
    if (!find_support_sites(&maps, base, sup)) {
        snprintf(detail, detail_cap, "umap_not_ready");
        return PILOT_UTIL_STATE_UNAVAIL;
    }

    uint32_t on_hits = 0;
    uint32_t off_hits = 0;
    for (uint32_t i = 0; i < 2u; ++i) {
        uint8_t v = (uint8_t)rd_le(base + k_shutter_ro_sites[i].off, 1u);
        if (v == 1u) on_hits++; else off_hits++;
        uint8_t sv = (uint8_t)rd_le(sup[i], 1u);
        if (sv == 1u) on_hits++; else off_hits++;
    }
    for (uint32_t i = 0; i < ARRAY_LEN(k_shutter_menu_vaddrs); ++i) {
        uint16_t mv = (uint16_t)rd_le(base + k_shutter_menu_vaddrs[i], 2u);
        if (mv == 1u) on_hits++; else off_hits++;
    }

    if (on_hits == 11u) {
        snprintf(detail, detail_cap, g_shutter.applied ? "applied" : "prepatched");
        return g_shutter.applied ? PILOT_UTIL_STATE_APPLIED : PILOT_UTIL_STATE_PREPATCHED;
    }
    if (off_hits == 11u && !g_shutter.applied) {
        snprintf(detail, detail_cap, "stock");
        return PILOT_UTIL_STATE_ORIGINAL;
    }
    snprintf(detail, detail_cap, "partial(on=%u,off=%u)", on_hits, off_hits);
    return PILOT_UTIL_STATE_CONFLICT;
}

static int shutter_off_apply(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    if (g_shutter.applied) {
        snprintf(detail, detail_cap, "already_applied");
        return 1;
    }

    PilotApProcMaps maps;
    if (!pilot_ap_load_maps(&maps) || !maps.appfw_base) {
        snprintf(detail, detail_cap, "no_appfw_map");
        return 0;
    }
    uint64_t base = maps.appfw_base;
    if (!verify_static_sites(&maps, base)) {
        snprintf(detail, detail_cap, "static_guard_mismatch");
        return 0;
    }

    uint64_t sup[2] = {0};
    if (!find_support_sites(&maps, base, sup)) {
        snprintf(detail, detail_cap, "umap_not_ready");
        return 0;
    }

    uint32_t on_hits = 0;
    for (uint32_t i = 0; i < 2u; ++i) {
        if ((uint8_t)rd_le(base + k_shutter_ro_sites[i].off, 1u) == 1u) on_hits++;
        if ((uint8_t)rd_le(sup[i], 1u) == 1u) on_hits++;
    }
    for (uint32_t i = 0; i < ARRAY_LEN(k_shutter_menu_vaddrs); ++i) {
        if ((uint16_t)rd_le(base + k_shutter_menu_vaddrs[i], 2u) == 1u) on_hits++;
    }
    if (on_hits == 11u) {
        snprintf(detail, detail_cap, "already_prepatched");
        return 1;
    }

    ShutterPair pairs[SHUTTER_MAX_PAIRS];
    uint32_t pair_count = 0;
    if (!collect_pid_pairs(&maps, base, SHUTTER_PID_SILENT_LINK, SHUTTER_NODE_04BB,
                           SHUTTER_FLAG_04BB_OFF, SHUTTER_DESC_04BB_OFF, pairs, &pair_count) ||
        !collect_pid_pairs(&maps, base, SHUTTER_PID_POWER_OFF, SHUTTER_NODE_06B2,
                           SHUTTER_FLAG_06B2_OFF, SHUTTER_DESC_06B2_OFF, pairs, &pair_count) ||
        pair_count != SHUTTER_MAX_PAIRS) {
        snprintf(detail, detail_cap, "pair_collect_failed(n=%u)", pair_count);
        return 0;
    }

    /* 1. Decrement prohibition counters & update availability flags. */
    for (uint32_t i = 0; i < pair_count; ++i) {
        volatile uint32_t *cp = (volatile uint32_t *)(uintptr_t)pairs[i].counter_addr;
        volatile uint8_t  *fp = (volatile uint8_t  *)(uintptr_t)pairs[i].flag_addr;
        uint32_t orig_c = __atomic_load_n(cp, __ATOMIC_ACQUIRE);
        uint8_t  orig_f = __atomic_load_n(fp, __ATOMIC_ACQUIRE);
        if (orig_c > 4096u) {
            for (uint32_t j = i; j > 0u; --j) {
                volatile uint32_t *rcp = (volatile uint32_t *)(uintptr_t)pairs[j - 1u].counter_addr;
                volatile uint8_t  *rfp = (volatile uint8_t  *)(uintptr_t)pairs[j - 1u].flag_addr;
                if (pairs[j - 1u].orig_count > 0u)
                    __atomic_add_fetch(rcp, 1u, __ATOMIC_ACQ_REL);
                __atomic_store_n(rfp, pairs[j - 1u].orig_flag, __ATOMIC_RELEASE);
            }
            snprintf(detail, detail_cap, "counter_oob(%u)", orig_c);
            return 0;
        }
        pairs[i].orig_count = orig_c;
        pairs[i].orig_flag  = orig_f;
        uint32_t next_c = (orig_c > 0u) ? __atomic_sub_fetch(cp, 1u, __ATOMIC_ACQ_REL) : 0u;
        __atomic_store_n(fp, (uint8_t)(next_c != 0u), __ATOMIC_RELEASE);
    }

    /* 2. Set unordered_map support bits. */
    for (uint32_t i = 0; i < 2u; ++i) {
        g_shutter.support_sites[i] = sup[i];
        __atomic_store_n((volatile uint8_t *)(uintptr_t)sup[i], 1u, __ATOMIC_RELEASE);
    }

    /* 3. Patch .rodata initializers & .data.rel.ro menu permission flags. */
    for (uint32_t i = 0; i < 2u; ++i) {
        g_shutter.ro_orig[i] = (uint8_t)rd_le(base + k_shutter_ro_sites[i].off, 1u);
        if (!write_prot_val(&maps, base + k_shutter_ro_sites[i].off, 1u, 1u)) {
            snprintf(detail, detail_cap, "mprotect_ro_failed");
            return 0;
        }
    }
    for (uint32_t i = 0; i < ARRAY_LEN(k_shutter_menu_vaddrs); ++i) {
        uint64_t m_addr = base + k_shutter_menu_vaddrs[i];
        g_shutter.menu_orig[i] = (uint16_t)rd_le(m_addr, 2u);
        if (!write_prot_val(&maps, m_addr, 1u, 2u)) {
            snprintf(detail, detail_cap, "mprotect_relro_failed");
            return 0;
        }
    }

    g_shutter.base = base;
    g_shutter.pair_count = pair_count;
    memcpy(g_shutter.pairs, pairs, sizeof(pairs));
    g_shutter.applied = 1;
    snprintf(detail, detail_cap, "ok(pairs=%u)", pair_count);
    return 1;
}

static int shutter_off_revert(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    if (!g_shutter.applied) {
        PilotUtilState st = shutter_off_status(api, detail, detail_cap);
        if (st == PILOT_UTIL_STATE_ORIGINAL) {
            snprintf(detail, detail_cap, "already_stock");
            return 1;
        }
        snprintf(detail, detail_cap, "not_owned_by_ram_patch");
        return 0;
    }

    PilotApProcMaps maps;
    if (!pilot_ap_load_maps(&maps) || !maps.appfw_base) {
        snprintf(detail, detail_cap, "no_appfw_map");
        return 0;
    }
    uint64_t base = g_shutter.base;
    for (uint32_t i = 0; i < ARRAY_LEN(k_shutter_menu_vaddrs); ++i) {
        (void)write_prot_val(&maps, base + k_shutter_menu_vaddrs[i], g_shutter.menu_orig[i], 2u);
    }
    for (uint32_t i = 0; i < 2u; ++i) {
        (void)write_prot_val(&maps, base + k_shutter_ro_sites[i].off, g_shutter.ro_orig[i], 1u);
        __atomic_store_n((volatile uint8_t *)(uintptr_t)g_shutter.support_sites[i], 0u, __ATOMIC_RELEASE);
    }
    for (uint32_t i = g_shutter.pair_count; i > 0u; --i) {
        ShutterPair *p = &g_shutter.pairs[i - 1u];
        volatile uint32_t *cp = (volatile uint32_t *)(uintptr_t)p->counter_addr;
        volatile uint8_t  *fp = (volatile uint8_t  *)(uintptr_t)p->flag_addr;
        if (p->orig_count > 0u)
            __atomic_add_fetch(cp, 1u, __ATOMIC_ACQ_REL);
        __atomic_store_n(fp, p->orig_flag, __ATOMIC_RELEASE);
    }

    g_shutter.applied = 0;
    snprintf(detail, detail_cap, "reverted");
    return 1;
}

const PilotUtilTool g_util_shutter_off = {
    .id     = "shutter_off",
    .apply  = shutter_off_apply,
    .revert = shutter_off_revert,
    .status = shutter_off_status,
};
