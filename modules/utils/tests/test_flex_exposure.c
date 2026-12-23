/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Host-side unit test for the Flexible Exposure RAM unlock.
 *
 * Builds a sparse fake a6700 memory image (fake appFw base + fake
 * unordered_map + fake heap nodes) and runs the exact camera patch logic
 * against it through the injected memory primitives:
 *   1. offset tables match the a6700 FW 2.00 spec
 *   2. stock state is detected as ORIGINAL
 *   3. apply unlocks every static site and decrements each counter by exactly 1
 *   4. counters that reach zero clear their flag, counters that stay non-zero
 *      keep it (no exclusion_manager underflow)
 *   5. apply is idempotent (second run writes nothing)
 *   6. revert restores the exact stock bytes
 *   7. a single foreign byte aborts the whole apply with zero writes
 *   8. a bad descriptor slot aborts with zero writes
 *   9. an absurd counter value is refused before any decrement
 *  10. neighbouring bytes around each menu site are never touched
 *      (regression guard against the earlier 2-byte write)
 *
 * Build (Linux / macOS / Windows with clang or gcc):
 *   cc -std=c11 -Wall -Wextra -UNDEBUG -DFLEX_EXPOSURE_HOST_TEST \
 *      -I ../../../patch -I ../../../sdk \
 *      modules/utils/tests/test_flex_exposure.c -o /tmp/test_flex -pthread
 */

#define _POSIX_C_SOURCE 200809L
#define FLEX_EXPOSURE_HOST_TEST 1

#include "../util_flex_exposure.c"

#include <assert.h>
#include <stdlib.h>

/* ---------- Sparse fake memory image ---------- */

#define FAKE_BASE        0x100000000ull
#define FAKE_RX_END      (FAKE_BASE + 0x4488EEDull)
#define FAKE_RW_START    (FAKE_BASE + 0x4499AA0ull)
#define FAKE_RW_END      (FAKE_BASE + 0x148E8BC0ull)
#define FAKE_HEAP_START  0x200000000ull
#define FAKE_HEAP_END    (FAKE_HEAP_START + 0x100000ull)

#define PAGE_SIZE        4096u
#define PAGE_COUNT       ((size_t)((FAKE_HEAP_END - FAKE_BASE) / PAGE_SIZE))

static uint8_t **g_pages;        /* lazily allocated 4 KB pages, NULL = all zero */

static PilotApProcMaps g_maps;
static int g_mprotect_calls;
static int g_fail_next_mprotect;

int flex_test_mprotect(void *addr, size_t len, int prot)
{
    (void)addr;
    (void)len;
    (void)prot;
    ++g_mprotect_calls;
    if (g_fail_next_mprotect) {
        g_fail_next_mprotect = 0;
        return -1;
    }
    return 0;
}

int flex_test_load_maps(PilotApProcMaps *maps)
{
    *maps = g_maps;
    return 1;
}

/* Map a fake camera address into the sparse image; unallocated pages are
 * created on first access and read as zero before that. */
static uint8_t *img_at(uint64_t addr)
{
    assert(addr >= FAKE_BASE && addr < FAKE_HEAP_END);
    size_t idx = (size_t)((addr - FAKE_BASE) / PAGE_SIZE);
    size_t off = (size_t)((addr - FAKE_BASE) % PAGE_SIZE);
    if (!g_pages[idx]) {
        g_pages[idx] = (uint8_t *)calloc(1, PAGE_SIZE);
        assert(g_pages[idx] != NULL);
    }
    return g_pages[idx] + off;
}

static void put_u32(uint64_t addr, uint32_t v)
{
    memcpy(img_at(addr), &v, 4);
}

static void put_u64(uint64_t addr, uint64_t v)
{
    memcpy(img_at(addr), &v, 8);
}

static uint32_t get_u32(uint64_t addr)
{
    uint32_t v;
    memcpy(&v, img_at(addr), 4);
    return v;
}

/* ---- Injected memory primitives: redirect camera addresses into g_pages ----
 * Same semantics as the camera-side atomic wrappers, so the patch logic under
 * test is byte-for-byte the logic that ships in the .so. */

uint8_t flex_test_rd8(uint64_t addr)
{
    return *img_at(addr);
}

uint32_t flex_test_rd32(uint64_t addr)
{
    uint32_t v;
    memcpy(&v, img_at(addr), 4);
    return v;
}

uint64_t flex_test_rd64(uint64_t addr)
{
    uint64_t v;
    memcpy(&v, img_at(addr), 8);
    return v;
}

void flex_test_wr8(uint64_t addr, uint8_t val)
{
    *img_at(addr) = val;
}

