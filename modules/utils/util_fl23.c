/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 * A7C II FL2/FL3 workflow reference: https://github.com/MDHan/a7c2-fl23-macos
 * ILCE-6700 FW 2.00 port and patch tables: Himpq / FireHydrant (fl2_fl3).
 */
/* Pilot Utils sub-tool: FL2 / FL3 + SD Card Color Filter (.bin) Hot-Swap
 *
 * Target: Sony ILCE-6700 (FW 2.00)
 *   1. AP (appFw.so + 0x34E5604, 112 B): Custom5+ST -> CP 19, Custom6+ST -> CP 20
 *   2. CP (cp_mem, 48 spans = 4,456 B): cp.delta 33 windows + selector0 (0x0023DF0A)
 *   3. Color Units (cp_mem):
 *        - 0x02a40001 -> CP RAM 0x016F1094 (8,192 B)
 *        - 0x02a4000d -> CP RAM 0x016F3594 (28,672 B)
 *      Custom 5+ST and Custom 6+ST independently select Off, FL2, FL3,
 *      or a filters.json preset with SD color units and optional gamma LUT.
 *      All layers auto-detect pre-flashed (PREPATCHED) state and only revert
 *      spans owned by this module.
 */

#define _GNU_SOURCE
#include "pilot_utils.h"
#include "pilot_mod_util.h"
#include "pilot_ui.h"
#include "fl23_tables.h"

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define FL23_CP_CHUNK      256u
#define FL23_GAMMA_VA      0x011D82B8u
#define FL23_GAMMA_SIZE    2304u /* 4x 576B Gamma LUT curves (0x011D82B8..0x011D8BB8, pure data) */
#define FL23_U01_IDX_C5    0x1237u
#define FL23_U01_IDX_C6    0x1238u
#define FL23_U01_SLOT_BASE 0x1250u
#define FL23_U01_SLOT_SIZE 64u
#define FL23_U0D_IDX_C5    0x01CDu
#define FL23_U0D_IDX_C6    0x01CEu
#define FL23_U0D_SLOT_BASE 0x01E0u
#define FL23_U0D_SLOT_SIZE 768u
#define FL23_C5_SLOT       23u
#define FL23_C6_SLOT       25u
#define FL23_RID_C5_SHORT  0x020006BFu
#define FL23_RID_C5_TITLE  0x02008B89u
#define FL23_RID_C6_SHORT  0x020006C0u
#define FL23_RID_C6_TITLE  0x02008BCEu
#define FL23_RID_C5_VIRT   0x02FF0005u
#define FL23_RID_C6_VIRT   0x02FF0006u
#define FL23_AP_LOOK_RID_HOOK_OFF 0x22D0520ULL
#define FL23_AP_LOOK_RID_TBL_OFF  0x3745588ULL
#define FL23_MAX_PRESETS   16u

static uint64_t g_title_tramp_va = 0u;
static int      g_title_hook_on  = 0;

enum {
    FL23_PRESET_OFF         = 0,
    FL23_PRESET_BUILTIN_FL2 = 1,
    FL23_PRESET_BUILTIN_FL3 = 2,
    FL23_PRESET_SD_START    = 3
};

typedef struct {
    char name[32];
    char unit01[96];
    char unit0d[96];
    char gamma[96];
} Fl23Preset;

static Fl23Preset  g_presets[FL23_MAX_PRESETS];
static const char *g_preset_labels[FL23_MAX_PRESETS];
static size_t      g_preset_count = 0u;

static int patch_ap_u32(uint64_t va, uint32_t expected, uint32_t replacement, int is_exec)
{
    uint32_t cur = 0u;
    memcpy(&cur, (const void *)(uintptr_t)va, sizeof(cur));
    if (cur == replacement)
        return 1;
    if (cur != expected)
        return 0;
    uint64_t p_start = va & ~(PM_PAGE_SIZE - 1ULL);
    int prot_after = is_exec ? (PROT_READ | PROT_EXEC) : PROT_READ;
    if (mprotect((void *)(uintptr_t)p_start, PM_PAGE_SIZE,
                 is_exec ? (PROT_READ | PROT_WRITE | PROT_EXEC) : (PROT_READ | PROT_WRITE)) != 0)
        return 0;
    memcpy((void *)(uintptr_t)va, &replacement, sizeof(replacement));
    if (is_exec)
        __builtin___clear_cache((char *)(uintptr_t)va, (char *)(uintptr_t)(va + 4u));
    (void)mprotect((void *)(uintptr_t)p_start, PM_PAGE_SIZE, prot_after);
    return 1;
}

