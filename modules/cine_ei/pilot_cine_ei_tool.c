/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Cine EI / Cine EI Quick research (ILCE-6700 FW 2.00 offsets and unlock model):
 *   - https://github.com/xyzhangxin/sony-a6700-powerful     (GPL-3.0-only)
 *       upstream a6700-2.00.json, the original offset source
 *   - https://github.com/Mehanna98/Project-Wildcard-a6700   (GPL-3.0)
 *   - https://github.com/Mehanna98/sony-a6700-open-gate      (GPL-3.0)
 */
/* Pilot: Cine EI / Cine EI Quick (ILCE-6700 FW 2.00)
 *
 * Unlocks the FX30 Cine EI and Cine EI Quick entries in the Log Shooting menu,
 * the Base ISO / Exposure Index panels behind them, and the HIGH Base ISO
 * calculation anchor. The a6700 firmware already implements the whole imaging
 * pipeline; it is only marked unsupported for this body.
 *
 * 100% runtime RAM patching: no flash writes to /usr/lib/appFw.so,
 * /cp/cpapp-b.bin, WBI or /setting/ are performed *by this module*.
 *
 * ---------------------------------------------------------------------------
 * NOT battery-pull safe, unlike flex_exposure
 * ---------------------------------------------------------------------------
 * The stock set_log_shooting() setter natively accepts and persists Log mode
 * 2 (Cine EI Quick) / 3 (Cine EI) to flash. Once the user picks Cine EI in the
 * camera menu, that choice survives a battery pull. Disabling this module then
 * leaves the body in Cine EI with a locked EI panel and an unpatched HIGH Base
 * ISO anchor, which can black-screen on HIGH base 2500. The user must switch
 * Log Shooting back to Off / Flexible ISO *before* disabling. See README.md.
 *
 * Patch groups, applied strictly in Layer 1 -> Layer 2 -> Layer 3 order and
 * verified byte-for-byte before a single write:
 *   Layer 1  8 x .rodata capability bytes + 6 x .rodata compiled defaults
 *            + 2 x Step-2 value-map support bits
 *   Layer 2  51 x .data.rel.ro menu permission bytes (single byte each)
 *            + 5 x pid support bits + 58 active prohibition counter/flag pairs
 *   Layer 3  3 x Step-3 HIGH Base ISO anchor u32 (26 -> 19)
 *            + 6 x live compiled defaults + 5 x shadow defaults
 *            + 16 x mode profile / reload structs + 8 x EI / Latitude records
 *   Code     9 x R-X instruction rewrites (Steps 4, 5, 6), written LAST
 *
 * Layer 3 (PRM 0x2bd) is verified but deliberately never written: injecting
 * boot-time FX30 exclusion rules mid-boot without their boot-time +1 counter
 * increments underflows exclusion_manager.cpp:1599.
 *
 * Every original value is snapshotted before the first write, so a failure at
 * any step rolls the whole patch back and leaves the body bit-for-bit as found.
 */

#define _GNU_SOURCE
#include "pilot_cine_ei.h"

#include <stdio.h>
#include <string.h>

#ifdef CINE_EI_HOST_TEST
/* ---- Host unit test build ------------------------------------------------
 * The camera SDK headers pull in <sys/mman.h>, <pthread.h> and <unistd.h>,
 * which do not exist on a Windows host. The patch logic below only needs the
 * /proc/self/maps parser and the region lookup, so the test provides the two
 * functions plus an mprotect stub and the exact same struct layout. Anything
 * that changes the real SDK struct must be mirrored in tests/test_cine_ei.c.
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

int cine_test_load_maps(PilotApProcMaps *maps);
int cine_test_mprotect(void *addr, size_t len, int prot);
void cine_test_flush_icache(uint64_t addr, size_t len);

#define cine_load_maps(m)      cine_test_load_maps(m)
#define cine_mprotect(a, l, p) cine_test_mprotect((a), (l), (p))
#define cine_flush_icache(a,l) cine_test_flush_icache((a), (l))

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

#include <sys/mman.h>

#define cine_load_maps(m)      pilot_ap_load_maps(m)
#define cine_mprotect(a, l, p) mprotect((a), (l), (p))
#define cine_flush_icache(a,l) pilot_ap_flush_icache((a), (l))
#endif

/* ---------- Memory access primitives ----------
 * Every read/write of camera memory goes through these wrappers, so the host
 * unit test can redirect them into a fake image instead of dereferencing
 * unmapped addresses. The camera build maps them onto atomic operations. */
#ifdef CINE_EI_HOST_TEST
uint8_t  cine_test_rd8(uint64_t addr);
uint32_t cine_test_rd32(uint64_t addr);
uint64_t cine_test_rd64(uint64_t addr);
void     cine_test_wr8(uint64_t addr, uint8_t val);
void     cine_test_wr32(uint64_t addr, uint32_t val);
uint32_t cine_test_dec32(uint64_t addr);
uint32_t cine_test_inc32(uint64_t addr);
int      cine_test_cas32(uint64_t addr, uint32_t expected, uint32_t replacement);
void     cine_test_wr_bytes(uint64_t addr, const uint8_t *src, uint32_t len);
#define cine_rd8(a)     cine_test_rd8(a)
#define cine_rd32(a)    cine_test_rd32(a)
#define cine_rd64(a)    cine_test_rd64(a)
#define cine_wr8(a, v)  cine_test_wr8((a), (v))
#define cine_wr32(a, v) cine_test_wr32((a), (v))
#define cine_dec32(a)   cine_test_dec32(a)
#define cine_inc32(a)   cine_test_inc32(a)
#define cine_cas32(a, e, r) cine_test_cas32((a), (e), (r))
#define cine_wr_bytes(a, s, l) cine_test_wr_bytes((a), (s), (l))
#else
#define cine_rd8(a) \
    __atomic_load_n((const volatile uint8_t *)(uintptr_t)(a), __ATOMIC_ACQUIRE)
#define cine_rd32(a) \
    __atomic_load_n((const volatile uint32_t *)(uintptr_t)(a), __ATOMIC_ACQUIRE)
#define cine_rd64(a) \
    __atomic_load_n((const volatile uint64_t *)(uintptr_t)(a), __ATOMIC_ACQUIRE)
#define cine_wr8(a, v) \
    __atomic_store_n((volatile uint8_t *)(uintptr_t)(a), (uint8_t)(v), __ATOMIC_SEQ_CST)
#define cine_wr32(a, v) \
    __atomic_store_n((volatile uint32_t *)(uintptr_t)(a), (uint32_t)(v), __ATOMIC_SEQ_CST)
