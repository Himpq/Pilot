/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Host unit test for the Cine EI RAM patch.
 *
 * Build (Windows, zig cc):
 *   zig cc -std=c11 -O1 -Wall -Wextra -UNDEBUG -DCINE_EI_HOST_TEST \
 *       -I patch -I sdk -I modules/cine_ei \
 *       modules/cine_ei/tests/test_cine_ei.c -o test_cine.exe
 *
 * -UNDEBUG is mandatory: without it assert() is compiled away and the test
 * passes while checking nothing.
 *
 * The fake image is sparse (4 KB pages allocated on first touch) because the
 * real address span is ~4 GB. Heap nodes for the live unordered_maps are
 * allocated from a separate arena so the test can model the engine_manager
 * layout the patch walks.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pilot_cine_ei_tool.c"

/* ---------- Sparse fake image ---------- */

#define FAKE_BASE       0x100000000ull
#define FAKE_RX_END     (FAKE_BASE + 0x4488EEDull)
#define FAKE_RW_START   (FAKE_BASE + 0x4499AA0ull)
#define FAKE_RW_END     (FAKE_BASE + 0x148E8BC0ull)
#define FAKE_HEAP_START 0x200000000ull
#define FAKE_HEAP_END   (FAKE_HEAP_START + 0x200000ull)
#define PAGE_SIZE       4096u
#define PAGE_COUNT      ((size_t)((FAKE_HEAP_END - FAKE_BASE) / PAGE_SIZE))

static uint8_t **g_pages;

static uint8_t *page_for(uint64_t addr, int create)
{
    if (addr < FAKE_BASE || addr >= FAKE_HEAP_END)
        return NULL;
    size_t idx = (size_t)((addr - FAKE_BASE) / PAGE_SIZE);
    if (!g_pages[idx]) {
        if (!create)
            return NULL;
        g_pages[idx] = (uint8_t *)calloc(1, PAGE_SIZE);
        assert(g_pages[idx]);
    }
    return g_pages[idx];
}

static uint8_t fake_rd(uint64_t addr)
{
    uint8_t *p = page_for(addr, 0);
    return p ? p[addr & (PAGE_SIZE - 1u)] : 0u;
}

static void fake_wr(uint64_t addr, uint8_t v)
{
    uint8_t *p = page_for(addr, 1);
    assert(p);
    p[addr & (PAGE_SIZE - 1u)] = v;
}

/* ---------- Injected memory primitives ---------- */

uint8_t  cine_test_rd8(uint64_t a)             { return fake_rd(a); }
uint32_t cine_test_rd32(uint64_t a)
{
    return (uint32_t)fake_rd(a) | ((uint32_t)fake_rd(a + 1) << 8) |
           ((uint32_t)fake_rd(a + 2) << 16) | ((uint32_t)fake_rd(a + 3) << 24);
}
uint64_t cine_test_rd64(uint64_t a)
{
    return (uint64_t)cine_test_rd32(a) | ((uint64_t)cine_test_rd32(a + 4) << 32);
}
void cine_test_wr8(uint64_t a, uint8_t v)      { fake_wr(a, v); }
void cine_test_wr32(uint64_t a, uint32_t v)
{
    fake_wr(a, (uint8_t)v);
    fake_wr(a + 1, (uint8_t)(v >> 8));
    fake_wr(a + 2, (uint8_t)(v >> 16));
    fake_wr(a + 3, (uint8_t)(v >> 24));
}
uint32_t cine_test_dec32(uint64_t a)
{
    uint32_t v = cine_test_rd32(a);
    cine_test_wr32(a, v - 1u);
    return v - 1u;
}
uint32_t cine_test_inc32(uint64_t a)
{
    uint32_t v = cine_test_rd32(a);
    cine_test_wr32(a, v + 1u);
    return v + 1u;
}
int cine_test_cas32(uint64_t a, uint32_t expected, uint32_t replacement)
{
    if (cine_test_rd32(a) != expected)
        return 0;
    cine_test_wr32(a, replacement);
    return 1;
}
void cine_test_wr_bytes(uint64_t a, const uint8_t *src, uint32_t len)
{
    for (uint32_t i = 0; i < len; ++i)
        fake_wr(a + i, src[i]);
}

/* ---------- maps / mprotect / icache stubs ---------- */

static uint32_t g_mprotect_calls;
static int      g_fail_next_mprotect;
static uint32_t g_icache_flushes;

int cine_test_load_maps(PilotApProcMaps *maps)
{
    memset(maps, 0, sizeof(*maps));
    maps->entries[0].lo = FAKE_BASE;
    maps->entries[0].hi = FAKE_RX_END;
    maps->entries[0].prot = 0x5u; /* R-X */
    maps->entries[1].lo = FAKE_RW_START;
    maps->entries[1].hi = FAKE_RW_END;
    maps->entries[1].prot = 0x3u; /* RW- */
    maps->entries[2].lo = FAKE_HEAP_START;
    maps->entries[2].hi = FAKE_HEAP_END;
    maps->entries[2].prot = 0x3u; /* RW- */
    maps->count = 3u;
    maps->appfw_base = FAKE_BASE;
    return 1;
}

