/* Pilot Utils sub-tool: Native FTP Menu, Settings & Custom Keys (ILCE-6700 FW 2.00)
 *
 * Ports Powerful6700's Native FTP (0x5a5..0x5b0 + 62 custom key options)
 * to pure runtime RAM patching (zero flash writes):
 *   1. appFw.so .rodata static support & custom key flags (82 sites)
 *   2. appFw.so .data menu permission flags (80 sites, vaddr = file_off + 0x10000)
 *   3. Runtime unordered_map (0x138BD888) support bits for 9 FTP PIDs
 *   4. Runtime nested unordered_map (0x138BD930) support bits for 62 custom-key options
 *   5. Runtime prohibition counters (0x8cf60c0 + 4*node) & availability flags
 *      for parent + enum children of 9 FTP PIDs (38 pairs total)
 */

#define _GNU_SOURCE
#include "pilot_utils.h"
#include "pilot_mod_util.h"
#include "ftp_tables.h"

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#define FTP_SUPPORT_MAP_OFF  0x138BD888ull
#define FTP_OPTION_MAP_OFF   0x138BD930ull
#define FTP_OPTION_MAP2_OFF  0x138BD968ull
#define FTP_PID_NODES_PTR    0x04E958F8ull
#define FTP_NODE_TABLE_OFF   0x0389E170ull
#define FTP_COUNTER_BASE_OFF 0x08CF60C0ull

#define FTP_MAX_PAIRS 38u

typedef struct FtpPair {
    uint64_t counter_addr;
    uint64_t flag_addr;
    uint32_t orig_count;
    uint8_t  orig_flag;
} FtpPair;

typedef struct FtpRuntime {
    int      applied;
    uint64_t base;
    uint64_t support_sites[FTP_GROUP_COUNT];
    uint64_t opt_sites[FTP_OPT_PAIR_COUNT];
    uint8_t  ro_orig[FTP_RO_SITE_COUNT];
    uint8_t  data_orig[FTP_DATA_SITE_COUNT];
    uint32_t pair_count;
    FtpPair  pairs[FTP_MAX_PAIRS];
} FtpRuntime;

static FtpRuntime g_ftp;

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
    return (maps->entries[idx].prot & 0x3u) == 0x3u;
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
    for (uint32_t i = 0; i < FTP_RO_SITE_COUNT; ++i) {
        uint64_t addr = base + k_ftp_ro_sites[i].vaddr;
        if (pilot_ap_find_region(maps, addr, 1u) < 0)
            return 0;
        uint8_t v = (uint8_t)rd_le(addr, 1u);
        if (v != k_ftp_ro_sites[i].stock && v != k_ftp_ro_sites[i].patch)
            return 0;
    }
    for (uint32_t i = 0; i < FTP_DATA_SITE_COUNT; ++i) {
        uint64_t addr = base + k_ftp_data_sites[i].vaddr;
        if (pilot_ap_find_region(maps, addr, 1u) < 0)
            return 0;
        uint8_t v = (uint8_t)rd_le(addr, 1u);
        if (v != k_ftp_data_sites[i].stock && v != k_ftp_data_sites[i].patch)
            return 0;
    }
    return 1;
}