/* atomic sub_fetch semantics: returns the value AFTER the decrement */
uint32_t flex_test_dec32(uint64_t addr)
{
    uint32_t v = flex_test_rd32(addr);
    v -= 1u;
    memcpy(img_at(addr), &v, 4);
    return v;
}

/* atomic add_fetch semantics: returns the value AFTER the increment */
uint32_t flex_test_inc32(uint64_t addr)
{
    uint32_t v = flex_test_rd32(addr);
    v += 1u;
    memcpy(img_at(addr), &v, 4);
    return v;
}

/* Fake unordered_map node: the walker only reads next@0, key@8 and value@12,
 * which is exactly what this layout reproduces. */
static uint64_t make_node(uint32_t key, uint8_t value, uint64_t next)
{
    uint64_t node = FAKE_HEAP_START + 0x1000ull + (uint64_t)key * 0x100ull;
    put_u64(node, next);
    put_u32(node + 8ull, key);
    *img_at(node + 12ull) = value;
    return node;
}

/* One fake bucket array for the support map and nested option maps. */
#define FAKE_BUCKETS     16u
#define FAKE_MAP_ROOT    (FAKE_BASE + flex_exposure_support_map_off())
#define FAKE_OPT_ROOT    (FAKE_BASE + flex_exposure_option_map_off())
#define FAKE_OPT2_ROOT   (FAKE_BASE + flex_exposure_option_map2_off())

/* Sentinel written next to every menu site, so we can prove the patch never
 * writes a word wider than the single permission byte it owns. */
#define NEIGHBOUR_TAG    0xA5u