static void update_title_hook(uint64_t ap_base, int c5_on, int c6_on)
{
    if (!ap_base)
        return;

    uint64_t hook_va = ap_base + FL23_AP_LOOK_RID_HOOK_OFF;
    if (!c5_on && !c6_on) {
        if (g_title_hook_on) {
            uint32_t b_insn = 0u;
            if (g_title_tramp_va && pilot_ap_encode_branch(hook_va, g_title_tramp_va, 0, &b_insn))
                (void)patch_ap_u32(hook_va, b_insn, 0xa9bf7bfdu, 1);
            g_title_hook_on = 0;
        }
        return;
    }

    PilotApHookHub *hub = pilot_ap_hub_acquire();
    PilotApProcMaps maps;
    if (!hub || !pilot_ap_load_maps(&maps))
        return;

    if (!g_title_tramp_va) {
        uint64_t first = (hook_va > 0x07000000ULL) ? (hook_va - 0x07000000ULL) : 0x10000ULL;
        uint64_t last  = hook_va + 0x07000000ULL;
        if (!pilot_ap_pool_alloc(hub, &maps, first, last, 32u * 4u, 16u, NULL, NULL,
                                 &g_title_tramp_va, NULL))
            return;
    }

    uint64_t tbl = ap_base + FL23_AP_LOOK_RID_TBL_OFF;
    uint32_t code[32];
    size_t n = 0u;
    code[n++] = 0xa9be7bfdu; /* stp x29, x30, [sp, #-32]! */
    code[n++] = 0x910003fdu; /* mov x29, sp */
    code[n++] = 0xf9000bf3u; /* str x19, [sp, #16] (64-bit!) */
    code[n++] = 0x2a0103f3u; /* mov w19, w1 */
    code[n++] = 0xf9400002u; /* ldr x2, [x0] */
    code[n++] = 0xf943c442u; /* ldr x2, [x2, #1928] */
    code[n++] = 0xd63f0040u; /* blr x2 */
    code[n++] = 0x350000e0u; /* cbnz w0, +7 -> normal (idx 14) */
    code[n++] = 0x5280d722u; /* mov w2, #0x6b9 (Custom 5) */
    code[n++] = 0x6b02027fu; /* cmp w19, w2 */
    code[n++] = c5_on ? 0x54000180u : 0xd503201fu; /* b.eq +12 -> c5_hit (idx 22) */
    code[n++] = 0x5280d742u; /* mov w2, #0x6ba (Custom 6) */
    code[n++] = 0x6b02027fu; /* cmp w19, w2 */
    code[n++] = c6_on ? 0x540001c0u : 0xd503201fu; /* b.eq +14 -> c6_hit (idx 27) */
    /* idx 14: normal */
    code[n++] = 0xf9400bf3u; /* ldr x19, [sp, #16] */
    code[n++] = 0xa8c27bfdu; /* ldp x29, x30, [sp], #32 */
    code[n++] = 0xd2800001u | (((uint32_t)((tbl >>  0) & 0xffffu)) << 5);
    code[n++] = 0xf2a00001u | (((uint32_t)((tbl >> 16) & 0xffffu)) << 5);
    code[n++] = 0xf2c00001u | (((uint32_t)((tbl >> 32) & 0xffffu)) << 5);
    code[n++] = 0xf2e00001u | (((uint32_t)((tbl >> 48) & 0xffffu)) << 5);
    code[n++] = 0xb860d820u; /* ldr w0, [x1, w0, sxtw #2] */
    code[n++] = 0xd65f03c0u; /* ret */
    /* idx 22: c5_hit */
    code[n++] = 0xf9400bf3u; /* ldr x19, [sp, #16] */
    code[n++] = 0xa8c27bfdu; /* ldp x29, x30, [sp], #32 */
    code[n++] = 0x528000a0u; /* mov w0, #0x0005 */
    code[n++] = 0x72a05fe0u; /* movk w0, #0x02ff, lsl #16 */
    code[n++] = 0xd65f03c0u; /* ret */
    /* idx 27: c6_hit */
    code[n++] = 0xf9400bf3u; /* ldr x19, [sp, #16] */
    code[n++] = 0xa8c27bfdu; /* ldp x29, x30, [sp], #32 */
    code[n++] = 0x528000c0u; /* mov w0, #0x0006 */
    code[n++] = 0x72a05fe0u; /* movk w0, #0x02ff, lsl #16 */
    code[n++] = 0xd65f03c0u; /* ret */

    if (!pilot_ap_pool_write(hub, g_title_tramp_va, code, n * 4u))
        return;

    uint32_t b_insn = 0u;
    if (pilot_ap_encode_branch(hook_va, g_title_tramp_va, 0, &b_insn) &&
        patch_ap_u32(hook_va, 0xa9bf7bfdu, b_insn, 1))
        g_title_hook_on = 1;
}

static void apply_title_overrides(uint64_t ap_base, const char *c5_name, const char *c6_name)
{
    (void)pilot_ui_set_rid_override(FL23_RID_C5_SHORT, c5_name);
    (void)pilot_ui_set_rid_override(FL23_RID_C5_TITLE, c5_name);
    (void)pilot_ui_set_rid_override(FL23_RID_C5_VIRT,  c5_name);
    (void)pilot_ui_set_rid_override(FL23_RID_C6_SHORT, c6_name);
    (void)pilot_ui_set_rid_override(FL23_RID_C6_TITLE, c6_name);
    (void)pilot_ui_set_rid_override(FL23_RID_C6_VIRT,  c6_name);
    update_title_hook(ap_base, c5_name != NULL, c6_name != NULL);
}

enum {
    FL23_COLOR_NONE = 0,
    FL23_COLOR_BUILTIN = 1,
    FL23_COLOR_SD_BIN = 2
};

typedef struct {
    int     active;
    int     ap_owned;
    uint8_t cp_owned[ARRAY_LEN(kFl23CpSpans)];
    int     color_mode;
    uint8_t color_owned[ARRAY_LEN(kFl23ColorSpans)];
    int     sd_has_u01;
    int     sd_has_u0d;
    int     sd_has_gamma;
    uint8_t u01_saved[FL23_UNIT01_SIZE];
    uint8_t u01_target[FL23_UNIT01_SIZE];
    uint8_t u0d_saved[FL23_UNIT0D_SIZE];
    uint8_t u0d_target[FL23_UNIT0D_SIZE];
    uint8_t gamma_saved[FL23_GAMMA_SIZE];
    uint8_t gamma_target[FL23_GAMMA_SIZE];
} Fl23Runtime;

static Fl23Runtime g_fl23;

