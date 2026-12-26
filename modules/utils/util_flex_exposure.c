/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 *
 * Flexible Exposure research (ILCE-6700 FW 2.00 offsets and unlock model):
 *   - https://github.com/xyzhangxin/sony-a6700-powerful     (GPL-3.0-only)
 *       upstream a6700-2.00.json, the original offset source
 *   - https://github.com/Mehanna98/Project-Wildcard-a6700   (GPL-3.0)
 *   - https://github.com/Mehanna98/sony-a6700-open-gate      (GPL-3.0)
 *
 * ---------------------------------------------------------------------------
 * LICENSE NOTE FOR REVIEWERS — please read before merging
 *
 * This file is GPL-3.0-only because its offsets derive from the three GPL-3.0
 * projects listed above. The rest of modules/utils/ is MIT.
 *
 * That is a real conflict: GPL-3.0 is copyleft and cannot be combined into an
 * MIT-licensed work. This file therefore keeps its original SPDX identifier
 * rather than silently adopting MIT, and the decision is left to upstream.
 *
 * Options, in the maintainer's hands:
 *   (a) Accept GPL-3.0-only for this file and note the exception in NOTICE.md,
 *       keeping the rest of utils MIT.
 *   (b) Relicense this file to MIT if the offset facts are considered
 *       non-copyrightable data, in which case the SPDX line above should be
 *       changed by whoever holds the rights.
 *   (c) Re-derive the offsets from a permissively licensed source.
 *
 * Nothing here is claimed to be MIT. See PR #61 for the discussion.
 * ---------------------------------------------------------------------------
 */
/* Pilot: Flexible Exposure Mode — Movie Independent Auto/Manual (ILCE-6700 FW 2.00)
 *
 * Unlocks the FX30 "Flexible Exposure Mode" menu group on the a6700, where the
 * firmware already implements the feature but marks it unsupported for this
 * body. 100% runtime RAM patching: no flash writes to /usr/lib/appFw.so,
 * /cp/cpapp-b.bin, WBI or /setting/. Native settings persistence is separate: power cycling
 * does not promise to reset user choices.
 *
 * Three patch groups, all verified byte-for-byte before a single write:
 *   1. 43 x .rodata model-availability initializers   (0x00 -> 0x01)
 *   2. 13 x .data.rel.ro menu permission bytes       (0x00 -> 0x01)
 *   3. live support map bits (0x138BD888) for PIDs 0x497 / 0x50c / 0x50d / 0x50e
 *      plus 30 custom-key options and 16 prohibition counter/flag pairs
 *
 * Every static site is a SINGLE byte. The upstream specification patches one
 * byte per site; writing a wider word would clobber the neighbouring
 * permission flag, which other Pilot modules legitimately own.
 *
 * No executable code is patched: this module only flips data bytes.
 */

#define _GNU_SOURCE
#include "util_flex_exposure.h"

#include <stdio.h>
#include <string.h>

#ifdef FLEX_EXPOSURE_HOST_TEST
/* ---- Host unit test build ------------------------------------------------
 * The camera SDK headers pull in <sys/mman.h>, <pthread.h> and <unistd.h>,
 * which do not exist on a Windows host. The patch logic below only needs the
 * /proc/self/maps parser and the region lookup, so the test provides the two
 * functions plus an mprotect stub and the exact same struct layout. Anything
 * that changes the real SDK struct must be mirrored in tests/test_flex_exposure.c.
 * ------------------------------------------------------------------------ */
#define PILOT_AP_PAGE_SIZE 4096ULL
#define PILOT_AP_MAX_MAPS  3072u
#ifndef PROT_READ
#define PROT_READ  0x1
#define PROT_WRITE 0x2
#define PROT_EXEC  0x4
#endif

typedef struct PilotApMapEntry {
    uint64_t lo;
    uint64_t hi;
    uint8_t  prot; /* bit0=R, bit1=W, bit2=X */
} PilotApMapEntry;

typedef struct PilotApProcMaps {
    PilotApMapEntry entries[PILOT_AP_MAX_MAPS];
    uint32_t        count;
    uint64_t        appfw_base;
    uint64_t        libmpr_base;
} PilotApProcMaps;

int flex_test_load_maps(PilotApProcMaps *maps);
int flex_test_mprotect(void *addr, size_t len, int prot);

#define flex_load_maps(m) flex_test_load_maps(m)
#define flex_mprotect(a, l, p) flex_test_mprotect((a), (l), (p))

static inline int pilot_ap_find_region(const PilotApProcMaps *maps,
                                       uint64_t addr,
                                       size_t len)
{
    if (!maps || !len || addr > UINT64_MAX - (uint64_t)len)
        return -1;
    for (uint32_t i = 0; i < maps->count; ++i) {
        const PilotApMapEntry *e = &maps->entries[i];
        if ((e->prot & 1u) && addr >= e->lo && addr <= e->hi &&
            (uint64_t)len <= (e->hi - addr)) {
            return (int)i;
        }
    }
    return -1;
}
#else
/* ---- Camera build ---- */
#include "pilot_ap_hook.h"
#include "pilot_mod_util.h"
#include "pilot_target_select.h"
#include "pilot_utils.h"

#include <sys/mman.h>

#define flex_load_maps(m) pilot_ap_load_maps(m)
#define flex_mprotect(a, l, p) mprotect((a), (l), (p))
#endif