static void build_image(void)
{
    g_pages = (uint8_t **)calloc(PAGE_COUNT, sizeof(uint8_t *));
    assert(g_pages != NULL);

    /* Fake /proc/self/maps: RX segment, RW segment, heap arena. */
    memset(&g_maps, 0, sizeof(g_maps));
    g_maps.entries[0] = (PilotApMapEntry){ FAKE_BASE, FAKE_RX_END, 0x5u };        /* R-X */
    g_maps.entries[1] = (PilotApMapEntry){ FAKE_RW_START, FAKE_RW_END, 0x3u };   /* RW- */
    g_maps.entries[2] = (PilotApMapEntry){ FAKE_HEAP_START, FAKE_HEAP_END, 0x3u };
    g_maps.count = 3;
    g_maps.appfw_base = FAKE_BASE;

    /* (a) .rodata sites: guard PID at off-4, availability byte 0x00. */
    for (uint32_t i = 0; i < FLEX_RO_SITE_COUNT; ++i) {
        uint64_t addr = FAKE_BASE + flex_exposure_ro_site(i);
        put_u32(addr - 4ull, flex_exposure_ro_guard_pid(i));
        *img_at(addr) = 0x00u;
    }

    /* (b) .data.rel.ro menu permission bytes: 0x00, with tagged neighbours. */
    for (uint32_t i = 0; i < FLEX_MENU_SITE_COUNT; ++i) {
        uint64_t addr = FAKE_BASE + flex_exposure_menu_site(i);
        *img_at(addr - 1ull) = NEIGHBOUR_TAG;
        *img_at(addr) = 0x00u;
        *img_at(addr + 1ull) = NEIGHBOUR_TAG;
    }

    /* (c) descriptor slot holds the relocated flag address; counters start at
     *     2 for even pairs and 1 for odd pairs so both branches are covered. */
    const FlexPairSite *pairs = flex_exposure_pair_sites();
    for (uint32_t i = 0; i < FLEX_PAIR_COUNT; ++i) {
        uint32_t ctr = (i % 2u == 0u) ? 2u : 1u;
        put_u32(FAKE_BASE + pairs[i].counter_off, ctr);
        *img_at(FAKE_BASE + pairs[i].flag_off) = 1u;
        put_u64(FAKE_BASE + pairs[i].slot_off, FAKE_BASE + pairs[i].flag_off);
    }

    /* Support map: bucket array + one node per PID, chained inside its bucket. */
    uint64_t buckets = FAKE_HEAP_START;
    put_u64(FAKE_MAP_ROOT, buckets);
    put_u64(FAKE_MAP_ROOT + 8ull, FAKE_BUCKETS);

    uint64_t head[FAKE_BUCKETS] = {0};
    for (uint32_t i = 0; i < FLEX_PID_COUNT; ++i) {
        uint32_t pid = flex_exposure_pid(i);
        uint64_t bucket = (uint64_t)pid % FAKE_BUCKETS;
        uint64_t node = make_node(pid, 0u, head[bucket]);
        head[bucket] = node;
    }
    for (uint32_t b = 0; b < FAKE_BUCKETS; ++b) {
        if (!head[b])
            continue;
        /* before-begin node: next@0 = first real node; bucket slot points at it */
        uint64_t pred = FAKE_HEAP_START + 0x800ull + (uint64_t)b * 0x40ull;
        put_u64(pred, head[b]);
        put_u64(buckets + (uint64_t)b * 8ull, pred);
    }

    /* Nested option maps (10 video custom keys x 3 enum values).
     * Place the last PID in the secondary map to exercise fallback lookup. */
    uint64_t opt_buckets = FAKE_HEAP_START + 0x40000ull;
    uint64_t opt2_buckets = FAKE_HEAP_START + 0x41000ull;
    put_u64(FAKE_OPT_ROOT, opt_buckets);
    put_u64(FAKE_OPT_ROOT + 8ull, FAKE_BUCKETS);
    put_u64(FAKE_OPT2_ROOT, opt2_buckets);
    put_u64(FAKE_OPT2_ROOT + 8ull, FAKE_BUCKETS);

    const FlexOptSite *opts = flex_exposure_opt_sites();
    uint64_t opt_head[FAKE_BUCKETS] = {0};
    uint64_t opt2_head[FAKE_BUCKETS] = {0};
    uint64_t heap_cur = FAKE_HEAP_START + 0x42000ull;
    for (uint32_t i = 0; i < FLEX_OPT_SITE_COUNT; ++i) {
        uint32_t pid = opts[i].pid;
        uint32_t ev = opts[i].enum_val;
        int use_map2 = (pid == 0x0624u);
        uint64_t *heads = use_map2 ? opt2_head : opt_head;
        uint64_t bucket = (uint64_t)pid % FAKE_BUCKETS;

        /* Find or create outer node for `pid`. */
        uint64_t outer = heads[bucket];
        while (outer && get_u32(outer + 8ull) != pid)
            outer = flex_rd64(outer);
        if (!outer) {
            outer = heap_cur;
            heap_cur += 0x40ull;
            put_u64(outer, heads[bucket]);
            put_u32(outer + 8ull, pid);
            uint64_t ibuckets = heap_cur;
            heap_cur += FAKE_BUCKETS * 8ull;
            put_u64(outer + 16ull, ibuckets);
            put_u64(outer + 24ull, FAKE_BUCKETS);
            heads[bucket] = outer;
        }
        uint64_t ibuckets = flex_rd64(outer + 16ull);
        uint64_t ib = (uint64_t)ev % FAKE_BUCKETS;
        uint64_t old_ipred = flex_rd64(ibuckets + ib * 8ull);
        uint64_t old_first = old_ipred ? flex_rd64(old_ipred) : 0ull;
        uint64_t inner = heap_cur;
        heap_cur += 0x20ull;
        put_u64(inner, old_first);
        put_u32(inner + 8ull, ev);
        *img_at(inner + 12ull) = 0u;
        if (!old_ipred) {
            uint64_t ipred = heap_cur;
            heap_cur += 0x20ull;
            put_u64(ipred, inner);
            put_u64(ibuckets + ib * 8ull, ipred);
        } else {
            put_u64(old_ipred, inner);
        }
    }
    for (uint32_t b = 0; b < FAKE_BUCKETS; ++b) {
        if (opt_head[b]) {
            uint64_t pred = heap_cur;
            heap_cur += 0x20ull;
            put_u64(pred, opt_head[b]);
            put_u64(opt_buckets + (uint64_t)b * 8ull, pred);
        }
        if (opt2_head[b]) {
            uint64_t pred = heap_cur;
            heap_cur += 0x20ull;
            put_u64(pred, opt2_head[b]);
            put_u64(opt2_buckets + (uint64_t)b * 8ull, pred);
        }
    }
}

static void free_image(void)
{
    for (size_t i = 0; i < PAGE_COUNT; ++i)
        free(g_pages[i]);
    free(g_pages);
    g_pages = NULL;
}

/* ---------- Assertions ---------- */

static void assert_static_sites(uint8_t expected)
{
    for (uint32_t i = 0; i < FLEX_RO_SITE_COUNT; ++i)
        assert((*img_at(FAKE_BASE + flex_exposure_ro_site(i))) == expected);
    for (uint32_t i = 0; i < FLEX_MENU_SITE_COUNT; ++i)
        assert((*img_at(FAKE_BASE + flex_exposure_menu_site(i))) == expected);
}