static int find_runtime_maps(const PilotApProcMaps *maps, uint64_t base,
                             uint64_t out_sup[FTP_GROUP_COUNT],
                             uint64_t out_opt[FTP_OPT_PAIR_COUNT],
                             char *detail, size_t detail_cap)
{
    for (uint32_t i = 0; i < FTP_GROUP_COUNT; ++i) {
        uint64_t node = 0;
        if (!umap_find(maps, base + FTP_SUPPORT_MAP_OFF, k_ftp_groups[i].pid, &node) ||
            !node || !is_rw_data(maps, node + 12ull, 1u)) {
            if (detail && detail_cap)
                snprintf(detail, detail_cap, "sup_miss(i=%u,pid=0x%x,node=0x%llx)",
                         i, k_ftp_groups[i].pid, (unsigned long long)node);
            return 0;
        }
        if (rd_le(node + 12ull, 1u) > 1u) {
            if (detail && detail_cap)
                snprintf(detail, detail_cap, "sup_oob(i=%u,pid=0x%x)", i, k_ftp_groups[i].pid);
            return 0;
        }
        out_sup[i] = node + 12ull;
    }
    for (uint32_t i = 0; i < FTP_OPT_PAIR_COUNT; ++i) {
        uint64_t outer = 0, inner = 0;
        if (umap_find(maps, base + FTP_OPTION_MAP_OFF, k_ftp_opt_pairs[i].pid, &outer) &&
            outer && pilot_ap_find_region(maps, outer, 32u) >= 0) {
            (void)umap_find(maps, outer + 16ull, k_ftp_opt_pairs[i].enum_val, &inner);
        }
        if (!inner &&
            umap_find(maps, base + FTP_OPTION_MAP2_OFF, k_ftp_opt_pairs[i].pid, &outer) &&
            outer && pilot_ap_find_region(maps, outer, 32u) >= 0) {
            (void)umap_find(maps, outer + 16ull, k_ftp_opt_pairs[i].enum_val, &inner);
        }
        if (!inner || !is_rw_data(maps, inner + 12ull, 1u)) {
            if (detail && detail_cap)
                snprintf(detail, detail_cap, "opt_miss(i=%u,pid=0x%x,ev=0x%x,out=0x%llx)",
                         i, k_ftp_opt_pairs[i].pid, k_ftp_opt_pairs[i].enum_val,
                         (unsigned long long)outer);
            return 0;
        }
        if (rd_le(inner + 12ull, 1u) > 1u) {
            if (detail && detail_cap)
                snprintf(detail, detail_cap, "opt_oob(i=%u)", i);
            return 0;
        }
        out_opt[i] = inner + 12ull;
    }
    return 1;
}

static int collect_group_pairs(const PilotApProcMaps *maps, uint64_t base,
                               const FtpGroup *g, FtpPair *out, uint32_t *io_count)
{
    if (*io_count >= FTP_MAX_PAIRS)
        return 0;

    uint64_t p_cnt = base + FTP_COUNTER_BASE_OFF + (uint64_t)g->parent_node * 4ull;
    uint64_t p_flg = base + g->parent_flag;
    if (!is_rw_data(maps, p_cnt, 4u) || !is_rw_data(maps, p_flg, 1u))
        return 0;

    out[*io_count].counter_addr = p_cnt;
    out[*io_count].flag_addr    = p_flg;
    (*io_count)++;

    uint64_t desc = base + g->desc_vaddr;
    if (pilot_ap_find_region(maps, desc, 16u + 8u * g->size) < 0 ||
        rd_le(desc, 8u) != p_flg ||
        rd_le(desc + 8ull, 4u) != g->size) {
        return 0;
    }

    if (pilot_ap_find_region(maps, base + FTP_PID_NODES_PTR, 8u) < 0)
        return 0;
    uint64_t pid_map = rd_le(base + FTP_PID_NODES_PTR, 8u);
    uint64_t map_node = 0;
    if (!umap_find(maps, pid_map, g->pid, &map_node) || !map_node ||
        pilot_ap_find_region(maps, map_node, 0x28u) < 0) {
        return 0;
    }

    uint32_t child_idx = 0;
    uint64_t elem = rd_le(map_node + 0x20ull, 8u);
    for (uint32_t step = 0; step < 32u && elem; ++step) {
        if (pilot_ap_find_region(maps, elem, 16u) < 0)
            return 0;
        uint32_t enode = (uint32_t)rd_le(elem + 0x0Cull, 4u);
        uint64_t tbl_entry = base + FTP_NODE_TABLE_OFF + (uint64_t)enode * 8ull;
        if (pilot_ap_find_region(maps, tbl_entry, 8u) < 0)
            return 0;
        uint32_t etype = (uint32_t)rd_le(tbl_entry, 4u);
        uint32_t eval  = (uint32_t)rd_le(tbl_entry + 4ull, 4u);
        if (etype == 4u) {
            if (*io_count >= FTP_MAX_PAIRS || child_idx >= g->size)
                return 0;
            uint64_t e_cnt = base + FTP_COUNTER_BASE_OFF + (uint64_t)enode * 4ull;
            uint64_t e_flg = (eval < g->size)
                ? rd_le(desc + 16ull + (uint64_t)eval * 8ull, 8u)
                : (p_flg + 1ull + (uint64_t)child_idx);
            if (!is_rw_data(maps, e_cnt, 4u) || !is_rw_data(maps, e_flg, 1u))
                return 0;
            out[*io_count].counter_addr = e_cnt;
            out[*io_count].flag_addr    = e_flg;
            (*io_count)++;
            child_idx++;
        }
        elem = rd_le(elem, 8u);
    }
    return child_idx == g->size;
}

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
        if (mprotect((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE, want_prot) != 0)
            return 0;
        restore = 1;
    }
    __atomic_store_n((volatile uint8_t *)(uintptr_t)addr, val, __ATOMIC_SEQ_CST);
    if (restore) {
        int rest_prot = ((orig_prot & 0x1u) ? PROT_READ : 0) | ((orig_prot & 0x4u) ? PROT_EXEC : 0);
        uint64_t page = addr & ~(PILOT_AP_PAGE_SIZE - 1ULL);
        (void)mprotect((void *)(uintptr_t)page, (size_t)PILOT_AP_PAGE_SIZE, rest_prot);
    }
    return 1;
}