#define cine_dec32(a) __atomic_sub_fetch((volatile uint32_t *)(uintptr_t)(a), 1u, __ATOMIC_ACQ_REL)
#define cine_inc32(a) __atomic_add_fetch((volatile uint32_t *)(uintptr_t)(a), 1u, __ATOMIC_ACQ_REL)
#define cine_cas32(a, e, r)                                                     \
    ({                                                                          \
        uint32_t cine_exp_ = (uint32_t)(e);                                     \
        __atomic_compare_exchange_n((volatile uint32_t *)(uintptr_t)(a),        \
                                    &cine_exp_, (uint32_t)(r), 0,               \
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);        \
    })
#define cine_wr_bytes(a, s, l)                                                  \
    do {                                                                        \
        volatile uint8_t *cine_dst_ = (volatile uint8_t *)(uintptr_t)(a);        \
        for (uint32_t cine_i_ = 0; cine_i_ < (uint32_t)(l); ++cine_i_)          \
            __atomic_store_n(&cine_dst_[cine_i_], (uint8_t)(s)[cine_i_],        \
                             __ATOMIC_SEQ_CST);                                 \
    } while (0)
#endif

/* ---------- Runtime state (owned by this module, RAM only) ---------- */

typedef struct CineRuntime {
    int      applied;
    uint64_t base;

    /* Live support-map sites, resolved at apply time (heap nodes). */
    uint64_t l1_sites[CINE_L1_PID_COUNT];
    uint64_t l2_sites[CINE_L2_COUNT];

    /* Live compiled-defaults nodes (6) and the shadow defaults pointer. */
    uint64_t defmap_nodes[CINE_DEFMAP_COUNT];
    uint64_t defobj_ptr;

    /* Snapshot of every value this module may write, for exact rollback. */
    uint8_t  byte_orig[CINE_BYTE_PATCH_COUNT][CINE_PATCH_MAX_LEN];
    uint8_t  l1_orig[CINE_L1_PID_COUNT];
    uint8_t  l2_orig[CINE_L2_COUNT];
    uint32_t pair_orig_count[CINE_PAIR_COUNT];
    uint8_t  pair_orig_flag[CINE_PAIR_COUNT];
    uint8_t  pair_touched[CINE_PAIR_COUNT]; /* 1 = this module decremented it */
    uint32_t step3_orig[CINE_STEP3_COUNT];
    uint32_t defmap_orig[CINE_DEFMAP_COUNT];
    uint8_t  defmap_valid[CINE_DEFMAP_COUNT];

    /* Clamp targets are conditional, so record exactly what was rewritten. */
    uint32_t defobj_orig[CINE_DEFOBJ_COUNT];
    uint8_t  defobj_written[CINE_DEFOBJ_COUNT];
    uint32_t profile_orig[CINE_PROFILE_TOTAL][CINE_CLAMP_COUNT];
    uint8_t  profile_written[CINE_PROFILE_TOTAL][CINE_CLAMP_COUNT];
    uint32_t ei_rec_orig[CINE_EI_REC_COUNT][2];
    uint8_t  ei_rec_written[CINE_EI_REC_COUNT][2];
} CineRuntime;

static CineRuntime g_cine;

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
        if (cine_mprotect((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE, want_prot) != 0)
            return 0;
        restore = 1;
    }
    cine_wr8(addr, val);
    if (restore) {
        int rest_prot = ((orig_prot & 0x1u) ? PROT_READ : 0) | ((orig_prot & 0x4u) ? PROT_EXEC : 0);
        uint64_t page = addr & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        (void)cine_mprotect((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE, rest_prot);
    }
    return 1;
}