static void assert_neighbours_untouched(void)
{
    for (uint32_t i = 0; i < FLEX_MENU_SITE_COUNT; ++i) {
        uint64_t addr = FAKE_BASE + flex_exposure_menu_site(i);
        assert((*img_at(addr - 1ull)) == NEIGHBOUR_TAG);
        assert((*img_at(addr + 1ull)) == NEIGHBOUR_TAG);
    }
}

static void assert_pairs_stock(const FlexPairSite *pairs)
{
    for (uint32_t i = 0; i < FLEX_PAIR_COUNT; ++i) {
        uint32_t orig = (i % 2u == 0u) ? 2u : 1u;
        assert(get_u32(FAKE_BASE + pairs[i].counter_off) == orig);
        assert((*img_at(FAKE_BASE + pairs[i].flag_off)) == 1u);
    }
}

/* Same as above but tolerates one pair that the test deliberately poisoned
 * with a non-stock counter, so a rollback assertion can exclude it. */
static void assert_pairs_stock_except(const FlexPairSite *pairs, uint32_t skip)
{
    for (uint32_t i = 0; i < FLEX_PAIR_COUNT; ++i) {
        if (i == skip)
            continue;
        uint32_t orig = (i % 2u == 0u) ? 2u : 1u;
        assert(get_u32(FAKE_BASE + pairs[i].counter_off) == orig);
        assert((*img_at(FAKE_BASE + pairs[i].flag_off)) == 1u);
    }
}