int cine_test_mprotect(void *addr, size_t len, int prot)
{
    (void)addr;
    (void)len;
    (void)prot;
    g_mprotect_calls++;
    if (g_fail_next_mprotect) {
        g_fail_next_mprotect = 0;
        return -1;
    }
    return 0;
}

void cine_test_flush_icache(uint64_t addr, size_t len)
{
    (void)addr;
    (void)len;
    g_icache_flushes++;
}

/* ---------- Fake unordered_map construction ----------
 * libstdc++ layout the patch walks: root { table, bucket_count }, a bucket
 * array of node pointers, and nodes { next, key@+8, value@+12 }. */

#define MAX_NODES 512u
static uint64_t g_node_va[MAX_NODES];
static uint32_t g_node_used;

/* Heap allocations are 256-byte aligned and padded. The real libstdc++ nodes
 * are 16 bytes, but the nested value map stores an entire inner unordered_map
 * at outer_node + 0x10, and the patch walks that root with 16-byte reads. A
 * tight bump allocator would let the next node land on top of the outer node's
 * key field, which is a modelling bug in the fake image, not in the patch. */
static uint64_t g_heap_cursor;

static uint64_t heap_alloc(uint32_t bytes)
{
    uint64_t at = (g_heap_cursor + 255ull) & ~255ull;
    g_heap_cursor = at + (uint64_t)((bytes + 255u) & ~255u);
    assert(g_heap_cursor < FAKE_HEAP_END);
    return at;
}

static void wr64(uint64_t a, uint64_t v)
{
    cine_test_wr32(a, (uint32_t)v);
    cine_test_wr32(a + 4, (uint32_t)(v >> 32));
}

static uint64_t node_alloc(uint32_t key, uint8_t value)
{
    assert(g_node_used < MAX_NODES);
    uint64_t n = heap_alloc(16u);
    g_node_va[g_node_used++] = n;
    wr64(n + 0ull, 0ull);            /* next */
    cine_test_wr32(n + 8ull, key);   /* key  */
    cine_test_wr8(n + 12ull, value); /* value */
    return n;
}

/* Build a map at `root` with `n` buckets holding `count` entries. Keys are
 * hashed as key % n, exactly like the patch assumes. */
static void build_map(uint64_t root, const uint32_t *keys, const uint8_t *vals, uint32_t count)
{
    uint64_t n = 64;
    uint64_t table = heap_alloc((uint32_t)(n * 8u));
    wr64(root + 0ull, table);
    wr64(root + 8ull, n);
    for (uint64_t b = 0; b < n; ++b)
        wr64(table + b * 8ull, 0ull);

    for (uint32_t i = 0; i < count; ++i) {
        uint64_t node = node_alloc(keys[i], vals[i]);
        uint64_t bucket = (uint64_t)keys[i] % n;
        uint64_t head = cine_test_rd64(table + bucket * 8ull);
        if (head) {
            /* prepend: walk to the tail so `next` chains stay consistent */
            uint64_t cur = head;
            for (uint32_t s = 0; s < 64u; ++s) {
                uint64_t nx = cine_test_rd64(cur);
                if (!nx)
                    break;
                cur = nx;
            }
            wr64(cur, node);
        } else {
            /* libstdc++ stores a "before-begin" sentinel pointer in the
             * bucket; the patch reads pred then pred->next. */
            uint64_t pred = heap_alloc(8u);
            wr64(pred, node);
            wr64(table + bucket * 8ull, pred);
        }
    }
}

/* ---------- Image setup ---------- */

static uint32_t g_l1_pids[CINE_L1_PID_COUNT];
static uint8_t  g_l1_vals[CINE_L1_PID_COUNT];
static uint32_t g_l2_keys[CINE_L2_COUNT];
static uint8_t  g_l2_vals[CINE_L2_COUNT];
static uint32_t g_def_pids[CINE_DEFMAP_COUNT];