/* Write a u32 into a data page. */
static int write_prot_u32(const PilotApProcMaps *maps, uint64_t addr, uint32_t val)
{
    int idx = pilot_ap_find_region(maps, addr, 4u);
    if (idx < 0)
        return 0;
    uint8_t orig_prot = maps->entries[idx].prot;
    int restore = 0;
    if ((orig_prot & 0x2u) == 0u) {
        int want_prot = PROT_READ | PROT_WRITE | ((orig_prot & 0x4u) ? PROT_EXEC : 0);
        uint64_t page = addr & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        if (cine_mprotect((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE, want_prot) != 0)
            return 0;
        restore = 1;
    }
    cine_wr32(addr, val);
    if (restore) {
        int rest_prot = ((orig_prot & 0x1u) ? PROT_READ : 0) | ((orig_prot & 0x4u) ? PROT_EXEC : 0);
        uint64_t page = addr & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        (void)cine_mprotect((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE, rest_prot);
    }
    return 1;
}

/* Rewrite instructions inside a live R-X page.
 *
 * `expected` is the preimage the caller has already verified. A 4-byte site is
 * replaced with a single compare-and-swap, so no other thread can observe a torn
 * instruction and a concurrent writer cannot be clobbered. The 20-byte Step-5
 * site cannot be swapped atomically; it is written byte by byte, and because
 * all nine code sites sit inside a single page each, the temporary RWX window
 * never spans two pages.
 *
 * PROT_EXEC is never dropped while the page is writable, so threads already
 * executing inside it keep running. */
static int write_code_bytes(const PilotApProcMaps *maps, uint64_t addr,
                            const uint8_t *expected, const uint8_t *src, uint32_t len)
{
    if (!len || len > CINE_PATCH_MAX_LEN || !expected || !src)
        return 0;
    int idx = pilot_ap_find_region(maps, addr, (size_t)len);
    if (idx < 0)
        return 0;
    uint8_t orig_prot = maps->entries[idx].prot;
    if ((orig_prot & 0x4u) == 0u)
        return 0; /* refuse: this is not an executable page */

    uint64_t page = addr & ~(PILOT_AP_PAGE_SIZE - 1ULL);
    int want_prot = PROT_READ | PROT_WRITE | PROT_EXEC;
    if (cine_mprotect((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE, want_prot) != 0)
        return 0;

    int ok = 1;
    if (len == 4u && (addr & 3u) == 0u) {
        uint32_t exp_w = (uint32_t)expected[0] | ((uint32_t)expected[1] << 8) |
                         ((uint32_t)expected[2] << 16) | ((uint32_t)expected[3] << 24);
        uint32_t want = (uint32_t)src[0] | ((uint32_t)src[1] << 8) |
                        ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
        if (exp_w == want) {
            /* Already in the target state (idempotent re-apply). */
        } else if (!cine_cas32(addr, exp_w, want)) {
            /* The page changed between the caller's check and this write. */
            ok = 0;
        } else if (cine_rd32(addr) != want) {
            ok = 0;
        }
    } else {
        int already = 1;
        for (uint32_t i = 0; i < len; ++i) {
            if (cine_rd8(addr + i) != src[i]) {
                already = 0;
                break;
            }
        }
        if (!already) {
            /* Re-check the preimage: a torn concurrent write must not be
             * silently overwritten. */
            for (uint32_t i = 0; i < len; ++i) {
                uint8_t cur = cine_rd8(addr + i);
                if (cur != expected[i] && cur != src[i]) {
                    ok = 0;
                    break;
                }
            }
            if (ok) {
                cine_wr_bytes(addr, src, len);
                for (uint32_t i = 0; i < len; ++i) {
                    if (cine_rd8(addr + i) != src[i]) {
                        ok = 0;
                        break;
                    }
                }
            }
        }
    }

    cine_flush_icache(addr, (size_t)len);

    int rest_prot = ((orig_prot & 0x1u) ? PROT_READ : 0) |
                    ((orig_prot & 0x4u) ? PROT_EXEC : 0);
    int restored = (cine_mprotect((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE, rest_prot) == 0);
    return ok && restored;
}

/* Walk a libstdc++ unordered_map bucket list and return the node for `key`.
 * A node is { next, key@+8, value@+12 } with 8-byte alignment. */
static int umap_find(const PilotApProcMaps *maps, uint64_t root, uint32_t key, uint64_t *answer)
{
    *answer = 0;
    if (pilot_ap_find_region(maps, root, 16u) < 0)
        return 0;
    uint64_t table = cine_rd64(root);
    uint64_t n = cine_rd64(root + 8ull);
    if (!n || n > 65536ull || !table)
        return 0;
    uint64_t bucket = (uint64_t)key % n;
    if (table > UINT64_MAX - bucket * 8ull)
        return 0;
    uint64_t at = table + bucket * 8ull;
    if (pilot_ap_find_region(maps, at, 8u) < 0)
        return 0;
    uint64_t pred = cine_rd64(at);
    if (!pred)
        return 1; /* empty bucket: key absent, not an error */
    if (pilot_ap_find_region(maps, pred, 8u) < 0)
        return 0;
    uint64_t node = cine_rd64(pred);
    for (uint32_t step = 0; step < 32u && node; ++step) {
        if (pilot_ap_find_region(maps, node, 16u) < 0)
            return 0;
        uint32_t actual = (uint32_t)cine_rd32(node + 8ull);
        if ((uint64_t)actual % n != bucket)
            return 1; /* chain left this bucket */
        if (actual == key) {
            *answer = node;
            return 1;
        }
        node = cine_rd64(node);
    }
    return node == 0u;
}

/* ---------- Verification ---------- */

/* Every byte patch must be either exactly stock or exactly applied. Anything
 * else means another module (or a future firmware) owns that byte. */
static int verify_byte_patches(const PilotApProcMaps *maps, uint64_t base,
                               uint32_t *n_stock, uint32_t *n_applied)
{
    *n_stock = 0;
    *n_applied = 0;
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i];
        uint64_t addr = base + bp->va;
        if (pilot_ap_find_region(maps, addr, (size_t)bp->len) < 0)
            return 0;
        int eq_stock = 1;
        int eq_after = 1;
        for (uint32_t k = 0; k < bp->len; ++k) {
            uint8_t cur = cine_rd8(addr + k);
            if (cur != bp->before[k])
                eq_stock = 0;
            if (cur != bp->after[k])
                eq_after = 0;
        }
        if (eq_stock)
            (*n_stock)++;
        if (eq_after)
            (*n_applied)++;
        if (!eq_stock && !eq_after)
            return 0;
    }
    return 1;
}

/* Layer 3 is verified, never written. The LAX slot must hold the relocated
 * handler address and the DZ slot must still be empty. */
static int verify_layer3(const PilotApProcMaps *maps, uint64_t base)
{
    uint64_t lax_slot = base + CINE_L3_LAX_SLOT;
    uint64_t dz_slot  = base + CINE_L3_DZ_SLOT;
    if (pilot_ap_find_region(maps, lax_slot, 8u) < 0 ||
        pilot_ap_find_region(maps, dz_slot, 8u) < 0)
        return 0;
    if (cine_rd64(lax_slot) != base + CINE_L3_LAX_TARGET)
        return 0;
    if (cine_rd64(dz_slot) != 0ull)
        return 0;
    return 1;
}

static int verify_step3(const PilotApProcMaps *maps, uint64_t base,
                        uint32_t *n_stock, uint32_t *n_applied)
{
    *n_stock = 0;
    *n_applied = 0;
    for (uint32_t i = 0; i < CINE_STEP3_COUNT; ++i) {
        uint64_t addr = base + k_cine_step3_va[i];
        if (!is_rw_data(maps, addr, 4u))
            return 0;
        uint32_t v = cine_rd32(addr);
        if (v == CINE_STEP3_STOCK_VAL)
            (*n_stock)++;
        else if (v == CINE_STEP3_TARGET_VAL)
            (*n_applied)++;
        else
            return 0;
    }
    return 1;
}

/* Resolve the 5 pid support bits and the 2 nested value bits. */
static int find_support_sites(const PilotApProcMaps *maps, uint64_t base,
                              uint64_t l1[CINE_L1_PID_COUNT],
                              uint64_t l2[CINE_L2_COUNT],
                              uint32_t *n_stock, uint32_t *n_applied)
{
    *n_stock = 0;
    *n_applied = 0;
    for (uint32_t i = 0; i < CINE_L1_PID_COUNT; ++i) {
        uint64_t node = 0;
        if (!umap_find(maps, base + CINE_MAP_PID_SUPPORT, k_cine_l1_pids[i], &node) ||
            !node || !is_rw_data(maps, node + 12ull, 1u))
            return 0;
        uint8_t v = cine_rd8(node + 12ull);
        if (v > 1u)
            return 0;
        if (v == 0u)
            (*n_stock)++;
        else
            (*n_applied)++;
        l1[i] = node + 12ull;
    }

    uint64_t outer = 0;
    if (!umap_find(maps, base + CINE_MAP_VAL_SUPPORT, CINE_L2_PID, &outer) || !outer)
        return 0;
    for (uint32_t i = 0; i < CINE_L2_COUNT; ++i) {
        uint64_t node = 0;
        if (!umap_find(maps, outer + 0x10ull, k_cine_l2_vals[i], &node) ||
            !node || !is_rw_data(maps, node + 12ull, 1u))
            return 0;
        uint8_t v = cine_rd8(node + 12ull);
        if (v > 1u)
            return 0;
        if (v == 0u)
            (*n_stock)++;
        else
            (*n_applied)++;
        l2[i] = node + 12ull;
    }
    return 1;
}

/* Descriptor slot must hold the relocated address of the availability flag.
 * Every one of the 114 pairs is checked, not just the 58 we decrement. */
static int verify_pairs(const PilotApProcMaps *maps, uint64_t base)
{
    for (uint32_t i = 0; i < CINE_PAIR_COUNT; ++i) {
        const CinePairSite *p = &k_cine_pairs[i];
        uint64_t cnt  = base + p->counter_va;
        uint64_t flg  = base + p->flag_va;
        uint64_t slot = base + p->slot_va;
        if (!is_rw_data(maps, cnt, 4u) || !is_rw_data(maps, flg, 1u) ||
            pilot_ap_find_region(maps, slot, 8u) < 0)
            return 0;
        if (cine_rd64(slot) != flg)
            return 0;
        if (cine_rd32(cnt) > CINE_COUNTER_MAX)
            return 0;
        if (cine_rd8(flg) > 1u)
            return 0;
    }
    return 1;
}

/* Resolve the live compiled-defaults nodes. A missing node is tolerated (the
 * upstream patcher treats it as optional) but recorded so rollback is exact. */
static void find_defmap_nodes(const PilotApProcMaps *maps, uint64_t base,
                              uint64_t nodes[CINE_DEFMAP_COUNT],
                              uint8_t valid[CINE_DEFMAP_COUNT])
{
    for (uint32_t i = 0; i < CINE_DEFMAP_COUNT; ++i) {
        uint64_t node = 0;
        nodes[i] = 0;
        valid[i] = 0;
        if (!umap_find(maps, base + CINE_MAP_DEFAULTS, k_cine_defmap[i].pid, &node) || !node)
            continue;
        if (!is_rw_data(maps, node + 12ull, 4u))
            continue;
        nodes[i] = node;
        valid[i] = 1;
    }
}

static uint64_t profile_base(uint32_t idx)
{
    return (idx < CINE_PROFILE_COUNT)
         ? (CINE_PROFILE_BASE + (uint64_t)idx * CINE_PROFILE_STRIDE + CINE_PROFILE_FIELD)
         : k_cine_reload_va[idx - CINE_PROFILE_COUNT];
}

/* One clamp pass over `base_addr` (5 u32 words). Returns 1 when every read was
 * in range; writes and records only the words that were actually out of range. */
static int clamp_words(const PilotApProcMaps *maps, uint64_t base_addr,
                       uint32_t *orig, uint8_t *written,
                       uint32_t *clamped_out, int *fresh_out)
{
    if (!is_rw_data(maps, base_addr, (size_t)CINE_CLAMP_COUNT * 4u))
        return 0;
    uint32_t v506 = cine_rd32(base_addr);
    int fresh = (v506 == CINE_FRESH_506_MARK);
    if (fresh_out)
        *fresh_out = fresh;
    uint32_t clamped = 0;
    for (uint32_t j = 0; j < CINE_CLAMP_COUNT; ++j) {
        uint64_t at = base_addr + (uint64_t)j * 4ull;
        uint32_t v = cine_rd32(at);
        int bad = (v < k_cine_clamps[j].lo || v > k_cine_clamps[j].hi);
        /* A never-touched body still carries the stock 0x509 value of 13, which
         * sits inside the legal range yet points at an EI step the a6700 must
         * not offer. Pull it down to the centre of the ladder. */
        if (fresh && j == 3u && v == CINE_FRESH_509_OLD)
            bad = 1;
        if (!bad) {
            orig[j] = v;
            written[j] = 0;
            continue;
        }
        orig[j] = v;
        written[j] = 1;
        if (!write_prot_u32(maps, at, k_cine_clamps[j].defv))
            return 0;
        clamped++;
    }
    if (clamped_out)
        *clamped_out = clamped;
    return 1;
}

/* ---------- Offset table accessors (used by the host unit test) ---------- */

const CineBytePatch *cine_ei_byte_patches(void)
{
    return k_cine_byte_patches;
}

const CinePairSite *cine_ei_pair_sites(void)
{
    return k_cine_pairs;
}

uint64_t cine_ei_support_map_off(void)
{
    return CINE_MAP_PID_SUPPORT;
}

/* ---------- Public tool interface ---------- */

PilotCineState cine_ei_status(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    PilotApProcMaps maps;
    if (!cine_load_maps(&maps) || !maps.appfw_base) {
        snprintf(detail, detail_cap, "no_appfw_map");
        return PILOT_CINE_STATE_UNAVAIL;
    }
    uint64_t base = maps.appfw_base;

    uint32_t bp_stock = 0, bp_applied = 0;
    if (!verify_byte_patches(&maps, base, &bp_stock, &bp_applied)) {
        snprintf(detail, detail_cap, "byte_guard_mismatch");
        return PILOT_CINE_STATE_CONFLICT;
    }
    if (!verify_layer3(&maps, base)) {
        snprintf(detail, detail_cap, "layer3_guard_mismatch");
        return PILOT_CINE_STATE_CONFLICT;
    }
    uint32_t s3_stock = 0, s3_applied = 0;
    if (!verify_step3(&maps, base, &s3_stock, &s3_applied)) {
        snprintf(detail, detail_cap, "step3_guard_mismatch");
        return PILOT_CINE_STATE_CONFLICT;
    }

    uint64_t l1[CINE_L1_PID_COUNT] = {0};
    uint64_t l2[CINE_L2_COUNT] = {0};
    uint32_t sup_stock = 0, sup_applied = 0;
    if (!find_support_sites(&maps, base, l1, l2, &sup_stock, &sup_applied)) {
        snprintf(detail, detail_cap, "umap_not_ready");
        return PILOT_CINE_STATE_UNAVAIL;
    }
    if (!verify_pairs(&maps, base)) {
        snprintf(detail, detail_cap, "pair_guard_mismatch");
        return PILOT_CINE_STATE_CONFLICT;
    }

    uint32_t total = CINE_BYTE_PATCH_COUNT + CINE_STEP3_COUNT +
                     CINE_L1_PID_COUNT + CINE_L2_COUNT;
    uint32_t on  = bp_applied + s3_applied + sup_applied;
    uint32_t off = bp_stock + s3_stock + sup_stock;

    if (on == total) {
        snprintf(detail, detail_cap, g_cine.applied ? "applied" : "prepatched");
        return g_cine.applied ? PILOT_CINE_STATE_APPLIED : PILOT_CINE_STATE_PREPATCHED;
    }
    if (off == total && !g_cine.applied) {
        snprintf(detail, detail_cap, "stock");
        return PILOT_CINE_STATE_ORIGINAL;
    }
    snprintf(detail, detail_cap, "partial(on=%u,off=%u,total=%u)", on, off, total);
    return PILOT_CINE_STATE_CONFLICT;
}

/* Undo every write made by a partially completed apply(), so a mid-way failure
 * leaves the camera bit-for-bit identical to how it was found. */
static void rollback_partial(const PilotApProcMaps *maps, uint64_t base,
                             uint32_t bytes_done,
                             int support_done, int step3_done,
                             int defmap_done, uint32_t defobj_done,
                             uint32_t profile_done, uint32_t ei_rec_done,
                             int code_done)
{
    /* Reverse order: code first (it was written last), then data. */
    if (code_done) {
        for (uint32_t i = CINE_BYTE_PATCH_COUNT; i > 0u; --i) {
            const CineBytePatch *bp = &k_cine_byte_patches[i - 1u];
            if (!bp->is_code)
                continue;
            (void)write_code_bytes(maps, base + bp->va, bp->after, g_cine.byte_orig[i - 1u], bp->len);
        }
    }
    for (uint32_t i = ei_rec_done; i > 0u; --i) {
        const CineEiRecord *r = &k_cine_ei_records[i - 1u];
        for (uint32_t h = 0; h < 2u; ++h) {
            if (g_cine.ei_rec_written[i - 1u][h])
                (void)write_prot_u32(maps, base + r->va + (uint64_t)h * 4ull,
                                     g_cine.ei_rec_orig[i - 1u][h]);
        }
    }
    for (uint32_t i = profile_done; i > 0u; --i) {
        uint64_t pb = base + profile_base(i - 1u);
        for (uint32_t j = 0; j < CINE_CLAMP_COUNT; ++j) {
            if (g_cine.profile_written[i - 1u][j])
                (void)write_prot_u32(maps, pb + (uint64_t)j * 4ull,
                                     g_cine.profile_orig[i - 1u][j]);
        }
    }
    for (uint32_t i = defobj_done; i > 0u; --i) {
        if (g_cine.defobj_written[i - 1u])
            (void)write_prot_u32(maps, g_cine.defobj_ptr + k_cine_defobj_off[i - 1u],
                                 g_cine.defobj_orig[i - 1u]);
    }
    if (defmap_done) {
        for (uint32_t i = 0; i < CINE_DEFMAP_COUNT; ++i) {
            if (g_cine.defmap_valid[i])
                (void)write_prot_u32(maps, g_cine.defmap_nodes[i] + 12ull,
                                     g_cine.defmap_orig[i]);
        }
    }
    if (step3_done) {
        for (uint32_t i = 0; i < CINE_STEP3_COUNT; ++i)
            (void)write_prot_u32(maps, base + k_cine_step3_va[i], g_cine.step3_orig[i]);
    }
    if (support_done) {
        for (uint32_t i = 0; i < CINE_L1_PID_COUNT; ++i)
            cine_wr8(g_cine.l1_sites[i], g_cine.l1_orig[i]);
        for (uint32_t i = 0; i < CINE_L2_COUNT; ++i)
            cine_wr8(g_cine.l2_sites[i], g_cine.l2_orig[i]);
    }
    /* Only the pairs this run actually decremented are restored. The 114 sites
     * are indexed, but only 58 of them are active, so a "count of pairs done"
     * cannot be used as an index here. */
    for (uint32_t i = CINE_PAIR_COUNT; i > 0u; --i) {
        uint32_t k = i - 1u;
        if (!g_cine.pair_touched[k])
            continue;
        cine_inc32(base + k_cine_pairs[k].counter_va);
        cine_wr8(base + k_cine_pairs[k].flag_va, g_cine.pair_orig_flag[k]);
    }
    for (uint32_t i = bytes_done; i > 0u; --i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i - 1u];
        if (bp->is_code)
            continue; /* already restored above */
        if (bp->len == 1u) {
            (void)write_prot_byte(maps, base + bp->va, g_cine.byte_orig[i - 1u][0]);
        } else {
            (void)write_code_bytes(maps, base + bp->va, bp->after, g_cine.byte_orig[i - 1u], bp->len);
        }
    }
}

int cine_ei_apply(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    if (g_cine.applied) {
        snprintf(detail, detail_cap, "already_applied");
        return 1;
    }

    PilotApProcMaps maps;
    if (!cine_load_maps(&maps) || !maps.appfw_base) {
        snprintf(detail, detail_cap, "no_appfw_map");
        return 0;
    }
    uint64_t base = maps.appfw_base;

    /* ---- Full pre-flight: zero writes until every guard has passed ---- */
    uint32_t bp_stock = 0, bp_applied = 0;
    if (!verify_byte_patches(&maps, base, &bp_stock, &bp_applied)) {
        snprintf(detail, detail_cap, "byte_guard_mismatch");
        return 0;
    }
    if (!verify_layer3(&maps, base)) {
        snprintf(detail, detail_cap, "layer3_guard_mismatch");
        return 0;
    }
    uint32_t s3_stock = 0, s3_applied = 0;
    if (!verify_step3(&maps, base, &s3_stock, &s3_applied)) {
        snprintf(detail, detail_cap, "step3_guard_mismatch");
        return 0;
    }
    uint64_t l1[CINE_L1_PID_COUNT] = {0};
    uint64_t l2[CINE_L2_COUNT] = {0};
    uint32_t sup_stock = 0, sup_applied = 0;
    if (!find_support_sites(&maps, base, l1, l2, &sup_stock, &sup_applied)) {
        snprintf(detail, detail_cap, "umap_not_ready");
        return 0;
    }
    if (!verify_pairs(&maps, base)) {
        snprintf(detail, detail_cap, "pair_guard_mismatch");
        return 0;
    }

    uint32_t total = CINE_BYTE_PATCH_COUNT + CINE_STEP3_COUNT +
                     CINE_L1_PID_COUNT + CINE_L2_COUNT;
    uint32_t on  = bp_applied + s3_applied + sup_applied;
    uint32_t off = bp_stock + s3_stock + sup_stock;
    if (on == total) {
        snprintf(detail, detail_cap, "already_prepatched");
        return 1;
    }
    if (off != total) {
        snprintf(detail, detail_cap, "partial(on=%u,off=%u,total=%u)", on, off, total);
        return 0;
    }

    /* ---- Snapshot every value we may write, before the first write ---- */
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i];
        for (uint32_t k = 0; k < bp->len; ++k)
            g_cine.byte_orig[i][k] = cine_rd8(base + bp->va + k);
    }
    for (uint32_t i = 0; i < CINE_L1_PID_COUNT; ++i) {
        g_cine.l1_sites[i] = l1[i];
        g_cine.l1_orig[i] = cine_rd8(l1[i]);
    }
    for (uint32_t i = 0; i < CINE_L2_COUNT; ++i) {
        g_cine.l2_sites[i] = l2[i];
        g_cine.l2_orig[i] = cine_rd8(l2[i]);
    }
    for (uint32_t i = 0; i < CINE_STEP3_COUNT; ++i)
        g_cine.step3_orig[i] = cine_rd32(base + k_cine_step3_va[i]);

    find_defmap_nodes(&maps, base, g_cine.defmap_nodes, g_cine.defmap_valid);
    for (uint32_t i = 0; i < CINE_DEFMAP_COUNT; ++i)
        g_cine.defmap_orig[i] = g_cine.defmap_valid[i]
                              ? cine_rd32(g_cine.defmap_nodes[i] + 12ull) : 0u;

    g_cine.defobj_ptr = 0;
    {
        uint64_t ptr_addr = base + CINE_DEF_OBJ_PTR;
        if (pilot_ap_find_region(&maps, ptr_addr, 8u) >= 0) {
            uint64_t ptr = cine_rd64(ptr_addr);
            if (ptr && is_rw_data(&maps, ptr + k_cine_defobj_off[0],
                                  (size_t)(k_cine_defobj_off[CINE_DEFOBJ_COUNT - 1u] -
                                           k_cine_defobj_off[0] + 4u)))
                g_cine.defobj_ptr = ptr;
        }
    }

    memset(g_cine.pair_touched, 0, sizeof(g_cine.pair_touched));
    uint32_t bytes_done = 0, defobj_done = 0;
    uint32_t profile_done = 0, ei_rec_done = 0;
    int support_done = 0, step3_done = 0, defmap_done = 0, code_done = 0;

    /* ---- Layer 2a: decrement the 58 active prohibition counters ----
     * Only the FX30-valid choices are touched, so the ISO dial stays strictly
     * inside FX30 bounds. The availability flag is cleared only when the
     * counter reaches zero, which preserves other modes' own exclusions and
     * keeps exclusion_manager from underflowing. */
    for (uint32_t i = 0; i < CINE_PAIR_COUNT; ++i) {
        const CinePairSite *p = &k_cine_pairs[i];
        if (!p->active)
            continue;
        uint64_t c_addr = base + p->counter_va;
        uint64_t f_addr = base + p->flag_va;
        uint32_t orig_c = cine_rd32(c_addr);
        uint8_t  orig_f = cine_rd8(f_addr);
        if (orig_c > CINE_COUNTER_MAX || orig_c == 0u) {
            rollback_partial(&maps, base, bytes_done, support_done,
                             step3_done, defmap_done, defobj_done, profile_done,
                             ei_rec_done, code_done);
            snprintf(detail, detail_cap, "pair_precheck_failed(idx=%u,ctr=%u)", i, orig_c);
            return 0;
        }
        g_cine.pair_orig_count[i] = orig_c;
        g_cine.pair_orig_flag[i] = orig_f;
        g_cine.pair_touched[i] = 1;
        uint32_t next_c = cine_dec32(c_addr);
        cine_wr8(f_addr, (uint8_t)(next_c != 0u));
    }

    /* ---- Layer 2b: live support bits -> 1 ---- */
    for (uint32_t i = 0; i < CINE_L1_PID_COUNT; ++i)
        cine_wr8(l1[i], 1u);
    for (uint32_t i = 0; i < CINE_L2_COUNT; ++i)
        cine_wr8(l2[i], 1u);
    support_done = 1;

    /* ---- Layer 1 + menu permissions: every single-byte data site ---- */
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i];
        if (bp->is_code)
            continue;
        if (!write_prot_byte(&maps, base + bp->va, bp->after[0])) {
            rollback_partial(&maps, base, bytes_done, support_done,
                             step3_done, defmap_done, defobj_done, profile_done,
                             ei_rec_done, code_done);
            snprintf(detail, detail_cap, "write_byte_failed(idx=%u,tag=%s)", i, bp->tag);
            return 0;
        }
        bytes_done = i + 1u;
    }

    /* ---- Layer 3a: Step-3 HIGH Base ISO anchor 26 -> 19 ---- */
    for (uint32_t i = 0; i < CINE_STEP3_COUNT; ++i) {
        if (!write_prot_u32(&maps, base + k_cine_step3_va[i], CINE_STEP3_TARGET_VAL)) {
            rollback_partial(&maps, base, bytes_done, support_done,
                             step3_done, defmap_done, defobj_done, profile_done,
                             ei_rec_done, code_done);
            snprintf(detail, detail_cap, "step3_write_failed(idx=%u)", i);
            return 0;
        }
    }
    step3_done = 1;

    /* ---- Layer 3b: live compiled-defaults map ---- */
    for (uint32_t i = 0; i < CINE_DEFMAP_COUNT; ++i) {
        if (!g_cine.defmap_valid[i])
            continue;
        if (!write_prot_u32(&maps, g_cine.defmap_nodes[i] + 12ull, k_cine_defmap[i].value)) {
            rollback_partial(&maps, base, bytes_done, support_done,
                             step3_done, defmap_done, defobj_done, profile_done,
                             ei_rec_done, code_done);
            snprintf(detail, detail_cap, "defmap_write_failed(idx=%u)", i);
            return 0;
        }
    }
    defmap_done = 1;

    /* ---- Layer 3c: shadow defaults struct ---- */
    if (g_cine.defobj_ptr) {
        for (uint32_t i = 0; i < CINE_DEFOBJ_COUNT; ++i) {
            uint64_t at = g_cine.defobj_ptr + k_cine_defobj_off[i];
            uint32_t v = cine_rd32(at);
            g_cine.defobj_orig[i] = v;
            int bad = (v < k_cine_clamps[i].lo || v > k_cine_clamps[i].hi);
            if (!bad) {
                g_cine.defobj_written[i] = 0;
                defobj_done = i + 1u;
                continue;
            }
            g_cine.defobj_written[i] = 1;
            if (!write_prot_u32(&maps, at, k_cine_clamps[i].defv)) {
                rollback_partial(&maps, base, bytes_done, support_done,
                                 step3_done, defmap_done, defobj_done, profile_done,
                                 ei_rec_done, code_done);
                snprintf(detail, detail_cap, "defobj_write_failed(idx=%u)", i);
                return 0;
            }
            defobj_done = i + 1u;
        }
    }

    /* ---- Layer 3d: 13 mode profiles + 3 reload structs ---- */
    for (uint32_t i = 0; i < CINE_PROFILE_TOTAL; ++i) {
        uint64_t pb = base + profile_base(i);
        if (!clamp_words(&maps, pb, g_cine.profile_orig[i], g_cine.profile_written[i],
                         NULL, NULL)) {
            rollback_partial(&maps, base, bytes_done, support_done,
                             step3_done, defmap_done, defobj_done, profile_done,
                             ei_rec_done, code_done);
            snprintf(detail, detail_cap, "profile_failed(idx=%u)", i);
            return 0;
        }
        profile_done = i + 1u;
    }

    /* ---- Layer 3e: active .bss EI / Latitude records ---- */
    for (uint32_t i = 0; i < CINE_EI_REC_COUNT; ++i) {
        const CineEiRecord *r = &k_cine_ei_records[i];
        uint64_t ra = base + r->va;
        if (!is_rw_data(&maps, ra, 8u)) {
            rollback_partial(&maps, base, bytes_done, support_done,
                             step3_done, defmap_done, defobj_done, profile_done,
                             ei_rec_done, code_done);
            snprintf(detail, detail_cap, "ei_rec_unmapped(idx=%u)", i);
            return 0;
        }
        uint32_t first = cine_rd32(ra);
        int fresh = (first == CINE_FRESH_506_MARK);
        for (uint32_t h = 0; h < 2u; ++h) {
            uint64_t at = ra + (uint64_t)h * 4ull;
            uint32_t v = cine_rd32(at);
            g_cine.ei_rec_orig[i][h] = v;
            int bad = (v < r->lo || v > r->hi);
            if (fresh && i == 3u && v == CINE_FRESH_509_OLD)
                bad = 1;
            if (!bad) {
                g_cine.ei_rec_written[i][h] = 0;
                continue;
            }
            g_cine.ei_rec_written[i][h] = 1;
            if (!write_prot_u32(&maps, at, r->defv)) {
                rollback_partial(&maps, base, bytes_done, support_done,
                                 step3_done, defmap_done, defobj_done, profile_done,
                                 ei_rec_done, code_done);
                snprintf(detail, detail_cap, "ei_rec_write_failed(idx=%u,%s)", i, r->name);
                return 0;
            }
        }
        ei_rec_done = i + 1u;
    }

    /* ---- Code patches LAST ----
     * Instructions are only rewritten once every data site is already in its
     * unlocked state, so no window exists where code assumes an unlocked menu
     * that is not there yet. */
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i];
        if (!bp->is_code)
            continue;
        if (!write_code_bytes(&maps, base + bp->va, g_cine.byte_orig[i], bp->after, bp->len)) {
            rollback_partial(&maps, base, bytes_done, support_done,
                             step3_done, defmap_done, defobj_done, profile_done,
                             ei_rec_done, code_done);
            snprintf(detail, detail_cap, "code_write_failed(tag=%s)", bp->tag);
            return 0;
        }
    }
    code_done = 1;

    /* ---- Full readback ---- */
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i];
        for (uint32_t k = 0; k < bp->len; ++k) {
            if (cine_rd8(base + bp->va + k) != bp->after[k]) {
                rollback_partial(&maps, base, bytes_done, support_done,
                                 step3_done, defmap_done, defobj_done, profile_done,
                                 ei_rec_done, code_done);
                snprintf(detail, detail_cap, "verify_byte_failed(tag=%s)", bp->tag);
                return 0;
            }
        }
    }
    for (uint32_t i = 0; i < CINE_STEP3_COUNT; ++i) {
        if (cine_rd32(base + k_cine_step3_va[i]) != CINE_STEP3_TARGET_VAL) {
            rollback_partial(&maps, base, bytes_done, support_done,
                             step3_done, defmap_done, defobj_done, profile_done,
                             ei_rec_done, code_done);
            snprintf(detail, detail_cap, "verify_step3_failed(idx=%u)", i);
            return 0;
        }
    }
    for (uint32_t i = 0; i < CINE_L1_PID_COUNT; ++i) {
        if (cine_rd8(l1[i]) != 1u) {
            rollback_partial(&maps, base, bytes_done, support_done,
                             step3_done, defmap_done, defobj_done, profile_done,
                             ei_rec_done, code_done);
            snprintf(detail, detail_cap, "verify_l1_failed(idx=%u)", i);
            return 0;
        }
    }
    for (uint32_t i = 0; i < CINE_L2_COUNT; ++i) {
        if (cine_rd8(l2[i]) != 1u) {
            rollback_partial(&maps, base, bytes_done, support_done,
                             step3_done, defmap_done, defobj_done, profile_done,
                             ei_rec_done, code_done);
            snprintf(detail, detail_cap, "verify_l2_failed(idx=%u)", i);
            return 0;
        }
    }
    for (uint32_t i = 0; i < CINE_PAIR_COUNT; ++i) {
        const CinePairSite *p = &k_cine_pairs[i];
        if (!p->active)
            continue;
        uint32_t exp_c = g_cine.pair_orig_count[i] - 1u;
        uint8_t  exp_f = (uint8_t)(exp_c != 0u);
        if (cine_rd32(base + p->counter_va) != exp_c ||
            cine_rd8(base + p->flag_va) != exp_f) {
            rollback_partial(&maps, base, bytes_done, support_done,
                             step3_done, defmap_done, defobj_done, profile_done,
                             ei_rec_done, code_done);
            snprintf(detail, detail_cap, "verify_pair_failed(idx=%u)", i);
            return 0;
        }
    }

    g_cine.base = base;
    g_cine.applied = 1;
    snprintf(detail, detail_cap, "ok(bytes=%u,pairs=%u)", (unsigned)CINE_BYTE_PATCH_COUNT,
             (unsigned)CINE_ACTIVE_PAIRS);
    return 1;
}