static PilotUtilState ftp_status(const PilotApi *api, char *detail, size_t detail_cap)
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

    uint64_t sup[FTP_GROUP_COUNT];
    uint64_t opt[FTP_OPT_PAIR_COUNT];
    if (!find_runtime_maps(&maps, base, sup, opt, detail, detail_cap)) {
        return PILOT_UTIL_STATE_UNAVAIL;
    }

    const uint32_t total = FTP_RO_SITE_COUNT + FTP_DATA_SITE_COUNT + FTP_GROUP_COUNT + FTP_OPT_PAIR_COUNT;
    uint32_t on_hits = 0, off_hits = 0;

    for (uint32_t i = 0; i < FTP_RO_SITE_COUNT; ++i) {
        uint8_t v = (uint8_t)rd_le(base + k_ftp_ro_sites[i].vaddr, 1u);
        if (v == k_ftp_ro_sites[i].patch) on_hits++; else off_hits++;
    }
    for (uint32_t i = 0; i < FTP_DATA_SITE_COUNT; ++i) {
        uint8_t v = (uint8_t)rd_le(base + k_ftp_data_sites[i].vaddr, 1u);
        if (v == k_ftp_data_sites[i].patch) on_hits++; else off_hits++;
    }
    for (uint32_t i = 0; i < FTP_GROUP_COUNT; ++i) {
        if (rd_le(sup[i], 1u) == 1u) on_hits++; else off_hits++;
    }
    for (uint32_t i = 0; i < FTP_OPT_PAIR_COUNT; ++i) {
        if (rd_le(opt[i], 1u) == 1u) on_hits++; else off_hits++;
    }

    if (on_hits == total) {
        snprintf(detail, detail_cap, g_ftp.applied ? "applied" : "prepatched");
        return g_ftp.applied ? PILOT_UTIL_STATE_APPLIED : PILOT_UTIL_STATE_PREPATCHED;
    }
    if (off_hits == total && !g_ftp.applied) {
        snprintf(detail, detail_cap, "stock");
        return PILOT_UTIL_STATE_ORIGINAL;
    }
    snprintf(detail, detail_cap, "partial(on=%u,off=%u)", on_hits, off_hits);
    return PILOT_UTIL_STATE_CONFLICT;
}