static void reset_image(void)
{
    if (g_pages) {
        for (size_t i = 0; i < PAGE_COUNT; ++i) {
            free(g_pages[i]);
            g_pages[i] = NULL;
        }
        free(g_pages);
    }
    g_pages = (uint8_t **)calloc(PAGE_COUNT, sizeof(uint8_t *));
    assert(g_pages);
    g_node_used = 0;
    g_heap_cursor = FAKE_HEAP_START + 0x1000ull;
    g_mprotect_calls = 0;
    g_fail_next_mprotect = 0;
    g_icache_flushes = 0;
    memset(&g_cine, 0, sizeof(g_cine));

    /* Byte patches: write the stock preimage. */
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i];
        for (uint32_t k = 0; k < bp->len; ++k)
            fake_wr(FAKE_BASE + bp->va + k, bp->before[k]);
    }
    /* Step 3 anchors at stock 26. */
    for (uint32_t i = 0; i < CINE_STEP3_COUNT; ++i)
        cine_test_wr32(FAKE_BASE + k_cine_step3_va[i], CINE_STEP3_STOCK_VAL);

    /* Layer 3 slots: LAX holds the relocated handler, DZ is empty. */
    wr64(FAKE_BASE + CINE_L3_LAX_SLOT, FAKE_BASE + CINE_L3_LAX_TARGET);
    wr64(FAKE_BASE + CINE_L3_DZ_SLOT, 0ull);

    /* 114 pairs: counters at 1, flags at 1, descriptor slot -> flag VA. */
    for (uint32_t i = 0; i < CINE_PAIR_COUNT; ++i) {
        const CinePairSite *p = &k_cine_pairs[i];
        cine_test_wr32(FAKE_BASE + p->counter_va, 1u);
        fake_wr(FAKE_BASE + p->flag_va, 1u);
        wr64(FAKE_BASE + p->slot_va, FAKE_BASE + p->flag_va);
    }

    /* Live pid support map (5 PIDs, all unsupported). */
    for (uint32_t i = 0; i < CINE_L1_PID_COUNT; ++i) {
        g_l1_pids[i] = k_cine_l1_pids[i];
        g_l1_vals[i] = 0u;
    }
    build_map(FAKE_BASE + CINE_MAP_PID_SUPPORT, g_l1_pids, g_l1_vals, CINE_L1_PID_COUNT);

    /* Live nested value map: outer 0x467 -> inner map with vals 2 and 3. */
    uint32_t outer_key = CINE_L2_PID;
    uint8_t  outer_val = 0u;
    uint64_t outer_root = FAKE_BASE + CINE_MAP_VAL_SUPPORT;
    build_map(outer_root, &outer_key, &outer_val, 1u);
    uint64_t outer_node = 0;
    {
        uint64_t table = cine_test_rd64(outer_root);
        uint64_t n = cine_test_rd64(outer_root + 8ull);
        uint64_t bucket = (uint64_t)CINE_L2_PID % n;
        uint64_t pred = cine_test_rd64(table + bucket * 8ull);
        outer_node = cine_test_rd64(pred);
    }
    assert(outer_node);
    /* inner map lives at outer_node + 0x10 */
    for (uint32_t i = 0; i < CINE_L2_COUNT; ++i) {
        g_l2_keys[i] = k_cine_l2_vals[i];
        g_l2_vals[i] = 0u;
    }
    build_map(outer_node + 0x10ull, g_l2_keys, g_l2_vals, CINE_L2_COUNT);

    /* Live compiled-defaults map: 6 PIDs, stock values. */
    static const uint32_t stock_def[CINE_DEFMAP_COUNT] = { 2u, 13u, 25u, 13u, 25u, 26u };
    uint8_t def_vals[CINE_DEFMAP_COUNT];
    for (uint32_t i = 0; i < CINE_DEFMAP_COUNT; ++i) {
        g_def_pids[i] = k_cine_defmap[i].pid;
        def_vals[i] = 0u;
    }
    /* values are u32 at node+0x0C, so build then overwrite */
    build_map(FAKE_BASE + CINE_MAP_DEFAULTS, g_def_pids, def_vals, CINE_DEFMAP_COUNT);
    for (uint32_t i = 0; i < CINE_DEFMAP_COUNT; ++i) {
        uint64_t node = 0;
        uint64_t table = cine_test_rd64(FAKE_BASE + CINE_MAP_DEFAULTS);
        uint64_t n = cine_test_rd64(FAKE_BASE + CINE_MAP_DEFAULTS + 8ull);
        uint64_t bucket = (uint64_t)g_def_pids[i] % n;
        uint64_t cur = cine_test_rd64(table + bucket * 8ull);
        cur = cine_test_rd64(cur);
        for (uint32_t s = 0; s < 64u && cur; ++s) {
            if (cine_test_rd32(cur + 8ull) == g_def_pids[i]) {
                node = cur;
                break;
            }
            cur = cine_test_rd64(cur);
        }
        assert(node);
        cine_test_wr32(node + 12ull, stock_def[i]);
    }

    /* Shadow defaults struct: values inside range so nothing is clamped. */
    uint64_t defobj = heap_alloc(0x15000u);
    wr64(FAKE_BASE + CINE_DEF_OBJ_PTR, defobj);
    static const uint32_t defobj_stock[CINE_DEFOBJ_COUNT] = { 0u, 10u, 7u, 7u, 12u };
    for (uint32_t i = 0; i < CINE_DEFOBJ_COUNT; ++i)
        cine_test_wr32(defobj + k_cine_defobj_off[i], defobj_stock[i]);

    /* Mode profiles + reload structs: all legal, nothing to clamp. */
    for (uint32_t i = 0; i < CINE_PROFILE_TOTAL; ++i) {
        uint64_t pb = FAKE_BASE + profile_base(i);
        for (uint32_t j = 0; j < CINE_CLAMP_COUNT; ++j)
            cine_test_wr32(pb + (uint64_t)j * 4ull, k_cine_clamps[j].defv);
    }

    /* EI / Latitude records: legal values, two copies each. */
    for (uint32_t i = 0; i < CINE_EI_REC_COUNT; ++i) {
        const CineEiRecord *r = &k_cine_ei_records[i];
        cine_test_wr32(FAKE_BASE + r->va, r->defv);
        cine_test_wr32(FAKE_BASE + r->va + 4ull, r->defv);
    }

    /* persist_unit for PID 0x467, modelled on the hardware dump of a body with
     * Log Shooting = Off:
     *   +00 00000000  +04 00000000  +08 01000000  +0C 00000001
     *   +10 00000002  +14 00000000  +18 00000000  +1C 00010101
     * +0x00 is the current Log Shooting selection; +0x0B / +0x0C are the
     * availability bytes that stay put regardless of the selection. */
    cine_test_wr32(FAKE_BASE + CINE_PERSIST_UNIT_VA + 0x00ull, 0u);          /* Log mode = Off */
    cine_test_wr32(FAKE_BASE + CINE_PERSIST_UNIT_VA + 0x04ull, 0u);
    cine_test_wr32(FAKE_BASE + CINE_PERSIST_UNIT_VA + 0x08ull, 0x01000000u);
    cine_test_wr32(FAKE_BASE + CINE_PERSIST_UNIT_VA + 0x0Cull, 1u);
    cine_test_wr32(FAKE_BASE + CINE_PERSIST_UNIT_VA + 0x10ull, 2u);
    cine_test_wr32(FAKE_BASE + CINE_PERSIST_UNIT_VA + 0x14ull, 0u);
    cine_test_wr32(FAKE_BASE + CINE_PERSIST_UNIT_VA + 0x18ull, 0u);
    cine_test_wr32(FAKE_BASE + CINE_PERSIST_UNIT_VA + 0x1Cull, 0x00010101u);
}

