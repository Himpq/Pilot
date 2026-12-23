/* ILCE-6700 2.00. Use the model transaction while EI support is still present. */
#pragma once

static int cei_request_log_mode(const PilotApProcMaps *maps, uint64_t base,
                                uint32_t mode)
{
    if (mode > 3u)
        return 0;
    const uint64_t ctor = base + 0x2D1B0BCu;
    const uint64_t setter = base + 0x2E0E768u;
    int c = pilot_ap_find_region(maps, ctor, 20);
    int s = pilot_ap_find_region(maps, setter, 0x94);
    if (c < 0 || s < 0 || (maps->entries[c].prot & 5) != 5 ||
        (maps->entries[s].prot & 5) != 5 ||
        rd_le(ctor, 4) != 0xf0030021 || rd_le(ctor + 4, 4) != 0x913d6021 ||
        rd_le(ctor + 16, 4) != 0xd65f03c0 ||
        rd_le(setter, 4) != 0xa9ba7bfd || rd_le(setter + 0x5c, 4) != 0x97fffef4)
        return 0;

    typedef void (*HolderFn)(uint64_t *);
    typedef void (*LogFn)(uint64_t *, uint32_t);
    uint64_t holder = 0;
    ((HolderFn)(uintptr_t)ctor)(&holder);
    ((LogFn)(uintptr_t)setter)(&holder, mode);
    ((HolderFn)(uintptr_t)(ctor + 16))(&holder);
    return 1;
}

static int cei_request_log_off(const PilotApProcMaps *maps, uint64_t base)
{
    return cei_request_log_mode(maps, base, 0u);
}

/* Re-submit the active Cine EI / Flexible ISO log mode after runtime patches
 * land so CP and UI refresh out of the pre-patch boot state.
 * No-op when Log is Off (0) or Log Shooting (1). */
static int cei_refresh_active_log(const PilotApProcMaps *maps, uint64_t base,
                                  uint32_t *out_mode)
{
    const uint64_t addr = base + 0x8D36D58u;
    if (out_mode)
        *out_mode = 0u;
    if (base != g_cei.base || !is_rw_data(maps, addr, 4))
        return 0;
    uint32_t mode = (uint32_t)rd_le(addr, 4);
    if (out_mode)
        *out_mode = mode;
    if (mode != 2u && mode != 3u)
        return -1;
    return cei_request_log_mode(maps, base, mode);
}

/* Single-widget creation for LCD 295 (No1148_CineEIBaseISO, idx 0x127) when
 * cold boot took the param-only branch (0x1945710: cp=1, w=NULL, p!=NULL).
 * Uses the native 10MB view bump arena (view+0x5DD8, cursor view+0xA05DD8) and
 * the native full-widget factory table (0x449A430) on the UI thread. */
#define CEI_LV_LCD_VTABLE_UPDATE_OFF 0x4C6DBF8ull
#define CEI_LV_LCD_LAYOUT_GOT_OFF    0x4EF70A8ull
#define CEI_LV_LCD_LAYOUT_OFF        0x50749F0ull
#define CEI_LV_VIEW_STRING_TYPE_OFF  0x8343B90ull
#define CEI_LV_VIEW_MODEL_GET_OFF    0x19452F8ull
#define CEI_LV_FULL_FACTORY_TBL_OFF  0x449A430ull
#define CEI_LV_VIEW_ARENA_OFF        0x5DD8ull
#define CEI_LV_VIEW_CURSOR_OFF       0xA05DD8ull
#define CEI_LV_VIEW_CTX_OFF          0xA05DE0ull
#define CEI_LV_VIEW_COUNT_OFF        0x5DD0ull
#define CEI_LV_VIEW_WIDGETS_OFF      0xA05E00ull
#define CEI_LV_WIDGET_PARAM_OFF      0x1D0ull
#define CEI_LV_CINE_EI_IDX           0x127u

typedef void (*CeiLvUpdateFn)(void *presenter, uint32_t flag);
typedef void *(*CeiFactoryFn)(void *arena, uint32_t *cursor,
                              const void *ctx, const void *desc);
typedef void *(*CeiGetParamFn)(void *widget);
typedef void (*CeiBindFn)(void *widget, const void *arg);
typedef void (*CeiVoidFn)(void *widget);
typedef void (*CeiSetU32Fn)(void *widget, uint32_t val);

