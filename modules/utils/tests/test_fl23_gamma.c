#define _GNU_SOURCE
#ifndef _WIN32
#define PILOT_CPMEM_LOCK_PATH "/tmp/pilot_test_fl23_cp_alloc.lock"
#endif
#define FL23_FIND_APPFW_BASE() test_get_mock_ap_base()
#define FL23_SKIP_TITLE_HOOK 1

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

static uint64_t g_test_mock_ap_base = 0u;
static uint64_t test_get_mock_ap_base(void)
{
    return g_test_mock_ap_base;
}

#include "../util_fl23.c"

/* --- Original gamma tests --- */
static size_t file_size;
static PilotStatus read_test(const PilotFileApi *file, const char *name, void *buf,
                             size_t cap, size_t *len)
{
    (void)file;
    (void)name;
    assert(file_size <= cap);
    for (size_t i = 0; i < file_size; ++i)
        ((uint8_t *)buf)[i] = 1 + i / FL23_CURVE_BYTES;
    *len = file_size;
    return PILOT_STATUS_OK;
}

static void test_gamma_existing(void)
{
    const Fl23CpSpan *first = &kFl23CpSpans[31];
    assert(first->va == FL23_GAMMA_VA);
    const uint8_t *base = kFl23CpPatchBlob + first->offset;
    uint8_t out[FL23_GAMMA_SIZE];
    for (unsigned i = 0; i < 14; ++i) {
        uint32_t ptr;
        memcpy(&ptr, base + 0xe40 + 4*i, 4);
        assert(ptr == FL23_GAMMA_VA + (i/7*2 + (i%7 == 6))*576);
    }
    for (int a = 0; a <= 2; ++a)
        for (int b = 0; b <= 2; ++b) {
            memcpy(out, base, sizeof(out));
            assert(build_gamma_slot(NULL, out, 0, a, NULL));
            assert(build_gamma_slot(NULL, out, 1, b, NULL));
            assert(!memcmp(out, base + (a == 2)*1152, 1152));
            assert(!memcmp(out+1152, base + (b != 1)*1152, 1152));
        }
    PilotFileApi file = {.read_bytes = read_test};
    PilotApi api = {.file = &file};
    Fl23Preset preset = {.gamma = "test.bin"};
    for (unsigned slot = 0; slot < 2; ++slot) {
        for (file_size = 576; file_size <= 2304; file_size *= 2) {
            memcpy(out, base, sizeof(out));
            assert(build_gamma_slot(&api, out, slot, 3, &preset));
            for (unsigned i = 0; i < sizeof(out); ++i) {
                unsigned expected = i/1152 == slot ? 1 + (i%file_size)/576 : base[i];
                assert(out[i] == expected);
            }
        }
        file_size = 575;
        assert(!build_gamma_slot(&api, out, slot, 3, &preset));
    }
}

/* --- Mock CP memory + UIPC trigger harness --- */
typedef enum {
    OP_NONE = 0,
    OP_SCRATCH,
    OP_MAP_STUB,
    OP_DCACHE_STUB,
    OP_WRITE8_STUB,
    OP_CP_DATA,
    OP_GAMMA,
    OP_CP_CODE,
    OP_COLOR
} MockOpKind;

typedef struct {
    MockOpKind kind;
    uint32_t   va;
    size_t     len;
    uint32_t   arg0;
    uint32_t   arg1;
} MockOpEvent;

typedef struct {
    uint8_t  l1_11[4];
    uint8_t  l2_tbl[0x400];
    uint8_t  scratch[64];
    uint8_t  trigger[4];
    uint8_t  code_region[0x00B00000u]; /* 0x00100000..0x00C00000 */
    uint8_t  tail_region[0x2000u];     /* 0x011D8000..0x011DA000 */
    uint8_t  u01[FL23_UNIT01_SIZE];
    uint8_t  u0d[FL23_UNIT0D_SIZE];
    MockOpEvent events[1024];
    size_t      event_count;
    size_t      map_stub_runs;
    size_t      dcache_stub_runs;
    size_t      write8_stub_runs;
    int         simulate_cp_dirty_b1_b6;
    uint8_t     expected_b1_b7[7];
    char        last_log[256];
} MockCpState;

static MockCpState g_mock_cp;
static uint8_t *g_mock_ap_page = NULL;