int cine_ei_revert(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    if (!g_cine.applied) {
        char tmp[64];
        PilotCineState st = cine_ei_status(api, tmp, sizeof(tmp));
        if (st == PILOT_CINE_STATE_ORIGINAL) {
            snprintf(detail, detail_cap, "already_stock");
            return 1;
        }
        snprintf(detail, detail_cap, "not_owned_by_ram_patch");
        return 0;
    }

    PilotApProcMaps maps;
    if (!cine_load_maps(&maps) || !maps.appfw_base) {
        snprintf(detail, detail_cap, "no_appfw_map");
        return 0;
    }
    uint64_t base = g_cine.base;

    /* Restore in the exact reverse of apply(): code first, then data. */
    for (uint32_t i = CINE_BYTE_PATCH_COUNT; i > 0u; --i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i - 1u];
        if (!bp->is_code)
            continue;
        (void)write_code_bytes(&maps, base + bp->va, bp->after, g_cine.byte_orig[i - 1u], bp->len);
    }
    for (uint32_t i = CINE_EI_REC_COUNT; i > 0u; --i) {
        const CineEiRecord *r = &k_cine_ei_records[i - 1u];
        for (uint32_t h = 0; h < 2u; ++h) {
            if (g_cine.ei_rec_written[i - 1u][h])
                (void)write_prot_u32(&maps, base + r->va + (uint64_t)h * 4ull,
                                     g_cine.ei_rec_orig[i - 1u][h]);
        }
    }
    for (uint32_t i = CINE_PROFILE_TOTAL; i > 0u; --i) {
        uint64_t pb = base + profile_base(i - 1u);
        for (uint32_t j = 0; j < CINE_CLAMP_COUNT; ++j) {
            if (g_cine.profile_written[i - 1u][j])
                (void)write_prot_u32(&maps, pb + (uint64_t)j * 4ull,
                                     g_cine.profile_orig[i - 1u][j]);
        }
    }
    for (uint32_t i = CINE_DEFOBJ_COUNT; i > 0u; --i) {
        if (g_cine.defobj_written[i - 1u])
            (void)write_prot_u32(&maps, g_cine.defobj_ptr + k_cine_defobj_off[i - 1u],
                                 g_cine.defobj_orig[i - 1u]);
    }
    for (uint32_t i = 0; i < CINE_DEFMAP_COUNT; ++i) {
        if (g_cine.defmap_valid[i])
            (void)write_prot_u32(&maps, g_cine.defmap_nodes[i] + 12ull,
                                 g_cine.defmap_orig[i]);
    }
    for (uint32_t i = 0; i < CINE_STEP3_COUNT; ++i)
        (void)write_prot_u32(&maps, base + k_cine_step3_va[i], g_cine.step3_orig[i]);
    for (uint32_t i = 0; i < CINE_L1_PID_COUNT; ++i)
        cine_wr8(g_cine.l1_sites[i], g_cine.l1_orig[i]);
    for (uint32_t i = 0; i < CINE_L2_COUNT; ++i)
        cine_wr8(g_cine.l2_sites[i], g_cine.l2_orig[i]);
    for (uint32_t i = CINE_PAIR_COUNT; i > 0u; --i) {
        uint32_t k = i - 1u;
        if (!g_cine.pair_touched[k])
            continue;
        cine_inc32(base + k_cine_pairs[k].counter_va);
        cine_wr8(base + k_cine_pairs[k].flag_va, g_cine.pair_orig_flag[k]);
    }
    for (uint32_t i = CINE_BYTE_PATCH_COUNT; i > 0u; --i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i - 1u];
        if (bp->is_code)
            continue;
        (void)write_prot_byte(&maps, base + bp->va, g_cine.byte_orig[i - 1u][0]);
    }

    g_cine.applied = 0;
    snprintf(detail, detail_cap,
             "reverted(log_shooting_may_persist)");
    return 1;
}