typedef struct CeiCreateSnap {
    uint32_t done;
    uint32_t ok;
    uint32_t stage;
    uint32_t old_cp;
    uint32_t type_id;
    uint32_t cur_before;
    uint32_t cur_after;
    uint32_t old_vis;
    uint32_t old_rid;
    uint64_t view;
    uint64_t factory;
    uint64_t new_w;
    uint64_t new_p;
    int32_t  rx, ry, rw, rh;
} CeiCreateSnap;

static CeiLvUpdateFn g_cei_diag_orig_update = NULL;
static volatile int g_cei_diag_hooked = 0;
static volatile int g_cei_create_pending = 0;
static CeiCreateSnap g_cei_create_snap;

static void cei_try_create_w295(void *presenter, uint32_t *flag_out)
{
    CeiCreateSnap s;
    memset(&s, 0, sizeof(s));
    const uint64_t base = g_cei.base;
    if (!presenter || !base) { s.stage = 1u; goto out; }

    uint8_t *layout = *(uint8_t *const *)(uintptr_t)(base + CEI_LV_LCD_LAYOUT_GOT_OFF);
    uint8_t *p = (uint8_t *)presenter;
    uint8_t *view = *(uint8_t *const *)(p + 8u);
    uint8_t *model = *(uint8_t *const *)(p + 16u);
    if (!view || !model || (uintptr_t)layout != base + CEI_LV_LCD_LAYOUT_OFF) {
        s.stage = 2u; goto out;
    }
    s.view = (uint64_t)(uintptr_t)view;

    uintptr_t *view_vt = *(uintptr_t *const *)view;
    uint64_t count = *(const uint64_t *)(view + CEI_LV_VIEW_COUNT_OFF);
    if (!view_vt || view_vt[6] != base + CEI_LV_VIEW_MODEL_GET_OFF ||
        model != view + 16u || count <= CEI_LV_CINE_EI_IDX || count > 999u) {
        s.stage = 3u; goto out;
    }

    uint8_t *record = layout + (uintptr_t)CEI_LV_CINE_EI_IDX * 0x60u;
    uint8_t *entry  = model  + (uintptr_t)CEI_LV_CINE_EI_IDX * 0x18u;
    uintptr_t type_addr = base + CEI_LV_VIEW_STRING_TYPE_OFF;
    if (*(const uintptr_t *)record != type_addr ||
        *(const uint32_t *)(record + 8u) != CEI_LV_CINE_EI_IDX) {
        s.stage = 4u; goto out;
    }

    void **wslot = (void **)(view + CEI_LV_VIEW_WIDGETS_OFF +
                             (uintptr_t)CEI_LV_CINE_EI_IDX * 8u);
    uint8_t *old_param = *(uint8_t *const *)(entry + 16u);
    s.old_cp = record[0x58u];
    if (*wslot != NULL) { s.stage = 5u; goto out; } /* already exists */
    if (!old_param)     { s.stage = 6u; goto out; } /* no param to preserve */

    s.old_vis = old_param[0x2Cu];
    s.old_rid = *(const uint32_t *)(old_param + 0x30u);

    const uint8_t *type_desc = (const uint8_t *)type_addr;
    int32_t type_id = *(const int32_t *)(type_desc + 8u);
    s.type_id = (uint32_t)type_id;
    if (type_id < 0 || type_id >= 128) { s.stage = 7u; goto out; }

    CeiFactoryFn const *ftbl = (CeiFactoryFn const *)(uintptr_t)(base + CEI_LV_FULL_FACTORY_TBL_OFF);
    CeiFactoryFn fn = ftbl[type_id];
    uint64_t fn_addr = (uint64_t)(uintptr_t)fn;
    s.factory = fn_addr;
    if (fn_addr < base + 0x1900000ull || fn_addr > base + 0x2000000ull) {
        s.stage = 8u; goto out;
    }

    uint32_t *cursor = (uint32_t *)(view + CEI_LV_VIEW_CURSOR_OFF);
    s.cur_before = *cursor;
    if (s.cur_before > 0x9FF000u) { s.stage = 9u; goto out; }

    /* Build native x2 (36B ctx) and x3 (48B desc) per 0x19455A8..0x1945630. */
    uint8_t ctx[40];
    memset(ctx, 0, sizeof(ctx));
    memcpy(ctx, view + CEI_LV_VIEW_CTX_OFF, 32u);
    uint32_t pres_id = *(const uint32_t *)(p + 24u);
    memcpy(ctx + 32u, &pres_id, 4u);

    uint8_t desc[48];
    memset(desc, 0, sizeof(desc));
    memcpy(desc + 0x00u, record + 0x08u, 4u);
    memcpy(desc + 0x08u, record + 0x10u, 8u);
    memcpy(desc + 0x10u, record + 0x18u, 8u);
    memcpy(desc + 0x18u, record + 0x20u, 20u);
    desc[0x2Cu] = 1u;

    memcpy(&s.rx, record + 0x20u, 4u);
    memcpy(&s.ry, record + 0x24u, 4u);
    memcpy(&s.rw, record + 0x28u, 4u);
    memcpy(&s.rh, record + 0x2Cu, 4u);

    void *new_w = fn(view + CEI_LV_VIEW_ARENA_OFF, cursor, ctx, desc);
    s.cur_after = *cursor;
    s.new_w = (uint64_t)(uintptr_t)new_w;
    if (!new_w) { s.stage = 10u; goto out; }

    uintptr_t *wvt = *(uintptr_t *const *)new_w;
    if (!wvt) { s.stage = 11u; goto out; }

    uint8_t *new_p = (uint8_t *)((CeiGetParamFn)wvt[0x140u / 8u])(new_w);
    s.new_p = (uint64_t)(uintptr_t)new_p;
    if (!new_p) { s.stage = 12u; goto out; }

    /* Bind widget + model entry exactly as in 0x194565C..0x19456B4. */
    *wslot = new_w;
    *(uintptr_t *)entry = *(const uintptr_t *)type_desc;
    *(uint32_t *)(entry + 8u) = (uint32_t)type_id;
    *(void **)(entry + 16u) = new_p;
    record[0x58u] = 0u;

    ((CeiBindFn)wvt[0x18u / 8u])(new_w, view + 0x0Cu);
    ((CeiVoidFn)wvt[0x148u / 8u])(new_w);
    ((CeiSetU32Fn)wvt[0x30u / 8u])(new_w, 0u);

    /* Preserve native state from old param & apply full view_string layout
     * init fields per 0x1945748..0x1945784 (rid, fonts, style, flags). */
    new_p[0x2Cu] = (uint8_t)s.old_vis;
    *(uint32_t *)(new_p + 0x30u) = s.old_rid;
    memcpy(new_p + 0x18u, record + 0x20u, 16u);
    {
        uint32_t rec_rid   = *(const uint32_t *)(record + 0x34u);
        uint32_t rec_style = *(const uint32_t *)(record + 0x38u);
        uint32_t rec_cnt   = *(const uint32_t *)(record + 0x3Cu);
        uint32_t rec_f0    = *(const uint32_t *)(record + 0x40u);
        uint32_t rec_f1    = *(const uint32_t *)(record + 0x44u);
        uint32_t rec_flags = *(const uint32_t *)(record + 0x4Cu);
        if (rec_rid && !s.old_rid)
            *(uint32_t *)(new_p + 0x30u) = rec_rid;
        if (rec_f0 && rec_f1 && rec_style) {
            *(uint32_t *)(new_p + 0x44u) = rec_f0;
            *(uint32_t *)(new_p + 0x48u) = rec_f1;
            *(uint32_t *)(new_p + 0x4Cu) = rec_style;
            *(uint32_t *)(new_p + 0x50u) = rec_cnt;
            *(uint32_t *)(new_p + 0x54u) = 0u;
        }
        *(uint32_t *)(new_p + 0x334u) = rec_flags;
    }

    s.ok = 1u;
    s.stage = 13u;
    if (flag_out)
        *flag_out = 1u;

out:
    g_cei_create_snap = s;
    __atomic_store_n(&g_cei_create_snap.done, 1u, __ATOMIC_RELEASE);
}