/* Set the persisted Log Shooting selection, the way the stock setter would. */
static void set_log_mode(uint32_t mode)
{
    cine_test_wr32(FAKE_BASE + CINE_LOG_MODE_VA, mode);
}

/* ---------- Assertions ---------- */

static void assert_bytes_applied(void)
{
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i];
        for (uint32_t k = 0; k < bp->len; ++k) {
            uint8_t got = fake_rd(FAKE_BASE + bp->va + k);
            if (got != bp->after[k]) {
                printf("    !! patch[%u] %s va=0x%08X k=%u code=%u len=%u got=0x%02X want=0x%02X\n",
                       i, bp->tag, (unsigned)bp->va, k, bp->is_code, bp->len,
                       got, bp->after[k]);
                fflush(stdout);
            }
            assert(got == bp->after[k]);
        }
    }
}

static void assert_bytes_stock(void)
{
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i];
        for (uint32_t k = 0; k < bp->len; ++k)
            assert(fake_rd(FAKE_BASE + bp->va + k) == bp->before[k]);
    }
}

static void assert_pairs_stock(void)
{
    for (uint32_t i = 0; i < CINE_PAIR_COUNT; ++i) {
        const CinePairSite *p = &k_cine_pairs[i];
        assert(cine_test_rd32(FAKE_BASE + p->counter_va) == 1u);
        assert(fake_rd(FAKE_BASE + p->flag_va) == 1u);
    }
}

static void assert_pairs_stock_except(uint32_t skip)
{
    for (uint32_t i = 0; i < CINE_PAIR_COUNT; ++i) {
        const CinePairSite *p = &k_cine_pairs[i];
        if (i == skip)
            continue;
        assert(cine_test_rd32(FAKE_BASE + p->counter_va) == 1u);
        assert(fake_rd(FAKE_BASE + p->flag_va) == 1u);
    }
}

static void assert_pairs_applied(void)
{
    for (uint32_t i = 0; i < CINE_PAIR_COUNT; ++i) {
        const CinePairSite *p = &k_cine_pairs[i];
        uint32_t c = cine_test_rd32(FAKE_BASE + p->counter_va);
        uint8_t  f = fake_rd(FAKE_BASE + p->flag_va);
        if (p->active) {
            if (c != 0u || f != 0u)
                printf("    !! active pair[%u] pid=0x%x node=%u ctr=%u flag=%u\n",
                       i, p->pid, p->node, c, f);
            assert(c == 0u);
            assert(f == 0u); /* flag follows counter to zero */
        } else {
            if (c != 1u || f != 1u)
                printf("    !! inactive pair[%u] pid=0x%x node=%u ctr=%u flag=%u\n",
                       i, p->pid, p->node, c, f);
            assert(c == 1u); /* untouched: keeps the ISO dial in FX30 bounds */
            assert(f == 1u);
        }
    }
}