/* ---------- Memory access primitives ----------
 * Every read/write of camera memory goes through these six wrappers, so the
 * host unit test can redirect them into a fake image instead of dereferencing
 * unmapped addresses. The camera build maps them onto atomic operations. */
#ifdef FLEX_EXPOSURE_HOST_TEST
uint8_t  flex_test_rd8(uint64_t addr);
uint32_t flex_test_rd32(uint64_t addr);
uint64_t flex_test_rd64(uint64_t addr);
void     flex_test_wr8(uint64_t addr, uint8_t val);
uint32_t flex_test_dec32(uint64_t addr);
uint32_t flex_test_inc32(uint64_t addr);
#define flex_rd8(a)     flex_test_rd8(a)
#define flex_rd32(a)    flex_test_rd32(a)
#define flex_rd64(a)    flex_test_rd64(a)
#define flex_wr8(a, v)  flex_test_wr8((a), (v))
#define flex_dec32(a)   flex_test_dec32(a)
#define flex_inc32(a)   flex_test_inc32(a)
#else
#define flex_rd8(a) \
    __atomic_load_n((const volatile uint8_t *)(uintptr_t)(a), __ATOMIC_ACQUIRE)
#define flex_rd32(a) \
    __atomic_load_n((const volatile uint32_t *)(uintptr_t)(a), __ATOMIC_ACQUIRE)
#define flex_rd64(a) \
    __atomic_load_n((const volatile uint64_t *)(uintptr_t)(a), __ATOMIC_ACQUIRE)
#define flex_wr8(a, v) \
    __atomic_store_n((volatile uint8_t *)(uintptr_t)(a), (uint8_t)(v), __ATOMIC_SEQ_CST)
#define flex_dec32(a) \
    __atomic_sub_fetch((volatile uint32_t *)(uintptr_t)(a), 1u, __ATOMIC_ACQ_REL)
#define flex_inc32(a) \
    __atomic_add_fetch((volatile uint32_t *)(uintptr_t)(a), 1u, __ATOMIC_ACQ_REL)
#endif

/* ---------- Target offsets (a6700 FW 2.00 only) ---------- */

/* Live std::unordered_map<u32 pid, u8 supported> used by the menu engine. */
#define FLEX_SUPPORT_MAP_OFF  0x138BD888ull
/* Live nested std::unordered_map<u32 pid, unordered_map<u32 enum, u8>>
 * controlling the 10 video custom key Av/Tv/ISO Auto/Manual options. */
#define FLEX_OPTION_MAP_OFF   0x138BD930ull
#define FLEX_OPTION_MAP2_OFF  0x138BD968ull

/* (a) .rodata model-availability & video custom key eligibility bytes.
 *     When guard_pid != 0, it must match the u32 immediately before `off`. */
typedef struct FlexRoSite {
    uint64_t off;
    uint32_t guard_pid;
} FlexRoSite;

static const FlexRoSite k_flex_ro_sites[FLEX_RO_SITE_COUNT] = {
    /* Video custom key bitmap / table entries (adjacent bytes, no u32 guard) */
    { 0x03773420ull, 0x0000u },
    { 0x03773421ull, 0x0000u },
    { 0x03773425ull, 0x0000u },
    { 0x03773540ull, 0x0000u },
    { 0x03773541ull, 0x0000u },
    { 0x03773545ull, 0x0000u },
    { 0x03773660ull, 0x0000u },
    { 0x03773661ull, 0x0000u },
    { 0x03773665ull, 0x0000u },
    /* 10 video custom keys x 3 enum options (0x0171, 0x0172, 0x0173) */
    { 0x03F06F84ull, 0x0171u },
    { 0x03F06F94ull, 0x0172u },
    { 0x03F06FA4ull, 0x0173u },
    { 0x03F0771Cull, 0x0171u },
    { 0x03F0772Cull, 0x0172u },
    { 0x03F0773Cull, 0x0173u },
    { 0x03F07EB4ull, 0x0171u },
    { 0x03F07EC4ull, 0x0172u },
    { 0x03F07ED4ull, 0x0173u },
    { 0x03F0B3DCull, 0x0171u },
    { 0x03F0B3ECull, 0x0172u },
    { 0x03F0B3FCull, 0x0173u },
    { 0x03F0BB74ull, 0x0171u },
    { 0x03F0BB84ull, 0x0172u },
    { 0x03F0BB94ull, 0x0173u },
    { 0x03F0C30Cull, 0x0171u },
    { 0x03F0C31Cull, 0x0172u },
    { 0x03F0C32Cull, 0x0173u },
    { 0x03F0CAA4ull, 0x0171u },
    { 0x03F0CAB4ull, 0x0172u },
    { 0x03F0CAC4ull, 0x0173u },
    { 0x03F0D9D4ull, 0x0171u },
    { 0x03F0D9E4ull, 0x0172u },
    { 0x03F0D9F4ull, 0x0173u },
    { 0x03F0E16Cull, 0x0171u },
    { 0x03F0E17Cull, 0x0172u },
    { 0x03F0E18Cull, 0x0173u },
    { 0x03F0F09Cull, 0x0171u },
    { 0x03F0F0ACull, 0x0172u },
    { 0x03F0F0BCull, 0x0173u },
    /* Core Flexible Exposure Mode group + Iris/Shutter/ISO Auto/Manual */
    { 0x03F172BCull, 0x0497u }, /* Flexible Exposure Mode (group) */
    { 0x03F173F4ull, 0x050Cu }, /* Iris        Auto/Manual */
    { 0x03F173FCull, 0x050Du }, /* Shutter     Auto/Manual */
    { 0x03F17404ull, 0x050Eu }, /* ISO         Auto/Manual */
};