static void cei_diag_lv_update_hook(void *presenter, uint32_t flag)
{
    if (presenter &&
        __atomic_exchange_n(&g_cei_create_pending, 0, __ATOMIC_ACQ_REL)) {
        cei_try_create_w295(presenter, &flag);
    }
    if (g_cei_diag_orig_update)
        g_cei_diag_orig_update(presenter, flag);
}

static int cei_diag_hook_install(const PilotApProcMaps *maps, uint64_t base)
{
    const uint64_t slot_addr = base + CEI_LV_LCD_VTABLE_UPDATE_OFF;
    if (pilot_ap_find_region(maps, slot_addr, 8) < 0)
        return 0;
    if (!g_cei_diag_hooked) {
        uint64_t cur = rd_le(slot_addr, 8);
        if (!cur)
            return 0;
        g_cei_diag_orig_update = (CeiLvUpdateFn)(uintptr_t)cur;
        int sr = pilot_ap_find_region(maps, slot_addr, 8);
        int orig_prot = (maps->entries[sr].prot & 1u ? PROT_READ : 0) |
                        (maps->entries[sr].prot & 2u ? PROT_WRITE : 0) |
                        (maps->entries[sr].prot & 4u ? PROT_EXEC : 0);
        uint64_t hook_addr = (uint64_t)(uintptr_t)&cei_diag_lv_update_hook;
        if (!pilot_ap_patch_ro_bytes(slot_addr, &hook_addr, 8, orig_prot)) {
            g_cei_diag_orig_update = NULL;
            return 0;
        }
        g_cei_diag_hooked = 1;
    }
    memset(&g_cei_create_snap, 0, sizeof(g_cei_create_snap));
    uint64_t log_addr = base + 0x8D36D58u;
    uint32_t mode = is_rw_data(maps, log_addr, 4) ? (uint32_t)rd_le(log_addr, 4) : 0u;
    if (mode == 2u || mode == 3u)
        __atomic_store_n(&g_cei_create_pending, 1, __ATOMIC_RELEASE);
    return 1;
}