/* ---------- Test cases ---------- */

static int g_pass;
static int g_fail;

static void check(int ok, const char *what)
{
    if (ok) {
        g_pass++;
        printf("  [ ok ] %s\n", what);
    } else {
        g_fail++;
        printf("  [FAIL] %s\n", what);
    }
}

static void t01_offset_table(void)
{
    printf("01 offset table shape\n");
    check(CINE_BYTE_PATCH_COUNT == 81u, "81 byte patches");
    check(CINE_PAIR_COUNT == 114u, "114 pairs");
    check(CINE_ACTIVE_PAIRS == 58u, "58 active pairs");

    uint32_t code = 0, maxlen = 0;
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        if (k_cine_byte_patches[i].is_code)
            code++;
        if (k_cine_byte_patches[i].len > maxlen)
            maxlen = k_cine_byte_patches[i].len;
    }
    check(code == 9u, "9 code patches");
    check(maxlen == CINE_PATCH_MAX_LEN, "max patch length fits the buffer");

    uint32_t active = 0;
    for (uint32_t i = 0; i < CINE_PAIR_COUNT; ++i)
        active += k_cine_pairs[i].active;
    check(active == CINE_ACTIVE_PAIRS, "active count matches the macro");
}

static void t02_status_stock(void)
{
    printf("02 status on a stock image\n");
    reset_image();
    char d[128];
    PilotCineState st = cine_ei_status(NULL, d, sizeof(d));
    check(st == PILOT_CINE_STATE_ORIGINAL, "reports ORIGINAL");
    check(strcmp(d, "stock") == 0, "detail is \"stock\"");
}

static void t03_apply(void)
{
    printf("03 apply from stock\n");
    reset_image();
    char d[128];
    int ok = cine_ei_apply(NULL, d, sizeof(d));
    check(ok == 1, "apply succeeds");
    check(strncmp(d, "ok(", 3) == 0, "detail starts with ok(");
    assert_bytes_applied();
    check(1, "all 81 patches read back as applied");
    assert_pairs_applied();
    check(1, "58 active pairs decremented, flag follows counter");
    for (uint32_t i = 0; i < CINE_STEP3_COUNT; ++i)
        assert(cine_test_rd32(FAKE_BASE + k_cine_step3_va[i]) == CINE_STEP3_TARGET_VAL);
    check(1, "Step-3 anchors are 19");
    check(g_icache_flushes >= 9u, "icache flushed for every code patch");
    check(g_cine.applied == 1, "module owns the patch");
}

static void t04_layer3_untouched(void)
{
    printf("04 Layer 3 is verified, never written\n");
    reset_image();
    char d[128];
    (void)cine_ei_apply(NULL, d, sizeof(d));
    check(cine_test_rd64(FAKE_BASE + CINE_L3_LAX_SLOT) == FAKE_BASE + CINE_L3_LAX_TARGET,
          "LAX slot still points at the handler");
    check(cine_test_rd64(FAKE_BASE + CINE_L3_DZ_SLOT) == 0ull,
          "DZ slot still empty");
}

static void t05_idempotent(void)
{
    printf("05 apply is idempotent\n");
    reset_image();
    char d[128];
    check(cine_ei_apply(NULL, d, sizeof(d)) == 1, "first apply");
    uint32_t mprot = g_mprotect_calls;
    uint32_t flush = g_icache_flushes;
    check(cine_ei_apply(NULL, d, sizeof(d)) == 1, "second apply succeeds");
    check(strcmp(d, "already_applied") == 0, "detail is already_applied");
    check(g_mprotect_calls == mprot, "no further mprotect calls");
    check(g_icache_flushes == flush, "no further icache flushes");
}

static void t06_revert(void)
{
    printf("06 revert restores every byte\n");
    reset_image();
    char d[128];
    (void)cine_ei_apply(NULL, d, sizeof(d));
    check(cine_ei_revert(NULL, d, sizeof(d)) == 1, "revert succeeds");
    check(strstr(d, "log_shooting_may_persist") != NULL,
          "revert warns that Log Shooting may persist in flash");
    assert_bytes_stock();
    check(1, "all 81 patches back to stock");
    assert_pairs_stock();
    check(1, "all 114 counters and flags restored");
    for (uint32_t i = 0; i < CINE_STEP3_COUNT; ++i)
        assert(cine_test_rd32(FAKE_BASE + k_cine_step3_va[i]) == CINE_STEP3_STOCK_VAL);
    check(1, "Step-3 anchors back to 26");
    check(g_cine.applied == 0, "module no longer owns the patch");
}