static int patch_ap_window(uint64_t va, const uint8_t *expected, const uint8_t *replacement)
{
    const uint8_t *cur = (const uint8_t *)(uintptr_t)va;
    if (memcmp(cur, expected, FL23_AP_LEN) != 0)
        return 0;

    uint64_t p_start = va & ~(PM_PAGE_SIZE - 1ULL);
    uint64_t p_end   = (va + FL23_AP_LEN + PM_PAGE_SIZE - 1ULL) & ~(PM_PAGE_SIZE - 1ULL);
    size_t   p_len   = (size_t)(p_end - p_start);

    if (mprotect((void *)(uintptr_t)p_start, p_len, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        return 0;

    memcpy((void *)(uintptr_t)va, replacement, FL23_AP_LEN);
    __builtin___clear_cache((char *)(uintptr_t)va, (char *)(uintptr_t)(va + FL23_AP_LEN));
    (void)mprotect((void *)(uintptr_t)p_start, p_len, PROT_READ | PROT_EXEC);
    return memcmp((const void *)(uintptr_t)va, replacement, FL23_AP_LEN) == 0;
}

static int cp_read_buf(const PilotCpMemApi *cp, uint32_t va, uint8_t *out, size_t len)
{
    for (size_t off = 0; off < len; off += FL23_CP_CHUNK) {
        size_t n = len - off;
        if (n > FL23_CP_CHUNK)
            n = FL23_CP_CHUNK;
        if (cp->read(va + (uint32_t)off, out + off, n) != PILOT_STATUS_OK)
            return 0;
    }
    return 1;
}

static int cp_patch_diff(const PilotCpMemApi *cp, uint32_t base_va,
                         const uint8_t *cur, const uint8_t *target, size_t len,
                         size_t *patched_bytes_out)
{
    size_t i = 0;
    size_t written = 0;
    while (i < len) {
        if (cur[i] == target[i]) {
            ++i;
            continue;
        }
        size_t end = i + 1u;
        while (end < len && (end - i) < FL23_CP_CHUNK) {
            if (cur[end] != target[end]) {
                ++end;
                continue;
            }
            /* Merge small <=4B equal gaps to reduce UIPC calls */
            size_t look = end + 1u;
            while (look < len && (look - end) <= 4u && cur[look] == target[look])
                ++look;
            if (look < len && (look - end) <= 4u && (look - i) < FL23_CP_CHUNK)
                end = look + 1u;
            else
                break;
        }
        size_t slen = end - i;
        if (cp->patch(base_va + (uint32_t)i, cur + i, target + i, slen) != PILOT_STATUS_OK)
            return 0;
        written += slen;
        i = end;
    }
    if (patched_bytes_out)
        *patched_bytes_out += written;
    return 1;
}

static int wait_cp_ready(const PilotApi *api)
{
    if (!api || !api->cp_mem || !api->cp_mem->read || !api->cp_mem->patch)
        return 0;
    uint32_t probe = 0u;
    for (uint32_t t = 0; t < 50u; ++t) {
        if (api->cp_mem->read(kFl23CpSpans[0].va, &probe, sizeof(probe)) == PILOT_STATUS_OK)
            return 1;
        pm_sleep_ms(100u);
    }
    return 0;
}

static void revert_cp_owned(const PilotCpMemApi *cp)
{
    for (size_t i = ARRAY_LEN(kFl23CpSpans); i > 0; --i) {
        size_t idx = i - 1u;
        if (!g_fl23.cp_owned[idx])
            continue;
        const Fl23CpSpan *sp = &kFl23CpSpans[idx];
        (void)cp->patch(sp->va, kFl23CpPatchBlob + sp->offset,
                        kFl23CpStockBlob + sp->offset, sp->len);
        g_fl23.cp_owned[idx] = 0u;
    }
}

static void revert_color_owned(const PilotCpMemApi *cp)
{
    static uint8_t s_cur[FL23_UNIT0D_SIZE];
    if (g_fl23.sd_has_gamma) {
        if (cp_read_buf(cp, FL23_GAMMA_VA, s_cur, FL23_GAMMA_SIZE))
            (void)cp_patch_diff(cp, FL23_GAMMA_VA, s_cur, g_fl23.gamma_saved,
                                FL23_GAMMA_SIZE, NULL);
        g_fl23.sd_has_gamma = 0;
    }
    if (g_fl23.color_mode == FL23_COLOR_SD_BIN) {
        if (g_fl23.sd_has_u0d && cp_read_buf(cp, FL23_UNIT0D_VA, s_cur, FL23_UNIT0D_SIZE))
            (void)cp_patch_diff(cp, FL23_UNIT0D_VA, s_cur, g_fl23.u0d_saved,
                                FL23_UNIT0D_SIZE, NULL);
        if (g_fl23.sd_has_u01 && cp_read_buf(cp, FL23_UNIT01_VA, s_cur, FL23_UNIT01_SIZE))
            (void)cp_patch_diff(cp, FL23_UNIT01_VA, s_cur, g_fl23.u01_saved,
                                FL23_UNIT01_SIZE, NULL);
    } else if (g_fl23.color_mode == FL23_COLOR_BUILTIN) {
        for (size_t i = ARRAY_LEN(kFl23ColorSpans); i > 0; --i) {
            size_t idx = i - 1u;
            if (!g_fl23.color_owned[idx])
                continue;
            const Fl23CpSpan *sp = &kFl23ColorSpans[idx];
            (void)cp->patch(sp->va, kFl23ColorPatchBlob + sp->offset,
                            kFl23ColorStockBlob + sp->offset, sp->len);
            g_fl23.color_owned[idx] = 0u;
        }
    }
    g_fl23.sd_has_u01 = 0;
    g_fl23.sd_has_u0d = 0;
    g_fl23.color_mode = FL23_COLOR_NONE;
}

static size_t load_sd_any(const PilotApi *api, const char *fname, uint8_t *buf, size_t cap)
{
    if (!api || !api->file || !api->file->read_bytes || !fname || !fname[0])
        return 0u;
    size_t got = 0u;
    if (api->file->read_bytes(api->file, fname, buf, cap, &got) != PILOT_STATUS_OK)
        return 0u;
    return got;
}

/* Minimal bounded JSON string extractor within [start, end). */
static int json_get_str(const char *start, const char *end, const char *key,
                        char *out, size_t out_cap)
{
    char pat[48];
    int pn = snprintf(pat, sizeof(pat), "\"%s\"", key);
    if (pn <= 0 || (size_t)pn >= sizeof(pat))
        return 0;
    const char *p = start;
    while (p < end) {
        const char *hit = strstr(p, pat);
        if (!hit || hit >= end)
            return 0;
        const char *q = hit + pn;
        while (q < end && (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n'))
            ++q;
        if (q < end && *q == ':') {
            ++q;
            while (q < end && (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n'))
                ++q;
            if (q < end && *q == '"') {
                ++q;
                const char *s = q;
                while (q < end && *q != '"')
                    ++q;
                if (q < end && q > s) {
                    size_t len = (size_t)(q - s);
                    if (len >= out_cap)
                        len = out_cap - 1u;
                    memcpy(out, s, len);
                    out[len] = '\0';
                    return 1;
                }
            }
            return 0;
        }
        p = hit + pn;
    }
    return 0;
}

static int json_find_obj(const char *buf, const char *end, const char *key,
                         const char **obj_s, const char **obj_e)
{
    char pat[48];
    int pn = snprintf(pat, sizeof(pat), "\"%s\"", key);
    if (pn <= 0 || (size_t)pn >= sizeof(pat))
        return 0;
    const char *hit = strstr(buf, pat);
    if (!hit || hit >= end)
        return 0;
    const char *q = hit + pn;
    while (q < end && *q != '{' && *q != ',')
        ++q;
    if (q >= end || *q != '{')
        return 0;
    int depth = 0;
    const char *s = q;
    while (q < end) {
        if (*q == '{') ++depth;
        else if (*q == '}' && --depth == 0) {
            *obj_s = s;
            *obj_e = q + 1;
            return 1;
        }
        ++q;
    }
    return 0;
}

static void add_preset(const char *name, const char *u01, const char *u0d, const char *gamma)
{
    if (g_preset_count >= FL23_MAX_PRESETS || !name || !name[0])
        return;
    Fl23Preset *p = &g_presets[g_preset_count];
    memset(p, 0, sizeof(*p));
    snprintf(p->name, sizeof(p->name), "%s", name);
    if (u01 && u01[0])
        snprintf(p->unit01, sizeof(p->unit01), "%s", u01);
    if (u0d && u0d[0])
        snprintf(p->unit0d, sizeof(p->unit0d), "%s", u0d);
    if (gamma && gamma[0])
        snprintf(p->gamma, sizeof(p->gamma), "%s", gamma);
    g_preset_labels[g_preset_count] = p->name;
    ++g_preset_count;
}

static void parse_filters_array(const char *buf, const char *end)
{
    const char *hit = strstr(buf, "\"filters\"");
    if (!hit || hit >= end)
        return;
    const char *q = hit + 9;
    while (q < end && *q != '[')
        ++q;
    if (q >= end || *q != '[')
        return;
    ++q;
    while (q < end && g_preset_count < FL23_MAX_PRESETS) {
        while (q < end && *q != '{' && *q != ']')
            ++q;
        if (q >= end || *q == ']')
            break;
        const char *obj_s = q;
        int depth = 0;
        while (q < end) {
            if (*q == '{') ++depth;
            else if (*q == '}' && --depth == 0) {
                ++q;
                break;
            }
            ++q;
        }
        const char *obj_e = q;
        char name[32] = {0}, u01[96] = {0}, u0d[96] = {0}, gamma[96] = {0};
        if (json_get_str(obj_s, obj_e, "name", name, sizeof(name))) {
            (void)json_get_str(obj_s, obj_e, "unit01", u01, sizeof(u01));
            (void)json_get_str(obj_s, obj_e, "unit0d", u0d, sizeof(u0d));
            (void)json_get_str(obj_s, obj_e, "gamma",  gamma, sizeof(gamma));
            if (u01[0] || u0d[0] || gamma[0])
                add_preset(name, u01, u0d, gamma);
        }
    }
}

void fl23_init_presets(const PilotApi *api)
{
    g_preset_count = 0u;
    add_preset("Off", NULL, NULL, NULL);
    add_preset("FL2", NULL, NULL, NULL);
    add_preset("FL3", NULL, NULL, NULL);

    char jbuf[4096];
    size_t got = 0u;
    if (!api || !api->file || !api->file->read_bytes ||
        api->file->read_bytes(api->file, "filters.json", jbuf, sizeof(jbuf) - 1u, &got) != PILOT_STATUS_OK ||
        got == 0u)
        return;
    jbuf[got] = '\0';
    const char *end = jbuf + got;

    size_t before = g_preset_count;
    parse_filters_array(jbuf, end);

    /* Fallback: also support custom5/custom6 objects if filters[] was not used */
    if (g_preset_count == before) {
        const char *c5_s = NULL, *c5_e = NULL;
        const char *c6_s = NULL, *c6_e = NULL;
        if (json_find_obj(jbuf, end, "custom5", &c5_s, &c5_e)) {
            char name[32] = "Custom5", u01[96] = {0}, u0d[96] = {0}, gamma[96] = {0};
            (void)json_get_str(c5_s, c5_e, "name", name, sizeof(name));
            (void)json_get_str(c5_s, c5_e, "unit01", u01, sizeof(u01));
            (void)json_get_str(c5_s, c5_e, "unit0d", u0d, sizeof(u0d));
            (void)json_get_str(c5_s, c5_e, "gamma",  gamma, sizeof(gamma));
            if (u01[0] || u0d[0] || gamma[0])
                add_preset(name, u01, u0d, gamma);
        }
        if (json_find_obj(jbuf, end, "custom6", &c6_s, &c6_e)) {
            char name[32] = "Custom6", u01[96] = {0}, u0d[96] = {0}, gamma[96] = {0};
            (void)json_get_str(c6_s, c6_e, "name", name, sizeof(name));
            (void)json_get_str(c6_s, c6_e, "unit01", u01, sizeof(u01));
            (void)json_get_str(c6_s, c6_e, "unit0d", u0d, sizeof(u0d));
            (void)json_get_str(c6_s, c6_e, "gamma",  gamma, sizeof(gamma));
            if (u01[0] || u0d[0] || gamma[0])
                add_preset(name, u01, u0d, gamma);
        }
    }
}

size_t fl23_get_choice_count(void)
{
    if (g_preset_count == 0u) {
        add_preset("Off", NULL, NULL, NULL);
        add_preset("FL2", NULL, NULL, NULL);
        add_preset("FL3", NULL, NULL, NULL);
    }
    return g_preset_count;
}

const char *const *fl23_get_choice_labels(void)
{
    (void)fl23_get_choice_count();
    return g_preset_labels;
}

static void apply_builtin_u01_slot(uint8_t *dst_u01, const uint8_t *saved_u01,
                                   uint32_t target_slot, int src_is_fl3)
{
    uint8_t tmp[FL23_UNIT01_SIZE];
    memcpy(tmp, saved_u01, FL23_UNIT01_SIZE);
    for (size_t i = 0; i < ARRAY_LEN(kFl23ColorSpans); ++i) {
        const Fl23CpSpan *sp = &kFl23ColorSpans[i];
        if (sp->va >= FL23_UNIT01_VA && sp->va + sp->len <= FL23_UNIT01_VA + FL23_UNIT01_SIZE) {
            memcpy(tmp + (sp->va - FL23_UNIT01_VA), kFl23ColorPatchBlob + sp->offset, sp->len);
        }
    }
    uint32_t src_slot = src_is_fl3 ? FL23_C6_SLOT : FL23_C5_SLOT;
    uint32_t idx_off  = (target_slot == FL23_C5_SLOT) ? FL23_U01_IDX_C5 : FL23_U01_IDX_C6;
    dst_u01[idx_off] = (uint8_t)target_slot;
    memcpy(dst_u01 + FL23_U01_SLOT_BASE + target_slot * FL23_U01_SLOT_SIZE,
           tmp + FL23_U01_SLOT_BASE + src_slot * FL23_U01_SLOT_SIZE,
           FL23_U01_SLOT_SIZE);
}

static void apply_builtin_u0d_slot(uint8_t *dst_u0d, const uint8_t *saved_u0d,
                                   uint32_t target_slot, int src_is_fl3)
{
    uint8_t tmp[FL23_UNIT0D_SIZE];
    memcpy(tmp, saved_u0d, FL23_UNIT0D_SIZE);
    for (size_t i = 0; i < ARRAY_LEN(kFl23ColorSpans); ++i) {
        const Fl23CpSpan *sp = &kFl23ColorSpans[i];
        if (sp->va >= FL23_UNIT0D_VA && sp->va + sp->len <= FL23_UNIT0D_VA + FL23_UNIT0D_SIZE) {
            memcpy(tmp + (sp->va - FL23_UNIT0D_VA), kFl23ColorPatchBlob + sp->offset, sp->len);
        }
    }
    uint32_t src_slot = src_is_fl3 ? FL23_C6_SLOT : FL23_C5_SLOT;
    uint32_t idx_off  = (target_slot == FL23_C5_SLOT) ? FL23_U0D_IDX_C5 : FL23_U0D_IDX_C6;
    dst_u0d[idx_off] = (uint8_t)target_slot;
    memcpy(dst_u0d + FL23_U0D_SLOT_BASE + target_slot * FL23_U0D_SLOT_SIZE,
           tmp + FL23_U0D_SLOT_BASE + src_slot * FL23_U0D_SLOT_SIZE,
           FL23_U0D_SLOT_SIZE);
}

static void apply_sd_u01_slot(const PilotApi *api, uint8_t *dst_u01, const uint8_t *saved_u01,
                              uint32_t target_slot, const char *path)
{
    static uint8_t s_tmp[FL23_UNIT01_SIZE];
    size_t n = load_sd_any(api, path, s_tmp, sizeof(s_tmp));
    uint32_t idx_off = (target_slot == FL23_C5_SLOT) ? FL23_U01_IDX_C5 : FL23_U01_IDX_C6;
    if (n == FL23_UNIT01_SIZE) {
        uint32_t src_slot = target_slot;
        if (target_slot == FL23_C6_SLOT &&
            memcmp(s_tmp + FL23_U01_SLOT_BASE + FL23_C6_SLOT * FL23_U01_SLOT_SIZE,
                   saved_u01 + FL23_U01_SLOT_BASE + FL23_C6_SLOT * FL23_U01_SLOT_SIZE,
                   FL23_U01_SLOT_SIZE) == 0 &&
            memcmp(s_tmp + FL23_U01_SLOT_BASE + FL23_C5_SLOT * FL23_U01_SLOT_SIZE,
                   saved_u01 + FL23_U01_SLOT_BASE + FL23_C5_SLOT * FL23_U01_SLOT_SIZE,
                   FL23_U01_SLOT_SIZE) != 0) {
            src_slot = FL23_C5_SLOT;
        }
        dst_u01[idx_off] = (uint8_t)target_slot;
        memcpy(dst_u01 + FL23_U01_SLOT_BASE + target_slot * FL23_U01_SLOT_SIZE,
               s_tmp + FL23_U01_SLOT_BASE + src_slot * FL23_U01_SLOT_SIZE,
               FL23_U01_SLOT_SIZE);
    } else if (n == FL23_U01_SLOT_SIZE) {
        dst_u01[idx_off] = (uint8_t)target_slot;
        memcpy(dst_u01 + FL23_U01_SLOT_BASE + target_slot * FL23_U01_SLOT_SIZE,
               s_tmp, FL23_U01_SLOT_SIZE);
    }
}

static void apply_sd_u0d_slot(const PilotApi *api, uint8_t *dst_u0d, const uint8_t *saved_u0d,
                              uint32_t target_slot, const char *path)
{
    static uint8_t s_tmp[FL23_UNIT0D_SIZE];
    size_t n = load_sd_any(api, path, s_tmp, sizeof(s_tmp));
    uint32_t idx_off = (target_slot == FL23_C5_SLOT) ? FL23_U0D_IDX_C5 : FL23_U0D_IDX_C6;
    if (n == FL23_UNIT0D_SIZE) {
        uint32_t src_slot = target_slot;
        if (target_slot == FL23_C6_SLOT &&
            memcmp(s_tmp + FL23_U0D_SLOT_BASE + FL23_C6_SLOT * FL23_U0D_SLOT_SIZE,
                   saved_u0d + FL23_U0D_SLOT_BASE + FL23_C6_SLOT * FL23_U0D_SLOT_SIZE,
                   FL23_U0D_SLOT_SIZE) == 0 &&
            memcmp(s_tmp + FL23_U0D_SLOT_BASE + FL23_C5_SLOT * FL23_U0D_SLOT_SIZE,
                   saved_u0d + FL23_U0D_SLOT_BASE + FL23_C5_SLOT * FL23_U0D_SLOT_SIZE,
                   FL23_U0D_SLOT_SIZE) != 0) {
            src_slot = FL23_C5_SLOT;
        }
        dst_u0d[idx_off] = (uint8_t)target_slot;
        memcpy(dst_u0d + FL23_U0D_SLOT_BASE + target_slot * FL23_U0D_SLOT_SIZE,
               s_tmp + FL23_U0D_SLOT_BASE + src_slot * FL23_U0D_SLOT_SIZE,
               FL23_U0D_SLOT_SIZE);
    } else if (n == 576u || n == FL23_U0D_SLOT_SIZE) {
        dst_u0d[idx_off] = (uint8_t)target_slot;
        memcpy(dst_u0d + FL23_U0D_SLOT_BASE + target_slot * FL23_U0D_SLOT_SIZE,
               s_tmp, n);
    }
}

static int apply_sd_gamma_slot(const PilotApi *api, uint8_t *dst_gamma,
                               int is_c6, const char *path)
{
    static uint8_t s_tmp[FL23_GAMMA_SIZE];
    size_t n = load_sd_any(api, path, s_tmp, sizeof(s_tmp));
    size_t still_off = is_c6 ? 576u : 0u;
    size_t movie_off = is_c6 ? 1728u : 1152u;
    if (n == FL23_GAMMA_SIZE) {
        memcpy(dst_gamma + still_off, s_tmp + still_off, 576u);
        memcpy(dst_gamma + movie_off, s_tmp + movie_off, 576u);
        return 1;
    } else if (n == 1152u) {
        memcpy(dst_gamma + still_off, s_tmp, 576u);
        memcpy(dst_gamma + movie_off, s_tmp + 576u, 576u);
        return 1;
    } else if (n == 576u) {
        memcpy(dst_gamma + still_off, s_tmp, 576u);
        memcpy(dst_gamma + movie_off, s_tmp, 576u);
        return 1;
    }
    return 0;
}

static int fl23_apply_slots(const PilotApi *api, int c5_idx, int c6_idx, char *detail, size_t cap)
{
    if (g_fl23.active) {
        snprintf(detail, cap, "already_applied");
        return 1;
    }
    size_t cnt = fl23_get_choice_count();
    if (c5_idx < 0 || (size_t)c5_idx >= cnt) c5_idx = 0;
    if (c6_idx < 0 || (size_t)c6_idx >= cnt) c6_idx = 0;
    if (c5_idx == 0 && c6_idx == 0) {
        snprintf(detail, cap, "off");
        return 1;
    }

    uint64_t ap_base = pm_find_so_base("appFw.so");
    if (!ap_base) {
        snprintf(detail, cap, "appfw_not_found");
        return 0;
    }
    if (!wait_cp_ready(api)) {
        snprintf(detail, cap, "cp_mem_unavail");
        return 0;
    }
    const PilotCpMemApi *cp = api->cp_mem;

    /* 1. AP layer */
    uint64_t ap_va = ap_base + FL23_AP_OFF;
    const uint8_t *ap_cur = (const uint8_t *)(uintptr_t)ap_va;
    int ap_pre = 0;
    if (memcmp(ap_cur, kFl23ApPatch, FL23_AP_LEN) == 0) {
        ap_pre = 1;
        g_fl23.ap_owned = 0;
    } else if (memcmp(ap_cur, kFl23ApStock, FL23_AP_LEN) == 0) {
        if (!patch_ap_window(ap_va, kFl23ApStock, kFl23ApPatch)) {
            snprintf(detail, cap, "ap_patch_fail");
            return 0;
        }
        g_fl23.ap_owned = 1;
    } else {
        snprintf(detail, cap, "ap_conflict");
        return 0;
    }

    /* 2. CP code/table layer */
    memset(g_fl23.cp_owned, 0, sizeof(g_fl23.cp_owned));
    size_t cp_patched = 0u, cp_pre = 0u;
    uint8_t cur_buf[FL23_CP_CHUNK];
    for (size_t i = 0; i < ARRAY_LEN(kFl23CpSpans); ++i) {
        const Fl23CpSpan *sp = &kFl23CpSpans[i];
        const uint8_t *st = kFl23CpStockBlob + sp->offset;
        const uint8_t *pa = kFl23CpPatchBlob + sp->offset;
        if (cp->read(sp->va, cur_buf, sp->len) != PILOT_STATUS_OK) {
            revert_cp_owned(cp);
            if (g_fl23.ap_owned) {
                (void)patch_ap_window(ap_va, kFl23ApPatch, kFl23ApStock);
                g_fl23.ap_owned = 0;
            }
            snprintf(detail, cap, "cp_read_fail idx=%zu", i);
            return 0;
        }
        if (memcmp(cur_buf, pa, sp->len) == 0) {
            ++cp_pre;
            continue;
        }
        if (memcmp(cur_buf, st, sp->len) != 0) {
            if (sp->va >= FL23_GAMMA_VA && sp->va + sp->len <= FL23_GAMMA_VA + FL23_GAMMA_SIZE)
                continue;
            revert_cp_owned(cp);
            if (g_fl23.ap_owned) {
                (void)patch_ap_window(ap_va, kFl23ApPatch, kFl23ApStock);
                g_fl23.ap_owned = 0;
            }
            snprintf(detail, cap, "cp_mismatch idx=%zu va=0x%08x", i, sp->va);
            return 0;
        }
        if (cp->patch(sp->va, st, pa, sp->len) != PILOT_STATUS_OK) {
            revert_cp_owned(cp);
            if (g_fl23.ap_owned) {
                (void)patch_ap_window(ap_va, kFl23ApPatch, kFl23ApStock);
                g_fl23.ap_owned = 0;
            }
            snprintf(detail, cap, "cp_patch_fail idx=%zu", i);
            return 0;
        }
        g_fl23.cp_owned[i] = 1u;
        ++cp_patched;
    }

    /* 3. Color unit & optional filters.json / SD .bin layer */
    size_t col_bytes = 0u;
    const Fl23Preset *p5 = (c5_idx > 0) ? &g_presets[c5_idx] : NULL;
    const Fl23Preset *p6 = (c6_idx > 0) ? &g_presets[c6_idx] : NULL;

    /* Always align per-slot Gamma LUT (0x011D82B8..0x011D8BB8, 4x 576 B) */
    if (!cp_read_buf(cp, FL23_GAMMA_VA, g_fl23.gamma_saved, FL23_GAMMA_SIZE)) {
        revert_color_owned(cp);
        revert_cp_owned(cp);
        if (g_fl23.ap_owned) {
            (void)patch_ap_window(ap_va, kFl23ApPatch, kFl23ApStock);
            g_fl23.ap_owned = 0;
        }
        snprintf(detail, cap, "gamma_rd_fail");
        return 0;
    }
    memcpy(g_fl23.gamma_target, g_fl23.gamma_saved, FL23_GAMMA_SIZE);
    {
        const uint8_t *g_st = kFl23CpStockBlob + 416u;
        const uint8_t *g_pa = kFl23CpPatchBlob + 416u;
        if (c5_idx == FL23_PRESET_OFF) {
            memcpy(g_fl23.gamma_target + 0u,    g_st + 0u,    576u);
            memcpy(g_fl23.gamma_target + 1152u, g_st + 1152u, 576u);
        } else if (c5_idx == FL23_PRESET_BUILTIN_FL3) {
            memcpy(g_fl23.gamma_target + 0u,    g_pa + 576u,  576u);
            memcpy(g_fl23.gamma_target + 1152u, g_pa + 1728u, 576u);
        } else if (p5 && p5->gamma[0]) {
            (void)apply_sd_gamma_slot(api, g_fl23.gamma_target, 0, p5->gamma);
        }

        if (c6_idx == FL23_PRESET_OFF) {
            memcpy(g_fl23.gamma_target + 576u,  g_st + 576u,  576u);
            memcpy(g_fl23.gamma_target + 1728u, g_st + 1728u, 576u);
        } else if (c6_idx == FL23_PRESET_BUILTIN_FL2) {
            memcpy(g_fl23.gamma_target + 576u,  g_pa + 0u,    576u);
            memcpy(g_fl23.gamma_target + 1728u, g_pa + 1152u, 576u);
        } else if (p6 && p6->gamma[0]) {
            (void)apply_sd_gamma_slot(api, g_fl23.gamma_target, 1, p6->gamma);
        }

        if (memcmp(g_fl23.gamma_saved, g_fl23.gamma_target, FL23_GAMMA_SIZE) != 0) {
            if (!cp_patch_diff(cp, FL23_GAMMA_VA, g_fl23.gamma_saved, g_fl23.gamma_target,
                               FL23_GAMMA_SIZE, &col_bytes)) {
                revert_color_owned(cp);
                revert_cp_owned(cp);
                if (g_fl23.ap_owned) {
                    (void)patch_ap_window(ap_va, kFl23ApPatch, kFl23ApStock);
                    g_fl23.ap_owned = 0;
                }
                snprintf(detail, cap, "gamma_patch_fail");
                return 0;
            }
            g_fl23.sd_has_gamma = 1;
        }
    }

    g_fl23.color_mode = FL23_COLOR_SD_BIN;
    if (!cp_read_buf(cp, FL23_UNIT01_VA, g_fl23.u01_saved, FL23_UNIT01_SIZE)) {
        revert_color_owned(cp);
        revert_cp_owned(cp);
        if (g_fl23.ap_owned) {
            (void)patch_ap_window(ap_va, kFl23ApPatch, kFl23ApStock);
            g_fl23.ap_owned = 0;
        }
        snprintf(detail, cap, "u01_rd_fail");
        return 0;
    }
    memcpy(g_fl23.u01_target, g_fl23.u01_saved, FL23_UNIT01_SIZE);
    if (c5_idx == FL23_PRESET_BUILTIN_FL2 || c5_idx == FL23_PRESET_BUILTIN_FL3)
        apply_builtin_u01_slot(g_fl23.u01_target, g_fl23.u01_saved, FL23_C5_SLOT, c5_idx == FL23_PRESET_BUILTIN_FL3);
    else if (p5 && p5->unit01[0])
        apply_sd_u01_slot(api, g_fl23.u01_target, g_fl23.u01_saved, FL23_C5_SLOT, p5->unit01);
    if (c6_idx == FL23_PRESET_BUILTIN_FL2 || c6_idx == FL23_PRESET_BUILTIN_FL3)
        apply_builtin_u01_slot(g_fl23.u01_target, g_fl23.u01_saved, FL23_C6_SLOT, c6_idx == FL23_PRESET_BUILTIN_FL3);
    else if (p6 && p6->unit01[0])
        apply_sd_u01_slot(api, g_fl23.u01_target, g_fl23.u01_saved, FL23_C6_SLOT, p6->unit01);

    if (!cp_patch_diff(cp, FL23_UNIT01_VA, g_fl23.u01_saved, g_fl23.u01_target,
                       FL23_UNIT01_SIZE, &col_bytes)) {
        revert_color_owned(cp);
        revert_cp_owned(cp);
        if (g_fl23.ap_owned) {
            (void)patch_ap_window(ap_va, kFl23ApPatch, kFl23ApStock);
            g_fl23.ap_owned = 0;
        }
        snprintf(detail, cap, "u01_patch_fail");
        return 0;
    }
    g_fl23.sd_has_u01 = 1;

    if (!cp_read_buf(cp, FL23_UNIT0D_VA, g_fl23.u0d_saved, FL23_UNIT0D_SIZE)) {
        revert_color_owned(cp);
        revert_cp_owned(cp);
        if (g_fl23.ap_owned) {
            (void)patch_ap_window(ap_va, kFl23ApPatch, kFl23ApStock);
            g_fl23.ap_owned = 0;
        }
        snprintf(detail, cap, "u0d_rd_fail");
        return 0;
    }
    memcpy(g_fl23.u0d_target, g_fl23.u0d_saved, FL23_UNIT0D_SIZE);
    if (c5_idx == FL23_PRESET_BUILTIN_FL2 || c5_idx == FL23_PRESET_BUILTIN_FL3)
        apply_builtin_u0d_slot(g_fl23.u0d_target, g_fl23.u0d_saved, FL23_C5_SLOT, c5_idx == FL23_PRESET_BUILTIN_FL3);
    else if (p5 && p5->unit0d[0])
        apply_sd_u0d_slot(api, g_fl23.u0d_target, g_fl23.u0d_saved, FL23_C5_SLOT, p5->unit0d);
    if (c6_idx == FL23_PRESET_BUILTIN_FL2 || c6_idx == FL23_PRESET_BUILTIN_FL3)
        apply_builtin_u0d_slot(g_fl23.u0d_target, g_fl23.u0d_saved, FL23_C6_SLOT, c6_idx == FL23_PRESET_BUILTIN_FL3);
    else if (p6 && p6->unit0d[0])
        apply_sd_u0d_slot(api, g_fl23.u0d_target, g_fl23.u0d_saved, FL23_C6_SLOT, p6->unit0d);

    if (!cp_patch_diff(cp, FL23_UNIT0D_VA, g_fl23.u0d_saved, g_fl23.u0d_target,
                       FL23_UNIT0D_SIZE, &col_bytes)) {
        revert_color_owned(cp);
        revert_cp_owned(cp);
        if (g_fl23.ap_owned) {
            (void)patch_ap_window(ap_va, kFl23ApPatch, kFl23ApStock);
            g_fl23.ap_owned = 0;
        }
        snprintf(detail, cap, "u0d_patch_fail");
        return 0;
    }
    g_fl23.sd_has_u0d = 1;

    apply_title_overrides(ap_base, p5 ? p5->name : NULL, p6 ? p6->name : NULL);
    snprintf(detail, cap, "c5=%s c6=%s ap=%s cp=%zu/%zu col=%zu th=%d",
             p5 ? p5->name : "Off", p6 ? p6->name : "Off",
             ap_pre ? "perm" : "ram", cp_patched, cp_pre, col_bytes,
             g_title_hook_on);
    g_fl23.active = 1;
    return 1;
}

static int fl23_apply(const PilotApi *api, char *detail, size_t cap)
{
    return fl23_apply_slots(api, FL23_PRESET_BUILTIN_FL2, FL23_PRESET_BUILTIN_FL3, detail, cap);
}

static int fl23_revert(const PilotApi *api, char *detail, size_t cap);

int fl23_set_slots(const PilotApi *api, int c5_idx, int c6_idx, char *detail, size_t cap)
{
    if (g_fl23.active) {
        char rbuf[64] = {0};
        (void)fl23_revert(api, rbuf, sizeof(rbuf));
    }
    if (c5_idx <= 0 && c6_idx <= 0) {
        snprintf(detail, cap, "reverted");
        return 1;
    }
    return fl23_apply_slots(api, c5_idx, c6_idx, detail, cap);
}

static int run_mode_trans_0x25(uint64_t appfw, uint32_t target_sysmode)
{
    typedef void *(*get_seq_mgr_fn)(void);
    typedef void  (*set_req_sysmode_fn)(uint32_t sysmode, uint32_t option);
    typedef void  (*start_mt_fn)(void *mgr, uint32_t seq_id, const void *done_cond, uint32_t flag);
    typedef void *(*find_pending_seq_fn)(void *mgr, uint32_t seq_id);

    get_seq_mgr_fn      get_mgr      = (get_seq_mgr_fn)(uintptr_t)(appfw + 0x328B434ULL);
    set_req_sysmode_fn  set_sysmode  = (set_req_sysmode_fn)(uintptr_t)(appfw + 0x2D89DD4ULL);
    start_mt_fn         start_mt     = (start_mt_fn)(uintptr_t)(appfw + 0x32E193CULL);
    find_pending_seq_fn find_pending = (find_pending_seq_fn)(uintptr_t)(appfw + 0x328BA30ULL);

    void *mgr = get_mgr();
    if (!mgr)
        return 0;
    set_sysmode(target_sysmode, 0u);
    uint64_t done_cond = 0u;
    start_mt(mgr, 0x25u, &done_cond, 1u);
    pm_sleep_ms(50u);
    for (uint32_t w = 0u; w < 80u && find_pending(mgr, 0x25u); ++w)
        pm_sleep_ms(30u);
    uint32_t cur_sm = 0u;
    memcpy(&cur_sm, (const void *)(uintptr_t)(appfw + 0x8D2E298ULL), sizeof(cur_sm));
    return (find_pending(mgr, 0x25u) == NULL && cur_sm == target_sysmode);
}

void fl23_refresh_lv(const PilotApi *api)
{
    uint64_t appfw = pm_find_so_base("appFw.so");
    if (!appfw)
        return;
    uint32_t orig_sm = 0u;
    memcpy(&orig_sm, (const void *)(uintptr_t)(appfw + 0x8D2E298ULL), sizeof(orig_sm));
    if (orig_sm != 2u && orig_sm != 3u)
        return;
    if (run_mode_trans_0x25(appfw, 4u)) {
        pm_sleep_ms(40u);
        (void)run_mode_trans_0x25(appfw, orig_sm);
    }
    pm_emit_log(api, "UTILS_fl23 lv_refresh=1");
}

static int fl23_revert(const PilotApi *api, char *detail, size_t cap)
{
    if (!g_fl23.active) {
        snprintf(detail, cap, "not_active");
        return 1;
    }
    if (api && api->cp_mem && api->cp_mem->patch) {
        revert_color_owned(api->cp_mem);
        revert_cp_owned(api->cp_mem);
    }
    if (g_fl23.ap_owned) {
        uint64_t ap_base = pm_find_so_base("appFw.so");
        if (ap_base)
            (void)patch_ap_window(ap_base + FL23_AP_OFF, kFl23ApPatch, kFl23ApStock);
        g_fl23.ap_owned = 0;
    }
    apply_title_overrides(pm_find_so_base("appFw.so"), NULL, NULL);
    g_fl23.active = 0;
    snprintf(detail, cap, "reverted");
    return 1;
}

static PilotUtilState fl23_status(const PilotApi *api, char *detail, size_t cap)
{
    (void)api;
    if (g_fl23.active) {
        snprintf(detail, cap, g_fl23.color_mode == FL23_COLOR_SD_BIN ? "sd_bin" : "builtin");
        return PILOT_UTIL_STATE_APPLIED;
    }
    uint64_t ap_base = pm_find_so_base("appFw.so");
    if (!ap_base) {
        snprintf(detail, cap, "no_appfw");
        return PILOT_UTIL_STATE_UNAVAIL;
    }
    const uint8_t *ap_cur = (const uint8_t *)(uintptr_t)(ap_base + FL23_AP_OFF);
    int ap_on = (memcmp(ap_cur, kFl23ApPatch, FL23_AP_LEN) == 0);
    int ap_st = (memcmp(ap_cur, kFl23ApStock, FL23_AP_LEN) == 0);
    if (!ap_on && !ap_st) {
        snprintf(detail, cap, "ap_conflict");
        return PILOT_UTIL_STATE_CONFLICT;
    }
    if (ap_on) {
        snprintf(detail, cap, "prepatched");
        return PILOT_UTIL_STATE_PREPATCHED;
    }
    snprintf(detail, cap, "stock");
    return PILOT_UTIL_STATE_ORIGINAL;
}

const PilotUtilTool g_util_fl23 = {
    .id     = "fl23",
    .apply  = fl23_apply,
    .revert = fl23_revert,
    .status = fl23_status,
};