static void cei_diag_hook_remove(const PilotApProcMaps *maps, uint64_t base)
{
    if (!g_cei_diag_hooked)
        return;
    __atomic_store_n(&g_cei_create_pending, 0, __ATOMIC_RELEASE);
    const uint64_t slot_addr = base + CEI_LV_LCD_VTABLE_UPDATE_OFF;
    uint64_t cur = rd_le(slot_addr, 8);
    if (cur == (uint64_t)(uintptr_t)&cei_diag_lv_update_hook && g_cei_diag_orig_update) {
        int sr = pilot_ap_find_region(maps, slot_addr, 8);
        if (sr >= 0) {
            int orig_prot = (maps->entries[sr].prot & 1u ? PROT_READ : 0) |
                            (maps->entries[sr].prot & 2u ? PROT_WRITE : 0) |
                            (maps->entries[sr].prot & 4u ? PROT_EXEC : 0);
            uint64_t orig = (uint64_t)(uintptr_t)g_cei_diag_orig_update;
            (void)pilot_ap_patch_ro_bytes(slot_addr, &orig, 8, orig_prot);
        }
    }
    g_cei_diag_hooked = 0;
    g_cei_diag_orig_update = NULL;
}

int util_cine_ei_post_boot_refresh(const PilotApi *api)
{
    if (!api || !g_cei_diag_hooked)
        return 0;
    for (int i = 0; i < 20; ++i) {
        if (__atomic_load_n(&g_cei_create_snap.done, __ATOMIC_ACQUIRE)) {
            const CeiCreateSnap *s = &g_cei_create_snap;
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "UTILS_cine_ei w295_create ok=%u st=%u cp=%u tid=%u cur=0x%x->0x%x fn=0x%llx w=0x%llx p=0x%llx vis=%u rid=0x%x r=%d,%d,%d,%d",
                     s->ok, s->stage, s->old_cp, s->type_id,
                     s->cur_before, s->cur_after,
                     (unsigned long long)s->factory,
                     (unsigned long long)s->new_w,
                     (unsigned long long)s->new_p,
                     s->old_vis, s->old_rid, s->rx, s->ry, s->rw, s->rh);
            pm_emit_log(api, msg);
            return (int)s->ok;
        }
        pm_sleep_ms(150u);
    }
    return 0;
}

static int cei_prepare_exit(const PilotApProcMaps *maps, uint64_t base,
                            char *detail, size_t cap)
{
    const uint64_t addr = base + 0x8D36D58u;
    if (base != g_cei.base || !is_rw_data(maps, addr, 4)) {
        if (detail && cap) snprintf(detail, cap, "LOG_STATE_UNAVAILABLE");
        return 0;
    }
    uint32_t before = (uint32_t)rd_le(addr, 4);
    const char *result = "REVERT_8_1_OK";
    int ok = 1;
    if (before > 3) {
        result = "LOG_UNKNOWN";
        ok = 0;
    } else if (before >= 2 && !cei_request_log_off(maps, base)) {
        result = "LOG_API_MISMATCH";
        ok = 0;
    }
    uint32_t after = (uint32_t)rd_le(addr, 4);
    if (ok && after != (before == 1 ? 1u : 0u)) {
        result = "LOG_VERIFY_FAILED";
        ok = 0;
    }
    if (ok && before >= 2 && !check_engine_idle_basic(maps, base)) {
        result = "LOG_OFF_ENGINE_BUSY";
        ok = 0;
    }
    if (detail && cap) snprintf(detail, cap, "%s log=%u->%u", result, before, after);
    return ok;
}