/* ---------- Read-only body-state probe ----------
 *
 * Diagnostic only. It answers a question that cannot be answered offline: the
 * Log Shooting / Base ISO values live in .bss, so the on-disk appFw.so holds
 * zeroes there and only the running engine knows the real values.
 *
 * Safety contract for this function:
 *   - no write primitive is called (no cine_wr8 / cine_wr32 / cine_inc32)
 *   - no mprotect, so no page is ever made writable
 *   - no code page is touched, so no icache flush is needed
 *   - every read is range-checked against the process maps first
 * A read of an unmapped address is reported as "not ok", never attempted. */
/* Read the persisted Log Shooting selection.
 *
 * Returns 1 and stores the value on success; returns 0 when the address is not
 * mapped or the engine has not populated it yet. Read-only: no write primitive
 * is called, no page is made writable, no code page is touched.
 *
 * This is the input to the "body is already in Cine EI" fallback. Because the
 * stock setter persists Log mode 2/3 to flash, a body can be sitting in Cine EI
 * with the EI panel locked and the patch not applied, and the user has no way
 * to recover other than reinstalling the module. */
int cine_ei_read_log_mode(const PilotApi *api, uint32_t *mode_out)
{
    (void)api;
    if (!mode_out)
        return 0;
    *mode_out = 0;

    PilotApProcMaps maps;
    if (!cine_load_maps(&maps) || !maps.appfw_base)
        return 0;

    uint64_t at = maps.appfw_base + CINE_LOG_MODE_VA;
    if (pilot_ap_find_region(&maps, at, 4u) < 0)
        return 0;

    uint32_t v = cine_rd32(at);
    /* Only the four documented values are meaningful. Anything else means we
     * are not looking at the field we think we are, so refuse to act on it. */
    if (v > CINE_LOG_MODE_CINE_EI)
        return 0;

    *mode_out = v;
    return 1;
}