static uint8_t *mock_resolve_va(uint32_t va, size_t len)
{
    uint32_t end = va + (uint32_t)len;
    assert(end >= va);
    if (va == 0x01AD4044u && len == 4u)
        return g_mock_cp.l1_11;
    if (va >= 0x01AD8000u && end <= 0x01AD8400u)
        return g_mock_cp.l2_tbl + (va - 0x01AD8000u);
    if (va >= 0x00C12FC0u && end <= 0x00C13000u)
        return g_mock_cp.scratch + (va - 0x00C12FC0u);
    if (va == 0x004A7E7Au && len == 4u)
        return g_mock_cp.trigger;
    if (va >= 0x00100000u && end <= 0x00C00000u)
        return g_mock_cp.code_region + (va - 0x00100000u);
    if (va >= 0x011D8000u && end <= 0x011DA000u)
        return g_mock_cp.tail_region + (va - 0x011D8000u);
    if (va >= FL23_UNIT01_VA && end <= FL23_UNIT01_VA + FL23_UNIT01_SIZE)
        return g_mock_cp.u01 + (va - FL23_UNIT01_VA);
    if (va >= FL23_UNIT0D_VA && end <= FL23_UNIT0D_VA + FL23_UNIT0D_SIZE)
        return g_mock_cp.u0d + (va - FL23_UNIT0D_VA);
    return NULL;
}

static void record_op(MockOpKind kind, uint32_t va, size_t len, uint32_t arg0, uint32_t arg1)
{
    assert(g_mock_cp.event_count < ARRAY_LEN(g_mock_cp.events));
    MockOpEvent *e = &g_mock_cp.events[g_mock_cp.event_count++];
    e->kind = kind;
    e->va = va;
    e->len = len;
    e->arg0 = arg0;
    e->arg1 = arg1;
}

static PilotStatus mock_cp_read(uint64_t cp_address, void *output, size_t length)
{
    uint8_t *p = mock_resolve_va((uint32_t)cp_address, length);
    if (!p)
        return PILOT_STATUS_RANGE;
    memcpy(output, p, length);
    return PILOT_STATUS_OK;
}

static PilotStatus mock_log_emit(const char *msg)
{
    if (msg)
        snprintf(g_mock_cp.last_log, sizeof(g_mock_cp.last_log), "%s", msg);
    return PILOT_STATUS_OK;
}

static struct PilotLogApi g_mock_log_api = {
    .print = mock_log_emit,
};