static int ftp_apply(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    if (g_ftp.applied) {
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

    uint64_t sup[FTP_GROUP_COUNT];
    uint64_t opt[FTP_OPT_PAIR_COUNT];
    if (!find_runtime_maps(&maps, base, sup, opt, detail, detail_cap)) {
        return 0;
    }

    PilotUtilState st = ftp_status(api, detail, detail_cap);
    if (st == PILOT_UTIL_STATE_PREPATCHED) {
        snprintf(detail, detail_cap, "already_prepatched");
        return 1;
    }
    if (st != PILOT_UTIL_STATE_ORIGINAL) {
        return 0;
    }

    FtpPair pairs[FTP_MAX_PAIRS];
    uint32_t pair_count = 0;
    for (uint32_t i = 0; i < FTP_GROUP_COUNT; ++i) {
        if (!collect_group_pairs(&maps, base, &k_ftp_groups[i], pairs, &pair_count)) {
            snprintf(detail, detail_cap, "pair_collect_failed(pid=0x%x,n=%u)",
                     k_ftp_groups[i].pid, pair_count);
            return 0;
        }
    }
    if (pair_count != FTP_MAX_PAIRS) {
        snprintf(detail, detail_cap, "pair_count_mismatch(%u)", pair_count);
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

    /* 2. Set unordered_map support bits (9 PIDs + 62 custom key options). */
    for (uint32_t i = 0; i < FTP_GROUP_COUNT; ++i) {
        g_ftp.support_sites[i] = sup[i];
        __atomic_store_n((volatile uint8_t *)(uintptr_t)sup[i], 1u, __ATOMIC_RELEASE);
    }
    for (uint32_t i = 0; i < FTP_OPT_PAIR_COUNT; ++i) {
        g_ftp.opt_sites[i] = opt[i];
        __atomic_store_n((volatile uint8_t *)(uintptr_t)opt[i], 1u, __ATOMIC_RELEASE);
    }

    /* 3. Patch .rodata & .data.rel.ro sites. */
    for (uint32_t i = 0; i < FTP_RO_SITE_COUNT; ++i) {
        g_ftp.ro_orig[i] = (uint8_t)rd_le(base + k_ftp_ro_sites[i].vaddr, 1u);
        if (!write_prot_byte(&maps, base + k_ftp_ro_sites[i].vaddr, k_ftp_ro_sites[i].patch)) {
            snprintf(detail, detail_cap, "mprotect_ro_failed");
            return 0;
        }
    }
    for (uint32_t i = 0; i < FTP_DATA_SITE_COUNT; ++i) {
        g_ftp.data_orig[i] = (uint8_t)rd_le(base + k_ftp_data_sites[i].vaddr, 1u);
        if (!write_prot_byte(&maps, base + k_ftp_data_sites[i].vaddr, k_ftp_data_sites[i].patch)) {
            snprintf(detail, detail_cap, "mprotect_relro_failed");
            return 0;
        }
    }

    g_ftp.base = base;
    g_ftp.pair_count = pair_count;
    memcpy(g_ftp.pairs, pairs, sizeof(pairs));
    g_ftp.applied = 1;
    snprintf(detail, detail_cap, "ok(pairs=%u,opts=%u)", pair_count, FTP_OPT_PAIR_COUNT);
    return 1;
}

static int ftp_revert(const PilotApi *api, char *detail, size_t detail_cap)
{
    (void)api;
    if (!g_ftp.applied) {
        PilotUtilState st = ftp_status(api, detail, detail_cap);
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
    uint64_t base = g_ftp.base;
    for (uint32_t i = 0; i < FTP_DATA_SITE_COUNT; ++i) {
        (void)write_prot_byte(&maps, base + k_ftp_data_sites[i].vaddr, g_ftp.data_orig[i]);
    }
    for (uint32_t i = 0; i < FTP_RO_SITE_COUNT; ++i) {
        (void)write_prot_byte(&maps, base + k_ftp_ro_sites[i].vaddr, g_ftp.ro_orig[i]);
    }
    for (uint32_t i = 0; i < FTP_OPT_PAIR_COUNT; ++i) {
        __atomic_store_n((volatile uint8_t *)(uintptr_t)g_ftp.opt_sites[i], 0u, __ATOMIC_RELEASE);
    }
    for (uint32_t i = 0; i < FTP_GROUP_COUNT; ++i) {
        __atomic_store_n((volatile uint8_t *)(uintptr_t)g_ftp.support_sites[i], 0u, __ATOMIC_RELEASE);
    }
    for (uint32_t i = g_ftp.pair_count; i > 0u; --i) {
        FtpPair *p = &g_ftp.pairs[i - 1u];
        volatile uint32_t *cp = (volatile uint32_t *)(uintptr_t)p->counter_addr;
        volatile uint8_t  *fp = (volatile uint8_t  *)(uintptr_t)p->flag_addr;
        if (p->orig_count > 0u)
            __atomic_add_fetch(cp, 1u, __ATOMIC_ACQ_REL);
        __atomic_store_n(fp, p->orig_flag, __ATOMIC_RELEASE);
    }

    g_ftp.applied = 0;
    snprintf(detail, detail_cap, "reverted");
    return 1;
}

const PilotUtilTool g_util_ftp = {
    .id     = "ftp",
    .apply  = ftp_apply,
    .revert = ftp_revert,
    .status = ftp_status,
};