int main(void)
{
    char detail[96];
    PilotApi api = { 0 };

    setvbuf(stdout, NULL, _IONBF, 0);
    build_image();

    /* 1. offset tables match the a6700 FW 2.00 spec */
    assert(flex_exposure_support_map_off() == 0x138BD888ull);
    assert(flex_exposure_option_map_off() == 0x138BD930ull);
    assert(flex_exposure_option_map2_off() == 0x138BD968ull);
    assert(flex_exposure_pid(0) == 0x0497u);
    assert(flex_exposure_ro_site(0) == 0x03773420ull);
    assert(flex_exposure_ro_guard_pid(0) == 0x0000u);
    assert(flex_exposure_ro_site(39) == 0x03F172BCull);
    assert(flex_exposure_ro_guard_pid(39) == 0x0497u);
    assert(flex_exposure_menu_site(0) == 0x04BE5EDAu);
    assert(flex_exposure_menu_site(FLEX_MENU_SITE_COUNT) == 0u);
    assert(flex_exposure_ro_site(FLEX_RO_SITE_COUNT) == 0u);
    assert(flex_exposure_pid(FLEX_PID_COUNT) == 0u);
    puts("offsets : tables match the a6700 FW 2.00 spec");

    /* 2. stock state */
    PilotFlexState st = flex_exposure_status(&api, detail, sizeof(detail));
    printf("stock   : state=%d detail=%s\n", (int)st, detail);
    assert(st == PILOT_FLEX_STATE_ORIGINAL);

    /* 3. apply */
    assert(flex_exposure_apply(&api, detail, sizeof(detail)) == 1);
    printf("apply   : %s (mprotect calls=%d)\n", detail, g_mprotect_calls);
    assert(g_flex.applied == 1);
    assert_static_sites(0x01u);
    assert_neighbours_untouched();

    const FlexPairSite *pairs = flex_exposure_pair_sites();
    for (uint32_t i = 0; i < FLEX_PAIR_COUNT; ++i) {
        uint32_t orig = (i % 2u == 0u) ? 2u : 1u;
        uint32_t now = get_u32(FAKE_BASE + pairs[i].counter_off);
        uint8_t flag = (*img_at(FAKE_BASE + pairs[i].flag_off));
        assert(now == orig - 1u);
        assert(flag == (uint8_t)(now != 0u));
    }
    printf("pairs   : counters decremented by 1, flags follow counter!=0\n");

    st = flex_exposure_status(&api, detail, sizeof(detail));
    printf("applied : state=%d detail=%s\n", (int)st, detail);
    assert(st == PILOT_FLEX_STATE_APPLIED);

    /* 4. idempotent second apply */
    int mprot_before = g_mprotect_calls;
    assert(flex_exposure_apply(&api, detail, sizeof(detail)) == 1);
    printf("reapply : %s (extra mprotect calls=%d)\n", detail, g_mprotect_calls - mprot_before);
    assert(g_mprotect_calls == mprot_before);
    assert(strcmp(detail, "already_applied") == 0);

    /* 5. revert restores exact stock bytes */
    assert(flex_exposure_revert(&api, detail, sizeof(detail)) == 1);
    printf("revert  : %s\n", detail);
    assert(g_flex.applied == 0);
    assert_static_sites(0x00u);
    assert_neighbours_untouched();
    assert_pairs_stock(pairs);
    st = flex_exposure_status(&api, detail, sizeof(detail));
    printf("stock   : state=%d detail=%s\n", (int)st, detail);
    assert(st == PILOT_FLEX_STATE_ORIGINAL);

    /* 6. foreign byte in a .rodata site aborts with zero writes */
    *img_at(FAKE_BASE + flex_exposure_ro_site(1)) = 0x55u;
    st = flex_exposure_status(&api, detail, sizeof(detail));
    printf("foreign : state=%d detail=%s\n", (int)st, detail);
    assert(st == PILOT_FLEX_STATE_CONFLICT);
    assert(flex_exposure_apply(&api, detail, sizeof(detail)) == 0);
    printf("abort   : %s\n", detail);
    assert(strcmp(detail, "static_guard_mismatch") == 0);
    assert(g_flex.applied == 0);
    assert_neighbours_untouched();
    assert_pairs_stock(pairs);
    *img_at(FAKE_BASE + flex_exposure_ro_site(1)) = 0x00u;

    /* 7. a descriptor slot pointing somewhere else aborts too */
    put_u64(FAKE_BASE + pairs[3].slot_off, FAKE_BASE + 0x1234ull);
    st = flex_exposure_status(&api, detail, sizeof(detail));
    printf("badslot : state=%d detail=%s\n", (int)st, detail);
    assert(st == PILOT_FLEX_STATE_CONFLICT);
    assert(flex_exposure_apply(&api, detail, sizeof(detail)) == 0);
    printf("abort   : %s\n", detail);
    assert(strcmp(detail, "pair_guard_mismatch") == 0);
    put_u64(FAKE_BASE + pairs[3].slot_off, FAKE_BASE + pairs[3].flag_off);

    /* 8. a foreign byte in a menu site aborts as well (single-byte guard) */
    *img_at(FAKE_BASE + flex_exposure_menu_site(7)) = 0x77u;
    assert(flex_exposure_apply(&api, detail, sizeof(detail)) == 0);
    printf("menugrd : %s\n", detail);
    assert(strcmp(detail, "static_guard_mismatch") == 0);
    assert(g_flex.applied == 0);
    assert_neighbours_untouched();
    *img_at(FAKE_BASE + flex_exposure_menu_site(7)) = 0x00u;

    /* 9. an absurd counter value is refused before any decrement */
    put_u32(FAKE_BASE + pairs[5].counter_off, FLEX_COUNTER_MAX + 1u);
    assert(flex_exposure_apply(&api, detail, sizeof(detail)) == 0);
    printf("ctrguard: %s\n", detail);
    assert(strcmp(detail, "pair_guard_mismatch") == 0);
    put_u32(FAKE_BASE + pairs[5].counter_off, 1u);

    /* 10. a counter that would underflow is refused, and the pairs already
     *     decremented are rolled back to their exact original values */
    put_u32(FAKE_BASE + pairs[9].counter_off, 0u);
    assert(flex_exposure_apply(&api, detail, sizeof(detail)) == 0);
    printf("underflw: %s\n", detail);
    assert(strncmp(detail, "pair_precheck_failed", 20) == 0);
    assert(g_flex.applied == 0);
    assert_static_sites(0x00u);
    assert_neighbours_untouched();
    assert_pairs_stock_except(pairs, 9u);
    assert(get_u32(FAKE_BASE + pairs[9].counter_off) == 0u);
    put_u32(FAKE_BASE + pairs[9].counter_off, 1u);

    /* 11. an mprotect failure on a read-only site rolls everything back */
    g_fail_next_mprotect = 1;
    assert(flex_exposure_apply(&api, detail, sizeof(detail)) == 0);
    printf("mprotfl : %s\n", detail);
    assert(strncmp(detail, "mprotect_ro_failed", 18) == 0);
    assert(g_flex.applied == 0);
    assert_static_sites(0x00u);
    assert_neighbours_untouched();
    assert_pairs_stock(pairs);

    /* 12. offset tables are internally consistent */
    for (uint32_t i = 0; i < FLEX_PAIR_COUNT; ++i) {
        assert(pairs[i].counter_off != 0u);
        assert(pairs[i].flag_off != 0u);
        assert(pairs[i].slot_off != 0u);
        assert(pairs[i].pid == 0x0497u || pairs[i].pid == 0x050Cu ||
               pairs[i].pid == 0x050Du || pairs[i].pid == 0x050Eu);
    }
    for (uint32_t i = 0; i < FLEX_MENU_SITE_COUNT; ++i)
        assert(flex_exposure_menu_site(i) != 0u);

    free_image();
    puts("flex_exposure host tests passed");
    return 0;
}