static PilotStatus mock_cp_patch(uint64_t cp_address, const void *expected,
                                 const void *replacement, size_t length)
{
    uint32_t va = (uint32_t)cp_address;
    uint8_t *p = mock_resolve_va(va, length);
    if (!p)
        return PILOT_STATUS_RANGE;
    if (expected && memcmp(p, expected, length) != 0)
        return PILOT_STATUS_CONFLICT;

    /* Assert PCIDMA never writes into shared boundary cache line [0x011D82A0, 0x011D82C0) */
    uint32_t end_va = va + (uint32_t)length;
    if (va != 0x00C12FC0u && va != 0x004A7E7Au) {
        assert(end_va <= 0x011D82A0u || va >= 0x011D82C0u);
    }

    memcpy(p, replacement, length);

    if (va == 0x00C12FC0u) {
        record_op(OP_SCRATCH, va, length, 0u, 0u);
    } else if (va == 0x004A7E7Au) {
        if (memcmp(replacement, kPilotCpTarget_a6700_fw200.trigger_patch_bytes, 4u) == 0) {
            if (memcmp(g_mock_cp.scratch, kFl23MapPageStubTemplate, 56u) == 0) {
                uint32_t pte_va = pilot_cpmem_rd_le32(g_mock_cp.scratch + 56u);
                uint32_t new_pte = pilot_cpmem_rd_le32(g_mock_cp.scratch + 60u);
                uint8_t *pte_ptr = mock_resolve_va(pte_va, 4u);
                assert(pte_ptr != NULL);
                if (pilot_cpmem_rd_le32(pte_ptr) == 0u)
                    pilot_cpmem_wr_le32(pte_ptr, new_pte);
                ++g_mock_cp.map_stub_runs;
                record_op(OP_MAP_STUB, pte_va, 4u, new_pte, 0u);
            } else if (memcmp(g_mock_cp.scratch, kFl23DcacheFlushStubTemplate, 40u) == 0) {
                assert(pilot_cpmem_rd_le32(g_mock_cp.scratch + 32u) == FL23_CP_DCACHE_CI_FN);
                assert(pilot_cpmem_rd_le32(g_mock_cp.scratch + 36u) == FL23_CP_CACHE_OBJ_VA);
                uint32_t s_va = pilot_cpmem_rd_le32(g_mock_cp.scratch + 40u);
                uint32_t flush_len = pilot_cpmem_rd_le32(g_mock_cp.scratch + 44u);
                ++g_mock_cp.dcache_stub_runs;
                record_op(OP_DCACHE_STUB, s_va, flush_len, s_va, s_va + flush_len);
            } else if (memcmp(g_mock_cp.scratch, kFl23Write8AndFlushStubTemplate, 44u) == 0) {
                assert(pilot_cpmem_rd_le32(g_mock_cp.scratch + 56u) == FL23_CP_CACHE_OBJ_VA);
                assert(pilot_cpmem_rd_le32(g_mock_cp.scratch + 60u) == FL23_CP_DCACHE_CI_FN);
                uint32_t dst_va = pilot_cpmem_rd_le32(g_mock_cp.scratch + 44u);
                uint8_t *dst_ptr = mock_resolve_va(dst_va, 8u);
                assert(dst_ptr != NULL);
                memcpy(dst_ptr, g_mock_cp.scratch + 48u, 8u);
                if (g_mock_cp.simulate_cp_dirty_b1_b6) {
                    /* Concurrent CP writes to 0x011D82B2 / 0x011D82B6 in same cache line */
                    g_mock_cp.expected_b1_b7[1] ^= 0x11u;
                    g_mock_cp.expected_b1_b7[5] ^= 0x22u;
                    memcpy(mock_resolve_va(0x011D82B1u, 7u), g_mock_cp.expected_b1_b7, 7u);
                }
                ++g_mock_cp.write8_stub_runs;
                record_op(OP_WRITE8_STUB, dst_va, 8u,
                          pilot_cpmem_rd_le32(g_mock_cp.scratch + 48u),
                          pilot_cpmem_rd_le32(g_mock_cp.scratch + 52u));
            } else {
                assert(0 && "unexpected scratch stub triggered");
            }
        }
    } else if (va >= FL23_GAMMA_VA && va < FL23_GAMMA_VA + FL23_GAMMA_SIZE) {
        record_op(OP_CP_DATA, va, length, 0u, 0u);
    } else if (va >= 0x011D8000u && va < 0x011DA000u) {
        record_op(OP_CP_DATA, va, length, 0u, 0u);
    } else if (va >= 0x00100000u && va < 0x00C00000u) {
        record_op(OP_CP_CODE, va, length, 0u, 0u);
    } else if (va >= FL23_UNIT01_VA && va < FL23_UNIT0D_VA + FL23_UNIT0D_SIZE) {
        record_op(OP_COLOR, va, length, 0u, 0u);
    }
    return PILOT_STATUS_OK;
}