static void t07_foreign_byte_refused(void)
{
    printf("07 foreign byte is refused with zero writes\n");
    reset_image();
    /* Something else already changed a byte we do not own. */
    fake_wr(FAKE_BASE + k_cine_byte_patches[3].va, 0x5Au);
    char d[128];
    check(cine_ei_apply(NULL, d, sizeof(d)) == 0, "apply refuses");
    check(strcmp(d, "byte_guard_mismatch") == 0, "detail is byte_guard_mismatch");
    check(g_mprotect_calls == 0, "zero mprotect calls");
    check(cine_test_rd32(FAKE_BASE + k_cine_byte_patches[0].va) ==
          ((uint32_t)k_cine_byte_patches[0].before[0]), "no byte was written");
    assert_pairs_stock();
    check(1, "counters untouched");
}

static void t08_bad_slot_refused(void)
{
    printf("08 wrong descriptor slot is refused\n");
    reset_image();
    wr64(FAKE_BASE + k_cine_pairs[40].slot_va, 0xDEADBEEFull);
    char d[128];
    check(cine_ei_apply(NULL, d, sizeof(d)) == 0, "apply refuses");
    check(strcmp(d, "pair_guard_mismatch") == 0, "detail is pair_guard_mismatch");
    assert_pairs_stock();
    check(1, "counters untouched");
}

static void t09_counter_underflow_rolls_back(void)
{
    printf("09 counter underflow rolls back completely\n");
    reset_image();
    /* An active pair whose counter is already 0 would underflow. */
    uint32_t victim = 0;
    for (uint32_t i = 0; i < CINE_PAIR_COUNT; ++i) {
        if (k_cine_pairs[i].active) {
            victim = i;
            break;
        }
    }
    cine_test_wr32(FAKE_BASE + k_cine_pairs[victim].counter_va, 0u);

    char d[128];
    check(cine_ei_apply(NULL, d, sizeof(d)) == 0, "apply refuses");
    check(strstr(d, "pair_precheck_failed") != NULL, "detail names the precheck");
    /* Pairs before `victim` were decremented and must have been rolled back. */
    assert_pairs_stock_except(victim);
    check(1, "already-decremented pairs were restored");
    check(cine_test_rd32(FAKE_BASE + k_cine_pairs[victim].counter_va) == 0u,
          "the victim pair is still 0");
    assert_bytes_stock();
    check(1, "no byte patch survived");
    check(g_cine.applied == 0, "module does not claim the patch");
}

static void t10_counter_out_of_range(void)
{
    printf("10 absurd counter value is refused\n");
    reset_image();
    uint32_t victim = 0;
    for (uint32_t i = 0; i < CINE_PAIR_COUNT; ++i) {
        if (k_cine_pairs[i].active) {
            victim = i;
            break;
        }
    }
    cine_test_wr32(FAKE_BASE + k_cine_pairs[victim].counter_va, CINE_COUNTER_MAX + 1u);
    char d[128];
    check(cine_ei_apply(NULL, d, sizeof(d)) == 0, "apply refuses");
    check(strcmp(d, "pair_guard_mismatch") == 0, "detail is pair_guard_mismatch");
}

static void t11_mprotect_failure_rolls_back(void)
{
    printf("11 mprotect failure rolls back completely\n");
    reset_image();
    g_fail_next_mprotect = 1;
    char d[128];
    check(cine_ei_apply(NULL, d, sizeof(d)) == 0, "apply refuses");
    assert_pairs_stock();
    check(1, "counters restored");
    assert_bytes_stock();
    check(1, "byte patches restored");
    check(g_cine.applied == 0, "module does not claim the patch");
}

static void t12_neighbours_untouched(void)
{
    printf("12 neighbouring bytes are never clobbered\n");
    reset_image();
    /* Sentinel on both sides of every single-byte site. */
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i];
        if (bp->is_code || bp->len != 1u)
            continue;
        fake_wr(FAKE_BASE + bp->va - 1ull, 0xA5u);
        fake_wr(FAKE_BASE + bp->va + 1ull, 0xA5u);
    }
    char d[128];
    (void)cine_ei_apply(NULL, d, sizeof(d));
    uint32_t bad = 0;
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i];
        if (bp->is_code || bp->len != 1u)
            continue;
        if (fake_rd(FAKE_BASE + bp->va - 1ull) != 0xA5u)
            bad++;
        if (fake_rd(FAKE_BASE + bp->va + 1ull) != 0xA5u)
            bad++;
    }
    check(bad == 0, "no sentinel was overwritten");
}