void cine_ei_probe(const PilotApi *api, CineProbe *out)
{
    (void)api;
    if (!out)
        return;
    memset(out, 0, sizeof(*out));

    PilotApProcMaps maps;
    if (!cine_load_maps(&maps) || !maps.appfw_base)
        return;
    uint64_t base = maps.appfw_base;

    /* Step 3 HIGH Base ISO anchors: three u32, stock 26 (ISO 12800). */
    for (uint32_t i = 0; i < CINE_STEP3_COUNT; ++i) {
        uint64_t at = base + k_cine_step3_va[i];
        if (pilot_ap_find_region(&maps, at, 4u) >= 0) {
            out->step3[i] = cine_rd32(at);
            out->step3_ok[i] = 1;
            out->found = 1;
        }
    }

    /* The eight .bss EI / Latitude records, two u32 copies each. */
    for (uint32_t i = 0; i < CINE_EI_REC_COUNT; ++i) {
        uint64_t at = base + k_cine_ei_records[i].va;
        if (pilot_ap_find_region(&maps, at, 8u) < 0)
            continue;
        out->ei_rec[i][0] = cine_rd32(at);
        out->ei_rec[i][1] = cine_rd32(at + 4ull);
        out->ei_rec_ok[i] = 1;
        out->found = 1;
    }
    if (out->ei_rec_ok[0]) {
        out->base_iso = out->ei_rec[0][0];
        out->base_iso_ok = 1;
    }

    /* PID 0x467 (Log Shooting) through the value-support map. The node layout
     * is { next, key@+8, value@+12 }; the nested map for a PID holds the
     * supported values, and the *current* selection may or may not be one of
     * them, so report the outer node and both nested values verbatim. */
    uint64_t outer = 0;
    if (umap_find(&maps, base + CINE_MAP_VAL_SUPPORT, CINE_L2_PID, &outer) && outer) {
        uint64_t inner_map = 0;
        if (pilot_ap_find_region(&maps, outer + 16ull, 8u) >= 0) {
            inner_map = cine_rd64(outer + 16ull);
            for (uint32_t i = 0; i < CINE_L2_COUNT; ++i) {
                uint64_t node = 0;
                if (umap_find(&maps, inner_map, k_cine_l2_vals[i], &node) && node &&
                    pilot_ap_find_region(&maps, node + 12ull, 4u) >= 0) {
                    out->log_mode = cine_rd32(node + 12ull);
                    out->log_mode_ok = 1;
                    out->found = 1;
                }
            }
        }
    }

    /* persist_unit window for PID 0x467. The value-support map above only
     * answers "which values are supported", not "which one is selected", so
     * the current Log Shooting mode has to come from here. */
    {
        uint64_t at = base + CINE_PERSIST_UNIT_VA;
        if (pilot_ap_find_region(&maps, at, CINE_PERSIST_UNIT_LEN) >= 0) {
            for (uint32_t i = 0; i < CINE_PERSIST_UNIT_LEN / 4u; ++i)
                out->persist[i] = cine_rd32(at + (uint64_t)i * 4ull);
            out->persist_ok = 1;
            out->found = 1;

            /* +0x00 is the current Log Shooting selection (verified on hardware
             * by diffing Off against Flexible ISO). */
            out->log_mode = out->persist[0];
            out->log_mode_ok = 1;
        }
    }
}