static void init_mock_env(int preflashed)
{
    memset(&g_mock_cp, 0, sizeof(g_mock_cp));
    memset(&g_fl23, 0, sizeof(g_fl23));

    if (!g_mock_ap_page) {
        void *pg = mmap(NULL, 4096u, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        assert(pg != MAP_FAILED);
        g_mock_ap_page = (uint8_t *)pg;
        g_test_mock_ap_base = (uint64_t)(uintptr_t)pg - (FL23_AP_OFF & ~0xFFFULL);
    }
    assert(mprotect(g_mock_ap_page, 4096u, PROT_READ | PROT_WRITE) == 0);
    memcpy(g_mock_ap_page + (FL23_AP_OFF & 0xFFFULL),
           preflashed ? kFl23ApPatch : kFl23ApStock, FL23_AP_LEN);
    assert(mprotect(g_mock_ap_page, 4096u, PROT_READ | PROT_EXEC) == 0);

    pilot_cpmem_wr_le32(g_mock_cp.l1_11, 0x01AD8001u);
    pilot_cpmem_wr_le32(g_mock_cp.l2_tbl + 0xD8u * 4u, FL23_CP_PTE_D8_EXP);
    pilot_cpmem_wr_le32(g_mock_cp.l2_tbl + 0xD9u * 4u, preflashed ? FL23_CP_PTE_D9_NEW : 0u);
    pilot_cpmem_wr_le32(g_mock_cp.l2_tbl + 0xDAu * 4u, FL23_CP_PTE_DA_EXP);
    memcpy(g_mock_cp.trigger, kPilotCpTarget_a6700_fw200.trigger_orig_bytes, 4u);

    /* Fill code_region with distinctive pattern so pair-gap preservation is verified */
    for (size_t i = 0; i < sizeof(g_mock_cp.code_region); ++i)
        g_mock_cp.code_region[i] = (uint8_t)(0xA5u ^ (i & 0xFFu));
    /* Fill Sony .data tail boundary [0x011D82A0..0x011D82B8) */
    for (uint32_t va = 0x011D82A0u; va < 0x011D82B8u; ++va)
        *mock_resolve_va(va, 1u) = (uint8_t)(va & 0xFFu);
    memcpy(g_mock_cp.expected_b1_b7, mock_resolve_va(0x011D82B1u, 7u), 7u);

    const uint8_t *blob = preflashed ? kFl23CpPatchBlob : kFl23CpStockBlob;
    for (size_t i = 0; i < ARRAY_LEN(kFl23CpSpans); ++i) {
        const Fl23CpSpan *sp = &kFl23CpSpans[i];
        uint8_t *dst = mock_resolve_va(sp->va, sp->len);
        assert(dst != NULL);
        memcpy(dst, blob + sp->offset, sp->len);
    }
    for (size_t i = 0; i < ARRAY_LEN(kFl23ColorSpans); ++i) {
        const Fl23CpSpan *sp = &kFl23ColorSpans[i];
        uint8_t *dst = mock_resolve_va(sp->va, sp->len);
        assert(dst != NULL);
        memcpy(dst, kFl23ColorStockBlob + sp->offset, sp->len);
    }
}

static PilotApi make_mock_api(PilotCpMemApi *cp_out)
{
    memset(cp_out, 0, sizeof(*cp_out));
    cp_out->read = mock_cp_read;
    cp_out->patch = mock_cp_patch;
    PilotApi api = {0};
    api.cp_mem = cp_out;
    api.log = &g_mock_log_api;
    return api;
}

static int has_flush_event(uint32_t va_start, uint32_t va_end)
{
    uint32_t as = va_start & ~31u;
    uint32_t ae = (va_end + 31u) & ~31u;
    for (size_t i = 0; i < g_mock_cp.event_count; ++i) {
        const MockOpEvent *e = &g_mock_cp.events[i];
        if (e->kind == OP_DCACHE_STUB && e->arg0 == as && e->arg1 == ae)
            return 1;
    }
    return 0;
}

static void assert_pair_gaps_intact(void)
{
    static const size_t pair_first[] = {15u, 17u, 19u, 29u};
    for (size_t k = 0; k < ARRAY_LEN(pair_first); ++k) {
        const Fl23CpSpan *sa = &kFl23CpSpans[pair_first[k]];
        const Fl23CpSpan *sb = &kFl23CpSpans[pair_first[k] + 1u];
        for (uint32_t va = sa->va + sa->len; va < sb->va; ++va) {
            uint8_t *p = mock_resolve_va(va, 1u);
            uint8_t exp = (uint8_t)(0xA5u ^ ((va - 0x00100000u) & 0xFFu));
            assert(*p == exp);
        }
    }
}

static void test_stock_cp_apply_and_revert(void)
{
    init_mock_env(0);
    g_mock_cp.simulate_cp_dirty_b1_b6 = 1;
    PilotCpMemApi cp;
    PilotApi api = make_mock_api(&cp);
    char detail[160] = {0};

    assert(fl23_set_slots(&api, FL23_PRESET_BUILTIN_FL3, FL23_PRESET_OFF,
                          detail, sizeof(detail)) == 1);
    assert(strstr(detail, "ap=ram") != NULL);
    assert(strstr(detail, "cp=48/0") != NULL);
    assert(strstr(detail, "l2=1") != NULL);
    assert(strstr(detail, "dc=1") != NULL);
    assert(strstr(detail, "ro=0") != NULL);
    assert(strcmp(g_mock_cp.last_log, "UTILS_fl23 gamma_verified y1_c5=632,1202 y1_c6=632,1202") == 0);
    assert(g_mock_cp.map_stub_runs == 1u);
    assert(g_mock_cp.write8_stub_runs == 2u); /* span[31] + FL3 slot 0 override */
    /* preclean [0x011D82A0..0x011D9280) + full [0x011D82C0..0x011D9280) + u01 pre/post + u0d pre/post */
    assert(g_mock_cp.dcache_stub_runs == 6u);
    assert(has_flush_event(0x011D82A0u, FL23_CP_DCACHE_END));
    assert(has_flush_event(FL23_CP_DCACHE_START, FL23_CP_DCACHE_END));
    assert(has_flush_event(FL23_UNIT01_VA, FL23_UNIT01_VA + FL23_UNIT01_SIZE));
    assert(has_flush_event(FL23_UNIT0D_VA, FL23_UNIT0D_VA + FL23_UNIT0D_SIZE));
    assert(pilot_cpmem_rd_le32(g_mock_cp.l2_tbl + 0xD9u * 4u) == FL23_CP_PTE_D9_NEW);
    assert(memcmp(g_mock_cp.trigger, kPilotCpTarget_a6700_fw200.trigger_orig_bytes, 4u) == 0);
    for (size_t i = 0; i < sizeof(g_mock_cp.scratch); ++i)
        assert(g_mock_cp.scratch[i] == 0u);
    assert(memcmp(g_mock_ap_page + (FL23_AP_OFF & 0xFFFULL), kFl23ApPatch, FL23_AP_LEN) == 0);
    assert_pair_gaps_intact();

    /* Verify Sony .data boundary [0x011D82A0..0x011D82B8) preserved (including concurrent CP updates to B1..B7) */
    for (uint32_t va = 0x011D82A0u; va < 0x011D82B1u; ++va)
        assert(*mock_resolve_va(va, 1u) == (uint8_t)(va & 0xFFu));
    assert(memcmp(mock_resolve_va(0x011D82B1u, 7u), g_mock_cp.expected_b1_b7, 7u) == 0);
    /* Verify FL3 y0=0, y1=632 at 0x011D82B8 */
    assert(pilot_cpmem_rd_le32(mock_resolve_va(FL23_GAMMA_VA, 4u)) == 0u);
    assert(pilot_cpmem_rd_le32(mock_resolve_va(FL23_GAMMA_VA + 4u, 4u)) == 632u);

    /* Verify strict ordering: MAP_STUB -> preclean DCACHE -> DATA -> full DCACHE -> CODE -> u01/u0d + color flushes */
    size_t idx_map = (size_t)-1, idx_preclean = (size_t)-1, idx_full_dc = (size_t)-1;
    size_t last_data = 0u, first_code = (size_t)-1, last_color = 0u, last_color_flush = 0u;
    size_t pair_hits[6] = {0};
    for (size_t i = 0; i < g_mock_cp.event_count; ++i) {
        const MockOpEvent *e = &g_mock_cp.events[i];
        if (e->kind == OP_MAP_STUB)
            idx_map = i;
        else if (e->kind == OP_DCACHE_STUB) {
            if (e->arg0 == 0x011D82A0u && e->arg1 == FL23_CP_DCACHE_END)
                idx_preclean = i;
            else if (e->arg0 == FL23_CP_DCACHE_START && e->arg1 == FL23_CP_DCACHE_END)
                idx_full_dc = i;
            else if (e->arg0 == (FL23_UNIT0D_VA & ~31u))
                last_color_flush = i;
        } else if (e->kind == OP_CP_DATA || e->kind == OP_WRITE8_STUB) {
            last_data = i;
        } else if (e->kind == OP_COLOR) {
            last_color = i;
        } else if (e->kind == OP_CP_CODE) {
            if (first_code == (size_t)-1)
                first_code = i;
            if (e->va == 0x0041f9e6u && e->len == 8u)  pair_hits[0]++;
            if (e->va == 0x0041fc66u && e->len == 14u) pair_hits[1]++;
            if (e->va == 0x0042058eu && e->len == 12u) pair_hits[2]++;
            if (e->va == 0x004205dcu && e->len == 12u) pair_hits[3]++;
            if (e->va == 0x004206c2u && e->len == 8u)  pair_hits[4]++;
            if (e->va == 0x00abad9eu && e->len == 12u) pair_hits[5]++;
            assert(e->va != 0x0041f9eau && e->va != 0x0041fc70u &&
                   e->va != 0x00420596u && e->va != 0x004205e4u &&
                   e->va != 0x004206c6u && e->va != 0x00abada6u);
        }
    }
    assert(idx_map < idx_preclean);
    assert(idx_preclean < last_data);
    assert(last_data < idx_full_dc);
    assert(idx_full_dc < first_code);
    assert(last_color < last_color_flush);
    for (size_t k = 0; k < 6; ++k)
        assert(pair_hits[k] == 1u);

    /* Now revert and verify CODE reverted before DATA, u01/u0d flushed, L2[0xD9] stays mapped */
    g_mock_cp.event_count = 0u;
    assert(fl23_set_slots(&api, 0, 0, detail, sizeof(detail)) == 1);
    assert(strcmp(detail, "reverted") == 0);
    assert(memcmp(g_mock_ap_page + (FL23_AP_OFF & 0xFFFULL), kFl23ApStock, FL23_AP_LEN) == 0);
    assert(pilot_cpmem_rd_le32(g_mock_cp.l2_tbl + 0xD9u * 4u) == FL23_CP_PTE_D9_NEW);
    assert(has_flush_event(FL23_CP_DCACHE_START, FL23_CP_DCACHE_END));
    assert(has_flush_event(FL23_UNIT01_VA, FL23_UNIT01_VA + FL23_UNIT01_SIZE));
    assert(has_flush_event(FL23_UNIT0D_VA, FL23_UNIT0D_VA + FL23_UNIT0D_SIZE));
    assert(memcmp(mock_resolve_va(0x011D82B1u, 7u), g_mock_cp.expected_b1_b7, 7u) == 0);
    assert_pair_gaps_intact();
    for (size_t i = 0; i < ARRAY_LEN(kFl23CpSpans); ++i) {
        const Fl23CpSpan *sp = &kFl23CpSpans[i];
        assert(memcmp(mock_resolve_va(sp->va, sp->len), kFl23CpStockBlob + sp->offset, sp->len) == 0);
    }
    size_t last_rev_code = 0u, first_rev_data = (size_t)-1, rev_dc = (size_t)-1;
    for (size_t i = 0; i < g_mock_cp.event_count; ++i) {
        const MockOpEvent *e = &g_mock_cp.events[i];
        if (e->kind == OP_CP_CODE) last_rev_code = i;
        if ((e->kind == OP_CP_DATA || e->kind == OP_WRITE8_STUB) && first_rev_data == (size_t)-1)
            first_rev_data = i;
        if (e->kind == OP_DCACHE_STUB && e->arg0 == FL23_CP_DCACHE_START && e->arg1 == FL23_CP_DCACHE_END)
            rev_dc = i;
    }
    assert(last_rev_code < first_rev_data);
    assert(first_rev_data < rev_dc);
}

static void test_preflashed_cp_and_preset_switching(void)
{
    /* Pre-flashed CP: L2[0xD9] already mapped, cp=0/48 */
    init_mock_env(1);
    PilotCpMemApi cp;
    PilotApi api = make_mock_api(&cp);
    char detail[160] = {0};

    assert(fl23_set_slots(&api, FL23_PRESET_BUILTIN_FL3, FL23_PRESET_OFF,
                          detail, sizeof(detail)) == 1);
    assert(strstr(detail, "ap=perm") != NULL);
    assert(strstr(detail, "cp=0/48") != NULL);
    assert(strstr(detail, "l2=0") != NULL);
    assert(strstr(detail, "dc=1") != NULL);
    assert(g_mock_cp.map_stub_runs == 0u);
    assert(g_mock_cp.dcache_stub_runs >= 1u);

    g_mock_cp.dcache_stub_runs = 0u;
    assert(fl23_set_slots(&api, 0, 0, detail, sizeof(detail)) == 1);
    assert(g_mock_cp.dcache_stub_runs == 5u); /* u0d pre/post + u01 pre/post + gamma range */
    for (size_t i = 0; i < ARRAY_LEN(kFl23CpSpans); ++i) {
        const Fl23CpSpan *sp = &kFl23CpSpans[i];
        assert(memcmp(mock_resolve_va(sp->va, sp->len), kFl23CpPatchBlob + sp->offset, sp->len) == 0);
    }

    /* Stock CP preset switching: FL2 -> FL3 -> Off (exact reported failure path) */
    init_mock_env(0);
    g_mock_cp.simulate_cp_dirty_b1_b6 = 1;
    assert(fl23_set_slots(&api, FL23_PRESET_BUILTIN_FL2, FL23_PRESET_OFF,
                          detail, sizeof(detail)) == 1);
    assert(strstr(detail, "l2=1") != NULL);
    assert(strcmp(g_mock_cp.last_log, "UTILS_fl23 gamma_verified y1_c5=576,1085 y1_c6=632,1202") == 0);
    assert(pilot_cpmem_rd_le32(mock_resolve_va(FL23_GAMMA_VA + 4u, 4u)) == 576u);

    assert(fl23_set_slots(&api, FL23_PRESET_BUILTIN_FL3, FL23_PRESET_OFF,
                          detail, sizeof(detail)) == 1);
    assert(strstr(detail, "cp=48/0") != NULL);
    assert(strstr(detail, "l2=0") != NULL);
    assert(strcmp(g_mock_cp.last_log, "UTILS_fl23 gamma_verified y1_c5=632,1202 y1_c6=632,1202") == 0);
    assert(pilot_cpmem_rd_le32(mock_resolve_va(FL23_GAMMA_VA + 4u, 4u)) == 632u);

    assert(fl23_set_slots(&api, 0, 0, detail, sizeof(detail)) == 1);
    assert(memcmp(mock_resolve_va(0x011D82B1u, 7u), g_mock_cp.expected_b1_b7, 7u) == 0);
    for (size_t i = 0; i < ARRAY_LEN(kFl23CpSpans); ++i) {
        const Fl23CpSpan *sp = &kFl23CpSpans[i];
        assert(memcmp(mock_resolve_va(sp->va, sp->len), kFl23CpStockBlob + sp->offset, sp->len) == 0);
    }
}

static void test_safety_gates(void)
{
    PilotCpMemApi cp;
    PilotApi api = make_mock_api(&cp);
    char detail[160] = {0};

    /* Bad L2[0xD8] */
    init_mock_env(0);
    pilot_cpmem_wr_le32(g_mock_cp.l2_tbl + 0xD8u * 4u, 0x12345678u);
    assert(fl23_set_slots(&api, FL23_PRESET_BUILTIN_FL3, FL23_PRESET_OFF,
                          detail, sizeof(detail)) == 0);
    assert(strncmp(detail, "l2_adj_bad=", 11) == 0);
    assert(g_mock_cp.map_stub_runs == 0u);

    /* Bad L2[0xDA] */
    init_mock_env(0);
    pilot_cpmem_wr_le32(g_mock_cp.l2_tbl + 0xDAu * 4u, 0u);
    assert(fl23_set_slots(&api, FL23_PRESET_BUILTIN_FL3, FL23_PRESET_OFF,
                          detail, sizeof(detail)) == 0);
    assert(strncmp(detail, "l2_adj_bad=", 11) == 0);
    assert(g_mock_cp.map_stub_runs == 0u);

    /* Unexpected non-zero L2[0xD9] */
    init_mock_env(0);
    pilot_cpmem_wr_le32(g_mock_cp.l2_tbl + 0xD9u * 4u, 0xDEADBEEFu);
    assert(fl23_set_slots(&api, FL23_PRESET_BUILTIN_FL3, FL23_PRESET_OFF,
                          detail, sizeof(detail)) == 0);
    assert(strcmp(detail, "l2_pte_bad=0xdeadbeef") == 0);
    assert(g_mock_cp.map_stub_runs == 0u);

    /* Bad L1[0x11] */
    init_mock_env(0);
    pilot_cpmem_wr_le32(g_mock_cp.l1_11, 0u);
    assert(fl23_set_slots(&api, FL23_PRESET_BUILTIN_FL3, FL23_PRESET_OFF,
                          detail, sizeof(detail)) == 0);
    assert(strcmp(detail, "l1_bad=0x00000000") == 0);
    assert(g_mock_cp.map_stub_runs == 0u);
}

int main(void)
{
    test_gamma_existing();
    test_stock_cp_apply_and_revert();
    test_preflashed_cp_and_preset_switching();
    test_safety_gates();
    puts("FL23 pointer rows, builtins, SD pairs, L2 map, D-cache, and ordering OK");
    return 0;
}