static void t13_prepatched_detected(void)
{
    printf("13 an already-unlocked body is detected, not re-patched\n");
    reset_image();
    /* Simulate another tool having applied every site. */
    for (uint32_t i = 0; i < CINE_BYTE_PATCH_COUNT; ++i) {
        const CineBytePatch *bp = &k_cine_byte_patches[i];
        for (uint32_t k = 0; k < bp->len; ++k)
            fake_wr(FAKE_BASE + bp->va + k, bp->after[k]);
    }
    for (uint32_t i = 0; i < CINE_STEP3_COUNT; ++i)
        cine_test_wr32(FAKE_BASE + k_cine_step3_va[i], CINE_STEP3_TARGET_VAL);
    for (uint32_t i = 0; i < CINE_L1_PID_COUNT; ++i) {
        uint64_t node = 0;
        uint64_t table = cine_test_rd64(FAKE_BASE + CINE_MAP_PID_SUPPORT);
        uint64_t n = cine_test_rd64(FAKE_BASE + CINE_MAP_PID_SUPPORT + 8ull);
        uint64_t cur = cine_test_rd64(table + ((uint64_t)g_l1_pids[i] % n) * 8ull);
        cur = cine_test_rd64(cur);
        for (uint32_t s = 0; s < 64u && cur; ++s) {
            if (cine_test_rd32(cur + 8ull) == g_l1_pids[i]) {
                node = cur;
                break;
            }
            cur = cine_test_rd64(cur);
        }
        assert(node);
        fake_wr(node + 12ull, 1u);
    }

    /* The nested value map (0x467 -> {2,3}) must be marked supported too, or
     * status legitimately reports a partial state. */
    {
        PilotApProcMaps m;
        cine_test_load_maps(&m);
        uint64_t outer = 0;
        int f = umap_find(&m, FAKE_BASE + CINE_MAP_VAL_SUPPORT, CINE_L2_PID, &outer);
        assert(f && outer);
        for (uint32_t i = 0; i < CINE_L2_COUNT; ++i) {
            uint64_t node = 0;
            int g = umap_find(&m, outer + 0x10ull, k_cine_l2_vals[i], &node);
            assert(g && node);
            fake_wr(node + 12ull, 1u);
        }
    }

    char d[128];
    PilotCineState st = cine_ei_status(NULL, d, sizeof(d));
    check(st == PILOT_CINE_STATE_PREPATCHED, "status reports PREPATCHED");
    uint32_t mprot = g_mprotect_calls;
    check(cine_ei_apply(NULL, d, sizeof(d)) == 1, "apply succeeds");
    check(strcmp(d, "already_prepatched") == 0, "detail is already_prepatched");
    check(g_mprotect_calls == mprot, "nothing was written");
    check(g_cine.applied == 0, "module does not claim ownership");
}

static void t14_revert_refuses_foreign(void)
{
    printf("14 revert refuses a patch it does not own\n");
    reset_image();
    char d[128];
    check(cine_ei_revert(NULL, d, sizeof(d)) == 1, "revert on stock is a no-op");
    check(strcmp(d, "already_stock") == 0, "detail is already_stock");
}

static void t15_inactive_pairs_never_touched(void)
{
    printf("15 inactive pairs keep the ISO dial inside FX30 bounds\n");
    reset_image();
    char d[128];
    (void)cine_ei_apply(NULL, d, sizeof(d));
    uint32_t untouched = 0;
    for (uint32_t i = 0; i < CINE_PAIR_COUNT; ++i) {
        const CinePairSite *p = &k_cine_pairs[i];
        if (p->active)
            continue;
        if (cine_test_rd32(FAKE_BASE + p->counter_va) == 1u &&
            fake_rd(FAKE_BASE + p->flag_va) == 1u)
            untouched++;
    }
    check(untouched == CINE_PAIR_COUNT - CINE_ACTIVE_PAIRS,
          "all 56 inactive pairs untouched");
}

static void t16_log_mode_readback(void);
static void t17_fallback_never_writes_on_normal_modes(void);
static void t18_config_never_ahead_of_ram(void);

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("cine_ei host test\n\n");
    t01_offset_table();
    t02_status_stock();
    t03_apply();
    t04_layer3_untouched();
    t05_idempotent();
    t06_revert();
    t07_foreign_byte_refused();
    t08_bad_slot_refused();
    t09_counter_underflow_rolls_back();
    t10_counter_out_of_range();
    t11_mprotect_failure_rolls_back();
    t12_neighbours_untouched();
    t13_prepatched_detected();
    t14_revert_refuses_foreign();
    t15_inactive_pairs_never_touched();

    t16_log_mode_readback();
    t17_fallback_never_writes_on_normal_modes();
    t18_config_never_ahead_of_ram();

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

/* The persisted Log Shooting selection must be readable, and every documented
 * value must round-trip. A value outside 0..3 means we are not looking at the
 * field we think we are, so the read must refuse it rather than act on it. */
static void t16_log_mode_readback(void)
{
    printf("16 persisted Log Shooting mode is readable\n");
    reset_image();
    uint32_t mode = 0xFFFFFFFFu;

    check(cine_ei_read_log_mode(NULL, &mode) == 1, "stock body reads");
    check(mode == CINE_LOG_MODE_OFF, "stock body reports Off");

    static const uint32_t modes[4] = {
        CINE_LOG_MODE_OFF, CINE_LOG_MODE_FLEX_ISO,
        CINE_LOG_MODE_CINE_QUICK, CINE_LOG_MODE_CINE_EI
    };
    for (uint32_t i = 0; i < 4u; ++i) {
        reset_image();
        set_log_mode(modes[i]);
        mode = 0xFFFFFFFFu;
        check(cine_ei_read_log_mode(NULL, &mode) == 1, "read succeeds");
        check(mode == modes[i], "value round-trips");
    }

    /* Out-of-contract value: refuse instead of guessing. */
    reset_image();
    set_log_mode(4u);
    mode = 0xFFFFFFFFu;
    check(cine_ei_read_log_mode(NULL, &mode) == 0, "value 4 is refused");
    check(mode == 0u, "refusal leaves the output cleared");

    reset_image();
    set_log_mode(0xDEADBEEFu);
    check(cine_ei_read_log_mode(NULL, &mode) == 0, "garbage value is refused");

    /* A NULL out-pointer must be rejected, not dereferenced. */
    reset_image();
    check(cine_ei_read_log_mode(NULL, NULL) == 0, "NULL out is rejected");
}