/* (b) .data.rel.ro current-product menu permission bytes (uint8). */
static const uint64_t k_flex_menu_vaddrs[FLEX_MENU_SITE_COUNT] = {
    0x04BE5EDAu,
    0x04BEBF82ull,
    0x04BEC022ull,
    0x04C27010ull,
    0x04C3021Au,
    0x04C302BAull,
    0x04C3B5BAull,
    0x04C3B65Aull,
    0x04C3B79Aull,
    0x04C3B83Aull,
    0x04C49ADAu,
    0x04C5910Au,
    0x04C61DDAull,
};

static const uint32_t k_flex_pids[FLEX_PID_COUNT] = {
    0x0497u, 0x050Cu, 0x050Du, 0x050Eu
};

static const FlexOptSite k_flex_opt_sites[FLEX_OPT_SITE_COUNT] = {
    { 0x0613u, 0x0171u }, { 0x0613u, 0x0172u }, { 0x0613u, 0x0173u },
    { 0x0614u, 0x0171u }, { 0x0614u, 0x0172u }, { 0x0614u, 0x0173u },
    { 0x0615u, 0x0171u }, { 0x0615u, 0x0172u }, { 0x0615u, 0x0173u },
    { 0x061Cu, 0x0171u }, { 0x061Cu, 0x0172u }, { 0x061Cu, 0x0173u },
    { 0x061Du, 0x0171u }, { 0x061Du, 0x0172u }, { 0x061Du, 0x0173u },
    { 0x061Eu, 0x0171u }, { 0x061Eu, 0x0172u }, { 0x061Eu, 0x0173u },
    { 0x061Fu, 0x0171u }, { 0x061Fu, 0x0172u }, { 0x061Fu, 0x0173u },
    { 0x0621u, 0x0171u }, { 0x0621u, 0x0172u }, { 0x0621u, 0x0173u },
    { 0x0622u, 0x0171u }, { 0x0622u, 0x0172u }, { 0x0622u, 0x0173u },
    { 0x0624u, 0x0171u }, { 0x0624u, 0x0172u }, { 0x0624u, 0x0173u },
};

/* (c) prohibition counter / availability flag pairs, with the .data.rel.ro
 *     descriptor slot that must point at the flag address. */
static const FlexPairSite k_flex_pairs[FLEX_PAIR_COUNT] = {
    { 0x0497u, 0x08CF64B8ull, 0x08D370DCull, 0x048DA860ull },
    { 0x0497u, 0x08CFA924ull, 0x08D370DDull, 0x048DA870ull },
    { 0x0497u, 0x08CFA928ull, 0x08D370DEull, 0x048DA878ull },
    { 0x0497u, 0x08CFA92Cull, 0x08D370DFull, 0x048DA880ull },
    { 0x050Cu, 0x08CF72C8ull, 0x08D37A60ull, 0x048CF9B0ull },
    { 0x050Cu, 0x08D02A30ull, 0x08D37A61ull, 0x048CF9C0ull },
    { 0x050Cu, 0x08D02A34ull, 0x08D37A62ull, 0x048CF9C8ull },
    { 0x050Cu, 0x08D02A38ull, 0x08D37A63ull, 0x048CF9D0ull },
    { 0x050Du, 0x08CF72D8ull, 0x08D37A70ull, 0x048DB660ull },
    { 0x050Du, 0x08D02A6Cull, 0x08D37A71ull, 0x048DB670ull },
    { 0x050Du, 0x08D02A70ull, 0x08D37A72ull, 0x048DB678ull },
    { 0x050Du, 0x08D02A74ull, 0x08D37A73ull, 0x048DB680ull },
    { 0x050Eu, 0x08CF72F0ull, 0x08D37A80ull, 0x048BF7E0ull },
    { 0x050Eu, 0x08D02AC8ull, 0x08D37A81ull, 0x048BF7F0ull },
    { 0x050Eu, 0x08D02ACCull, 0x08D37A82ull, 0x048BF7F8ull },
    { 0x050Eu, 0x08D02AD0ull, 0x08D37A83ull, 0x048BF800ull },
};

/* ---------- Runtime state (owned by this module, RAM only) ---------- */

typedef struct FlexRuntime {
    int      applied;
    uint64_t base;
    uint64_t support_sites[FLEX_PID_COUNT];
    uint64_t opt_sites[FLEX_OPT_SITE_COUNT];
    uint8_t  ro_orig[FLEX_RO_SITE_COUNT];
    uint8_t  menu_orig[FLEX_MENU_SITE_COUNT];
    uint32_t pair_orig_count[FLEX_PAIR_COUNT];
    uint8_t  pair_orig_flag[FLEX_PAIR_COUNT];
} FlexRuntime;

static FlexRuntime g_flex;

/* ---------- Low-level helpers ---------- */

static int is_rw_data(const PilotApProcMaps *maps, uint64_t addr, size_t len)
{
    int idx = pilot_ap_find_region(maps, addr, len);
    if (idx < 0)
        return 0;
    return (maps->entries[idx].prot & 0x3u) == 0x3u; /* R + W */
}

/* Write exactly ONE byte, temporarily adding PROT_WRITE and never dropping
 * PROT_EXEC on a live RX page. Single byte on purpose: the neighbouring byte
 * belongs to a different permission flag and must never be touched. */