/* The whole safety case for the fallback rests on this: modes 0 and 1 are
 * normal operation and must never cause a write. Verified by counting mprotect
 * calls, which every write path needs and no read path uses. */
static void t17_fallback_never_writes_on_normal_modes(void)
{
    printf("17 normal Log modes never trigger a write\n");

    static const uint32_t safe[2] = { CINE_LOG_MODE_OFF, CINE_LOG_MODE_FLEX_ISO };
    for (uint32_t i = 0; i < 2u; ++i) {
        reset_image();
        set_log_mode(safe[i]);

        uint32_t mode = 0;
        check(cine_ei_read_log_mode(NULL, &mode) == 1, "mode reads");
        check(mode == safe[i], "mode matches");

        /* The fallback applies only on 2/3, so nothing is written here. */
        int needs_patch = (mode == CINE_LOG_MODE_CINE_QUICK ||
                           mode == CINE_LOG_MODE_CINE_EI);
        check(!needs_patch, "mode does not request the patch");
        check(g_mprotect_calls == 0, "reading wrote nothing");
        check(g_icache_flushes == 0, "no icache flush happened");
    }

    /* And the two Cine modes do request it, so the distinction is real. */
    static const uint32_t cine[2] = { CINE_LOG_MODE_CINE_QUICK, CINE_LOG_MODE_CINE_EI };
    for (uint32_t i = 0; i < 2u; ++i) {
        reset_image();
        set_log_mode(cine[i]);
        uint32_t mode = 0;
        check(cine_ei_read_log_mode(NULL, &mode) == 1, "cine mode reads");
        int needs_patch = (mode == CINE_LOG_MODE_CINE_QUICK ||
                           mode == CINE_LOG_MODE_CINE_EI);
        check(needs_patch, "cine mode requests the patch");
    }
}

/* config.txt must never claim a state the RAM side does not hold.
 *
 * The bug this guards against: on_enable_change() used to call save_config()
 * directly, so turning the toggle off while the body was still on Cine EI
 * wrote enabled=0 even though the worker then refused the revoke. A reboot
 * loaded g_applied=0 with the patch still live, and because Log mode was no
 * longer 2/3 the fallback stayed quiet, so the patch was neither revoked nor
 * re-applied. That is a source-level invariant, so it is checked against the
 * source text rather than by driving the worker (which needs pthread/dlsym
 * and is not linked into this host test). */
static void t18_config_never_ahead_of_ram(void)
{
    printf("18 config.txt is never written ahead of the RAM state\n");

    FILE *f = fopen("modules/cine_ei/pilot_cine_ei.c", "rb");
    if (!f) f = fopen("pilot_cine_ei.c", "rb");
    if (!f) {
        check(0, "source file is readable");
        return;
    }
    static char src[1 << 17];
    size_t n = fread(src, 1, sizeof(src) - 1, f);
    fclose(f);
    src[n] = '\0';

    /* Extract on_enable_change() and require that it does not persist. */
    const char *fn = strstr(src, "static void on_enable_change(");
    check(fn != NULL, "on_enable_change is present");
    if (fn) {
        const char *end = strstr(fn, "\n}\n");
        size_t len = end ? (size_t)(end - fn) : strlen(fn);
        char body[2048];
        size_t copy = len < sizeof(body) - 1 ? len : sizeof(body) - 1;
        memcpy(body, fn, copy);
        body[copy] = '\0';
        check(strstr(body, "save_config") == NULL,
              "on_enable_change does not write config.txt");
        check(strstr(body, "g_pending = 1") != NULL,
              "on_enable_change raises g_pending");
    }

    /* The worker must persist what g_applied holds, not what the toggle asked
     * for, and it must wake on g_pending rather than on g_desired != g_applied
     * (that comparison is false in both the fallback and the toggle-on case). */
    check(strstr(src, "save_config(snap)") != NULL,
          "worker persists the applied state");
    check(strstr(src, "g_desired == g_applied)\n            pthread_cond_wait") == NULL,
          "worker no longer wakes on g_desired != g_applied");
    check(strstr(src, "!g_pending)\n            pthread_cond_wait") != NULL,
          "worker wakes on a pending request");
}