static int write_prot_byte(const PilotApProcMaps *maps, uint64_t addr, uint8_t val)
{
    int idx = pilot_ap_find_region(maps, addr, 1u);
    if (idx < 0)
        return 0;
    uint8_t orig_prot = maps->entries[idx].prot;
    int restore = 0;
    if ((orig_prot & 0x2u) == 0u) {
        int want_prot = PROT_READ | PROT_WRITE | ((orig_prot & 0x4u) ? PROT_EXEC : 0);
        uint64_t page = addr & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        if (flex_mprotect((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE, want_prot) != 0)
            return 0;
        restore = 1;
    }
    flex_wr8(addr, val);
    if (restore) {
        int rest_prot = ((orig_prot & 0x1u) ? PROT_READ : 0) | ((orig_prot & 0x4u) ? PROT_EXEC : 0);
        uint64_t page = addr & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        (void)flex_mprotect((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE, rest_prot);
    }
    return 1;
}

/* Walk the libstdc++ unordered_map bucket list and return the node for `key`.
 * A node is { next, prev, key@+8, value@+12 } with 8-byte alignment. */
static int umap_find(const PilotApProcMaps *maps, uint64_t root, uint32_t key, uint64_t *answer)
{
    *answer = 0;
    if (pilot_ap_find_region(maps, root, 16u) < 0)
        return 0;
    uint64_t table = flex_rd64(root);
    uint64_t n = flex_rd64(root + 8ull);
    if (!n || n > 65536ull || !table)
        return 0;
    uint64_t bucket = (uint64_t)key % n;
    if (table > UINT64_MAX - bucket * 8ull)
        return 0;
    uint64_t at = table + bucket * 8ull;
    if (pilot_ap_find_region(maps, at, 8u) < 0)
        return 0;
    uint64_t pred = flex_rd64(at);
    if (!pred)
        return 1; /* empty bucket: key absent, not an error */
    if (pilot_ap_find_region(maps, pred, 8u) < 0)
        return 0;
    uint64_t node = flex_rd64(pred);
    for (uint32_t step = 0; step < 32u && node; ++step) {
        if (pilot_ap_find_region(maps, node, 16u) < 0)
            return 0;
        uint32_t actual = (uint32_t)flex_rd32(node + 8ull);
        if ((uint64_t)actual % n != bucket)
            return 1; /* chain left this bucket */
        if (actual == key) {
            *answer = node;
            return 1;
        }
        node = flex_rd64(node);
    }
    return node == 0u;
}

/* ---------- Verification ---------- */

static int verify_static_sites(const PilotApProcMaps *maps, uint64_t base)
{
    for (uint32_t i = 0; i < FLEX_RO_SITE_COUNT; ++i) {
        uint64_t v_addr = base + k_flex_ro_sites[i].off;
        if (pilot_ap_find_region(maps, v_addr, 1u) < 0)
            return 0;
        if (k_flex_ro_sites[i].guard_pid != 0u) {
            uint64_t g_addr = v_addr - 4ull;
            if (pilot_ap_find_region(maps, g_addr, 4u) < 0)
                return 0;
            if ((uint32_t)flex_rd32(g_addr) != k_flex_ro_sites[i].guard_pid)
                return 0;
        }
        if ((uint8_t)flex_rd8(v_addr) > 1u)
            return 0;
    }
    for (uint32_t i = 0; i < FLEX_MENU_SITE_COUNT; ++i) {
        uint64_t m_addr = base + k_flex_menu_vaddrs[i];
        if (pilot_ap_find_region(maps, m_addr, 1u) < 0)
            return 0;
        if ((uint8_t)flex_rd8(m_addr) > 1u)
            return 0;
    }
    return 1;
}

static int find_support_sites(const PilotApProcMaps *maps, uint64_t base,
                              uint64_t out_sites[FLEX_PID_COUNT],
                              uint64_t out_opts[FLEX_OPT_SITE_COUNT])
{
    for (uint32_t i = 0; i < FLEX_PID_COUNT; ++i) {
        uint64_t node = 0;
        if (!umap_find(maps, base + FLEX_SUPPORT_MAP_OFF, k_flex_pids[i], &node) ||
            !node || !is_rw_data(maps, node + 12ull, 1u)) {
            return 0;
        }
        if (flex_rd8(node + 12ull) > 1u)
            return 0;
        out_sites[i] = node + 12ull;
    }
    for (uint32_t i = 0; i < FLEX_OPT_SITE_COUNT; ++i) {
        uint64_t outer = 0, inner = 0;
        if (umap_find(maps, base + FLEX_OPTION_MAP_OFF, k_flex_opt_sites[i].pid, &outer) &&
            outer && pilot_ap_find_region(maps, outer, 32u) >= 0) {
            (void)umap_find(maps, outer + 16ull, k_flex_opt_sites[i].enum_val, &inner);
        }
        if (!inner &&
            umap_find(maps, base + FLEX_OPTION_MAP2_OFF, k_flex_opt_sites[i].pid, &outer) &&
            outer && pilot_ap_find_region(maps, outer, 32u) >= 0) {
            (void)umap_find(maps, outer + 16ull, k_flex_opt_sites[i].enum_val, &inner);
        }
        if (!inner || !is_rw_data(maps, inner + 12ull, 1u))
            return 0;
        if (flex_rd8(inner + 12ull) > 1u)
            return 0;
        out_opts[i] = inner + 12ull;
    }
    return 1;
}

/* Descriptor slot must hold the relocated address of the availability flag. */
static int verify_pairs(const PilotApProcMaps *maps, uint64_t base)
{
    for (uint32_t i = 0; i < FLEX_PAIR_COUNT; ++i) {
        const FlexPairSite *p = &k_flex_pairs[i];
        uint64_t cnt = base + p->counter_off;
        uint64_t flg = base + p->flag_off;
        uint64_t slot = base + p->slot_off;
        if (!is_rw_data(maps, cnt, 4u) || !is_rw_data(maps, flg, 1u) ||
            pilot_ap_find_region(maps, slot, 8u) < 0) {
            return 0;
        }
        if (flex_rd64(slot) != flg)
            return 0;
        if (flex_rd32(cnt) > FLEX_COUNTER_MAX)
            return 0;
        if (flex_rd8(flg) > 1u)
            return 0;
    }
    return 1;
}

/* Count how many of the static + support sites are already in the unlocked
 * state. Used for idempotency and status reporting. */
static void count_states(const PilotApProcMaps *maps, uint64_t base,
                         const uint64_t sup[FLEX_PID_COUNT],
                         const uint64_t opt[FLEX_OPT_SITE_COUNT],
                         uint32_t *on_hits, uint32_t *off_hits)
{
    *on_hits = 0;
    *off_hits = 0;
    for (uint32_t i = 0; i < FLEX_RO_SITE_COUNT; ++i) {
        if (flex_rd8(base + k_flex_ro_sites[i].off) == 1u) (*on_hits)++; else (*off_hits)++;
    }
    for (uint32_t i = 0; i < FLEX_PID_COUNT; ++i) {
        if (flex_rd8(sup[i]) == 1u) (*on_hits)++; else (*off_hits)++;
    }
    for (uint32_t i = 0; i < FLEX_OPT_SITE_COUNT; ++i) {
        if (flex_rd8(opt[i]) == 1u) (*on_hits)++; else (*off_hits)++;
    }
    for (uint32_t i = 0; i < FLEX_MENU_SITE_COUNT; ++i) {
        if (flex_rd8(base + k_flex_menu_vaddrs[i]) == 1u) (*on_hits)++; else (*off_hits)++;
    }
    (void)maps;
}

#define FLEX_STATIC_TOTAL (FLEX_RO_SITE_COUNT + FLEX_PID_COUNT + FLEX_OPT_SITE_COUNT + FLEX_MENU_SITE_COUNT)

/* ---------- Offset table accessors (used by the host unit test) ---------- */

const FlexPairSite *flex_exposure_pair_sites(void)
{
    return k_flex_pairs;
}

const FlexOptSite *flex_exposure_opt_sites(void)
{
    return k_flex_opt_sites;
}

uint64_t flex_exposure_menu_site(uint32_t index)
{
    return (index < FLEX_MENU_SITE_COUNT) ? k_flex_menu_vaddrs[index] : 0u;
}

uint32_t flex_exposure_ro_guard_pid(uint32_t index)
{
    return (index < FLEX_RO_SITE_COUNT) ? k_flex_ro_sites[index].guard_pid : 0u;
}

uint64_t flex_exposure_ro_site(uint32_t index)
{
    return (index < FLEX_RO_SITE_COUNT) ? k_flex_ro_sites[index].off : 0u;
}

uint32_t flex_exposure_pid(uint32_t index)
{
    return (index < FLEX_PID_COUNT) ? k_flex_pids[index] : 0u;
}

uint64_t flex_exposure_support_map_off(void)
{
    return FLEX_SUPPORT_MAP_OFF;
}

uint64_t flex_exposure_option_map_off(void)
{
    return FLEX_OPTION_MAP_OFF;
}

uint64_t flex_exposure_option_map2_off(void)
{
    return FLEX_OPTION_MAP2_OFF;
}

/* ---------- Public tool interface ---------- */

PilotFlexState flex_exposure_status(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    PilotApProcMaps maps;
    if (!flex_load_maps(&maps) || !maps.appfw_base) {
        snprintf(detail, detail_cap, "no_appfw_map");
        return PILOT_FLEX_STATE_UNAVAIL;
    }
    uint64_t base = maps.appfw_base;
    if (!verify_static_sites(&maps, base)) {
        snprintf(detail, detail_cap, "static_guard_mismatch");
        return PILOT_FLEX_STATE_CONFLICT;
    }
    uint64_t sup[FLEX_PID_COUNT] = {0};
    uint64_t opt[FLEX_OPT_SITE_COUNT] = {0};
    if (!find_support_sites(&maps, base, sup, opt)) {
        snprintf(detail, detail_cap, "umap_not_ready");
        return PILOT_FLEX_STATE_UNAVAIL;
    }
    if (!verify_pairs(&maps, base)) {
        snprintf(detail, detail_cap, "pair_guard_mismatch");
        return PILOT_FLEX_STATE_CONFLICT;
    }

    uint32_t on_hits = 0, off_hits = 0;
    count_states(&maps, base, sup, opt, &on_hits, &off_hits);
    if (on_hits == FLEX_STATIC_TOTAL) {
        snprintf(detail, detail_cap, g_flex.applied ? "applied" : "prepatched");
        return g_flex.applied ? PILOT_FLEX_STATE_APPLIED : PILOT_FLEX_STATE_PREPATCHED;
    }
    if (off_hits == FLEX_STATIC_TOTAL && !g_flex.applied) {
        snprintf(detail, detail_cap, "stock");
        return PILOT_FLEX_STATE_ORIGINAL;
    }
    snprintf(detail, detail_cap, "partial(on=%u,off=%u)", on_hits, off_hits);
    return PILOT_FLEX_STATE_CONFLICT;
}

/* Undo every write made by a partially completed apply(), so a mid-way failure
 * leaves the camera bit-for-bit identical to stock. */
static void rollback_partial(const PilotApProcMaps *maps, uint64_t base,
                             uint32_t pairs_done, uint32_t ro_done,
                             uint32_t menu_done, int support_done)
{
    for (uint32_t i = menu_done; i > 0u; --i)
        (void)write_prot_byte(maps, base + k_flex_menu_vaddrs[i - 1u], g_flex.menu_orig[i - 1u]);
    for (uint32_t i = ro_done; i > 0u; --i)
        (void)write_prot_byte(maps, base + k_flex_ro_sites[i - 1u].off, g_flex.ro_orig[i - 1u]);
    if (support_done) {
        for (uint32_t i = 0; i < FLEX_OPT_SITE_COUNT; ++i)
            flex_wr8(g_flex.opt_sites[i], 0u);
        for (uint32_t i = 0; i < FLEX_PID_COUNT; ++i)
            flex_wr8(g_flex.support_sites[i], 0u);
    }
    for (uint32_t i = pairs_done; i > 0u; --i) {
        flex_inc32(base + k_flex_pairs[i - 1u].counter_off);
        flex_wr8(base + k_flex_pairs[i - 1u].flag_off, g_flex.pair_orig_flag[i - 1u]);
    }
}

int flex_exposure_apply(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    if (g_flex.applied) {
        snprintf(detail, detail_cap, "already_applied");
        return 1;
    }

    PilotApProcMaps maps;
    if (!flex_load_maps(&maps) || !maps.appfw_base) {
        snprintf(detail, detail_cap, "no_appfw_map");
        return 0;
    }
    uint64_t base = maps.appfw_base;
    if (!verify_static_sites(&maps, base)) {
        snprintf(detail, detail_cap, "static_guard_mismatch");
        return 0;
    }

    uint64_t sup[FLEX_PID_COUNT] = {0};
    uint64_t opt[FLEX_OPT_SITE_COUNT] = {0};
    if (!find_support_sites(&maps, base, sup, opt)) {
        snprintf(detail, detail_cap, "umap_not_ready");
        return 0;
    }
    if (!verify_pairs(&maps, base)) {
        snprintf(detail, detail_cap, "pair_guard_mismatch");
        return 0;
    }

    uint32_t on_hits = 0, off_hits = 0;
    count_states(&maps, base, sup, opt, &on_hits, &off_hits);
    if (on_hits == FLEX_STATIC_TOTAL) {
        snprintf(detail, detail_cap, "already_prepatched");
        return 1;
    }
    if (off_hits != FLEX_STATIC_TOTAL) {
        snprintf(detail, detail_cap, "partial(on=%u,off=%u)", on_hits, off_hits);
        return 0;
    }

    /* Snapshot every original value before the first write, so rollback is
     * always possible regardless of where a later step fails. */
    for (uint32_t i = 0; i < FLEX_RO_SITE_COUNT; ++i)
        g_flex.ro_orig[i] = flex_rd8(base + k_flex_ro_sites[i].off);
    for (uint32_t i = 0; i < FLEX_MENU_SITE_COUNT; ++i)
        g_flex.menu_orig[i] = flex_rd8(base + k_flex_menu_vaddrs[i]);
    for (uint32_t i = 0; i < FLEX_PID_COUNT; ++i)
        g_flex.support_sites[i] = sup[i];
    for (uint32_t i = 0; i < FLEX_OPT_SITE_COUNT; ++i)
        g_flex.opt_sites[i] = opt[i];

    /* 1. Safe decrement-by-1 on prohibition counters; clear the availability
     *    flag only when the counter reaches zero so that other modes' own
     *    exclusions are preserved (no underflow in exclusion_manager). */
    uint32_t pairs_done = 0;
    for (uint32_t i = 0; i < FLEX_PAIR_COUNT; ++i) {
        uint64_t c_addr = base + k_flex_pairs[i].counter_off;
        uint64_t f_addr = base + k_flex_pairs[i].flag_off;
        uint32_t orig_c = flex_rd32(c_addr);
        uint8_t  orig_f = flex_rd8(f_addr);
        if (orig_c > FLEX_COUNTER_MAX || orig_c == 0u) {
            rollback_partial(&maps, base, pairs_done, 0u, 0u, 0);
            snprintf(detail, detail_cap, "pair_precheck_failed(idx=%u,ctr=%u)", i, orig_c);
            return 0;
        }
        g_flex.pair_orig_count[i] = orig_c;
        g_flex.pair_orig_flag[i] = orig_f;
        uint32_t next_c = flex_dec32(c_addr);
        flex_wr8(f_addr, (uint8_t)(next_c != 0u));
        pairs_done++;
    }

    /* 2. Live support map bits + video custom key option bits -> 1. */
    for (uint32_t i = 0; i < FLEX_PID_COUNT; ++i)
        flex_wr8(sup[i], 1u);
    for (uint32_t i = 0; i < FLEX_OPT_SITE_COUNT; ++i)
        flex_wr8(opt[i], 1u);

    /* 3. .rodata model initializers & .data.rel.ro menu permission bytes. */
    uint32_t ro_done = 0;
    for (uint32_t i = 0; i < FLEX_RO_SITE_COUNT; ++i) {
        if (!write_prot_byte(&maps, base + k_flex_ro_sites[i].off, 1u)) {
            rollback_partial(&maps, base, pairs_done, ro_done, 0u, 1);
            snprintf(detail, detail_cap, "mprotect_ro_failed(idx=%u)", i);
            return 0;
        }
        ro_done++;
    }
    uint32_t menu_done = 0;
    for (uint32_t i = 0; i < FLEX_MENU_SITE_COUNT; ++i) {
        if (!write_prot_byte(&maps, base + k_flex_menu_vaddrs[i], 1u)) {
            rollback_partial(&maps, base, pairs_done, ro_done, menu_done, 1);
            snprintf(detail, detail_cap, "mprotect_relro_failed(idx=%u)", i);
            return 0;
        }
        menu_done++;
    }

    /* 4. Read back every static site. */
    for (uint32_t i = 0; i < FLEX_RO_SITE_COUNT; ++i) {
        if (flex_rd8(base + k_flex_ro_sites[i].off) != 1u) {
            rollback_partial(&maps, base, pairs_done, ro_done, menu_done, 1);
            snprintf(detail, detail_cap, "verify_ro_failed(idx=%u)", i);
            return 0;
        }
    }
    for (uint32_t i = 0; i < FLEX_MENU_SITE_COUNT; ++i) {
        if (flex_rd8(base + k_flex_menu_vaddrs[i]) != 1u) {
            rollback_partial(&maps, base, pairs_done, ro_done, menu_done, 1);
            snprintf(detail, detail_cap, "verify_menu_failed(idx=%u)", i);
            return 0;
        }
    }
    for (uint32_t i = 0; i < FLEX_PID_COUNT; ++i) {
        if (flex_rd8(sup[i]) != 1u) {
            rollback_partial(&maps, base, pairs_done, ro_done, menu_done, 1);
            snprintf(detail, detail_cap, "verify_support_failed(idx=%u)", i);
            return 0;
        }
    }
    for (uint32_t i = 0; i < FLEX_OPT_SITE_COUNT; ++i) {
        if (flex_rd8(opt[i]) != 1u) {
            rollback_partial(&maps, base, pairs_done, ro_done, menu_done, 1);
            snprintf(detail, detail_cap, "verify_opt_failed(idx=%u)", i);
            return 0;
        }
    }

    g_flex.base = base;
    g_flex.applied = 1;
    snprintf(detail, detail_cap, "ok(pairs=%u,opts=%u)",
             (unsigned)FLEX_PAIR_COUNT, (unsigned)FLEX_OPT_SITE_COUNT);
    return 1;
}

#ifndef FLEX_EXPOSURE_HOST_TEST
/* ILCE-6700 FW 2.00: switch Movie Exposure Mode (PID 0x497) back to PASM (0)
 * through the firmware's own model transaction while Flexible Exposure support
 * is still present, mirroring cine_ei_exit.h. */
#define FLEX_MODE_STATE_OFF  0x08D370D0ull /* shadow returned by 0x2F7621C */
#define FLEX_MODEL_CTOR_OFF  0x02D1B0BCull /* holder ctor (+16 = dtor)     */
#define FLEX_MODE_SETTER_OFF 0x02DB2E44ull /* transaction wrapper -> 0x2DB2ABC */

static int flex_request_pasm(const PilotApProcMaps *maps, uint64_t base)
{
    const uint64_t ctor = base + FLEX_MODEL_CTOR_OFF;
    const uint64_t setter = base + FLEX_MODE_SETTER_OFF;
    int c = pilot_ap_find_region(maps, ctor, 20u);
    int s = pilot_ap_find_region(maps, setter, 0x94u);
    if (c < 0 || s < 0 ||
        (maps->entries[c].prot & 0x5u) != 0x5u ||
        (maps->entries[s].prot & 0x5u) != 0x5u ||
        flex_rd32(ctor) != 0xF0030021u ||
        flex_rd32(ctor + 4ull) != 0x913D6021u ||
        flex_rd32(ctor + 16ull) != 0xD65F03C0u ||
        flex_rd32(setter) != 0xA9BA7BFDu ||
        flex_rd32(setter + 0x5Cull) != 0x97FFFF07u) {
        return 0;
    }

    typedef void (*HolderFn)(uint64_t *);
    typedef void (*ModeFn)(uint64_t *, uint32_t);
    uint64_t holder = 0;
    ((HolderFn)(uintptr_t)ctor)(&holder);
    ((ModeFn)(uintptr_t)setter)(&holder, 0u);
    ((HolderFn)(uintptr_t)(ctor + 16ull))(&holder);
    return 1;
}

static int flex_prepare_exit(const PilotApProcMaps *maps, uint64_t base,
                             char *detail, size_t detail_cap)
{
    const uint64_t addr = base + FLEX_MODE_STATE_OFF;
    if (!is_rw_data(maps, addr, 4u)) {
        snprintf(detail, detail_cap, "pasm_state_unavail");
        return 0;
    }
    uint32_t before = flex_rd32(addr);
    if (before == 0u) {
        snprintf(detail, detail_cap, "reverted(pasm=0->0)");
        return 1;
    }
    if (before > 1u) {
        snprintf(detail, detail_cap, "pasm_unknown(val=%u)", before);
        return 0;
    }
    if (!flex_request_pasm(maps, base)) {
        snprintf(detail, detail_cap, "pasm_api_mismatch");
        return 0;
    }
    uint32_t after = flex_rd32(addr);
    if (after != 0u) {
        snprintf(detail, detail_cap, "pasm_verify_failed(%u->%u)", before, after);
        return 0;
    }
    snprintf(detail, detail_cap, "reverted(pasm=%u->%u)", before, after);
    return 1;
}
#endif /* !FLEX_EXPOSURE_HOST_TEST */

int flex_exposure_revert(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    if (!g_flex.applied) {
        char tmp[64];
        PilotFlexState st = flex_exposure_status(api, tmp, sizeof(tmp));
        if (st == PILOT_FLEX_STATE_ORIGINAL) {
            snprintf(detail, detail_cap, "already_stock");
            return 1;
        }
        snprintf(detail, detail_cap, "not_owned_by_ram_patch");
        return 0;
    }

    PilotApProcMaps maps;
    if (!flex_load_maps(&maps) || !maps.appfw_base) {
        snprintf(detail, detail_cap, "no_appfw_map");
        return 0;
    }
    uint64_t base = g_flex.base;

    char exit_detail[96] = "reverted";
#ifndef FLEX_EXPOSURE_HOST_TEST
    if (!flex_prepare_exit(&maps, base, exit_detail, sizeof(exit_detail))) {
        snprintf(detail, detail_cap, "%s", exit_detail);
        return 0;
    }
#endif

    for (uint32_t i = 0; i < FLEX_MENU_SITE_COUNT; ++i)
        (void)write_prot_byte(&maps, base + k_flex_menu_vaddrs[i], g_flex.menu_orig[i]);
    for (uint32_t i = 0; i < FLEX_RO_SITE_COUNT; ++i)
        (void)write_prot_byte(&maps, base + k_flex_ro_sites[i].off, g_flex.ro_orig[i]);
    for (uint32_t i = 0; i < FLEX_OPT_SITE_COUNT; ++i)
        flex_wr8(g_flex.opt_sites[i], 0u);
    for (uint32_t i = 0; i < FLEX_PID_COUNT; ++i)
        flex_wr8(g_flex.support_sites[i], 0u);
    for (uint32_t i = FLEX_PAIR_COUNT; i > 0u; --i) {
        flex_inc32(base + k_flex_pairs[i - 1u].counter_off);
        flex_wr8(base + k_flex_pairs[i - 1u].flag_off, g_flex.pair_orig_flag[i - 1u]);
    }

    g_flex.applied = 0;
    snprintf(detail, detail_cap, "%s", exit_detail);
    return 1;
}

#ifndef FLEX_EXPOSURE_HOST_TEST
/* ------------------------------------------------------------------------
 * PilotUtils sub-tool descriptor
 *
 * The three entry points already match PilotUtilTool's function-pointer
 * types, so apply / revert bind directly. Only status needs a wrapper:
 * flex_exposure_status() returns PilotFlexState while the descriptor
 * expects PilotUtilState.
 *
 * The two enums use the same numeric values today, but the conversion is
 * written out explicitly and guarded by static assertions, so that changing
 * either enum without updating the other fails the build instead of
 * silently mis-reporting a state.
 * ------------------------------------------------------------------------ */
_Static_assert((int)PILOT_FLEX_STATE_ORIGINAL   == (int)PILOT_UTIL_STATE_ORIGINAL,
               "PilotFlexState / PilotUtilState ORIGINAL diverged");
_Static_assert((int)PILOT_FLEX_STATE_APPLIED    == (int)PILOT_UTIL_STATE_APPLIED,
               "PilotFlexState / PilotUtilState APPLIED diverged");
_Static_assert((int)PILOT_FLEX_STATE_PREPATCHED == (int)PILOT_UTIL_STATE_PREPATCHED,
               "PilotFlexState / PilotUtilState PREPATCHED diverged");
_Static_assert((int)PILOT_FLEX_STATE_CONFLICT   == (int)PILOT_UTIL_STATE_CONFLICT,
               "PilotFlexState / PilotUtilState CONFLICT diverged");
_Static_assert((int)PILOT_FLEX_STATE_UNAVAIL    == (int)PILOT_UTIL_STATE_UNAVAIL,
               "PilotFlexState / PilotUtilState UNAVAIL diverged");

static PilotUtilState flex_exposure_tool_status(const PilotApi *api,
                                                char *detail, size_t detail_cap)
{
    switch (flex_exposure_status(api, detail, detail_cap)) {
    case PILOT_FLEX_STATE_ORIGINAL:   return PILOT_UTIL_STATE_ORIGINAL;
    case PILOT_FLEX_STATE_APPLIED:    return PILOT_UTIL_STATE_APPLIED;
    case PILOT_FLEX_STATE_PREPATCHED: return PILOT_UTIL_STATE_PREPATCHED;
    case PILOT_FLEX_STATE_CONFLICT:   return PILOT_UTIL_STATE_CONFLICT;
    case PILOT_FLEX_STATE_UNAVAIL:    return PILOT_UTIL_STATE_UNAVAIL;
    }
    /* Unreachable for a valid enum value; report the safest state rather
     * than an out-of-range value. */
    return PILOT_UTIL_STATE_UNAVAIL;
}

const PilotUtilTool g_util_flex_exposure = {
    .id     = "flex_exposure",
    .apply  = flex_exposure_apply,
    .revert = flex_exposure_revert,
    .status = flex_exposure_tool_status,
};
#endif /* !FLEX_EXPOSURE_HOST_TEST */
