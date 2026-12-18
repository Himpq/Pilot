/* A7C II 2.01 (ILCE-7CM2) LiveView host adapter.
 * Extracted from the verified LV7 V6 prototype (tests/lv7_marker.c).
 *
 * Scope for initial bring-up:
 *   - Hooks scr0132_0001/0002 presenter update slots only if unoccupied.
 *   - Borrows dormant view_string slot 43 (mode=3, alpha!=0, visible_flag=0),
 *     temporarily sets mode=2 + geometry, calls pilot_canvas_attach_v2(), and
 *     restores or retires the host state when Sony reclaims the widget.
 *   - Touch, DISP, frame, shutter, CP sensors, and TextRM stay disabled until
 *     individually verified on hardware. */

#include "pilot_canvas_internal.h"
#include "canvas_target.h"
#include "targets/a7c2_fw201.h"

typedef void (*a7c2_update_fn)(void *presenter, uint32_t flags);

typedef struct {
    unsigned (*local_mode)(void *);
    void     (*set_mode)(void *, unsigned);
    unsigned char (*alpha)(void *);
    const float *(*xy)(void *);
    void     (*move)(void *, const float *);
    float    (*width)(void *);
    float    (*height)(void *);
    void     (*resize)(void *, float, float);
} A7c2WidgetOps;

typedef struct {
    void *widget;
    int   active;
    float pos[2];
    float width;
    float height;
    unsigned restored;
    unsigned retired;
    unsigned rejected;
} A7c2HostState;

static const CanvasTargetOffsets g_a7c2_offsets = {
    /* Verified in local firmware exports; keep caps=CANVAS_CAP_FRAME until others are validated. */
    .update_frame_got = LV_UPDATE_FRAME,
    .draw_fb_got      = LV_DRAW_FB,
};

static const CanvasCpOffsets g_a7c2_cp_offsets = {
    .opd_table_va      = A7C2_CP_OPD_TABLE_VA,
    .opd_entry_stride  = A7C2_CP_OPD_ENTRY_STRIDE,
    .lens_info_base_va = A7C2_CP_LENS_INFO_BASE_VA,
    .wb_gain_off       = A7C2_CP_WB_GAIN_OFF,
    .syncrc_geom_va    = A7C2_CP_SYNCRC_GEOM_VA,
    .upm_telem_va      = A7C2_CP_UPM_TELEM_VA,
    .upm_telem_len     = A7C2_CP_UPM_TELEM_LEN,
};

static uintptr_t      g_a7c2_base;
static a7c2_update_fn g_a7c2_orig[PILOT_DISPLAY_COUNT];
static A7c2WidgetOps  g_wops;
static A7c2HostState  g_hosts[PILOT_DISPLAY_COUNT];
static int            g_a7c2_hooked;
static pthread_mutex_t g_a7c2_lock = PTHREAD_MUTEX_INITIALIZER;

static int a7c2_read_ptr(uintptr_t addr, uintptr_t *out)
{
    if (!g_api || !g_api->memory_read)
        return 0;
    return g_api->memory_read(addr, out, sizeof(*out)) == PILOT_STATUS_OK;
}

static int a7c2_locate_cb(struct dl_phdr_info *info, size_t size, void *arg)
{
    (void)size;
    if (!info->dlpi_name)
        return 0;
    const char *name = strrchr(info->dlpi_name, '/');
    if (strcmp(name ? name + 1 : info->dlpi_name, "appFw.so") != 0)
        return 0;

    unsigned found = 0;
    for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) *p = &info->dlpi_phdr[i];
        if (p->p_type != PT_LOAD || !(p->p_flags & PF_R))
            continue;
        /* Pilot extends the executable segment inside the original file gap. */
        if (!p->p_vaddr && !p->p_offset && (p->p_flags & PF_X) &&
            p->p_filesz >= 0x51a6cffu && p->p_filesz <= 0x51a7718u &&
            p->p_memsz >= p->p_filesz && p->p_memsz <= 0x51b7718u)
            found |= 1u;
        if (p->p_vaddr == 0x51b7718u && p->p_memsz == 0x46ea5b8u)
            found |= 2u;
    }
    *(unsigned *)arg = found;
    return 1;
}

static int a7c2_probe(uintptr_t base)
{
    if (!base)
        return 0;

    unsigned mask = 0;
    dl_iterate_phdr(a7c2_locate_cb, &mask);
    if (mask != 3u)
        return 0;

    uintptr_t s0 = 0, s1 = 0, mget = 0, pget = 0, sdraw = 0;
    if (!a7c2_read_ptr(base + lv_bindings[0].slot, &s0) ||
        !a7c2_read_ptr(base + lv_bindings[1].slot, &s1) ||
        !a7c2_read_ptr(base + LV_VIEW_VT + 0x30u, &mget) ||
        !a7c2_read_ptr(base + LV_STRING_VT + 0x140u, &pget) ||
        !a7c2_read_ptr(base + LV_STRING_VT + 0x150u, &sdraw))
        return 0;

    int ok = (s0 == base + lv_bindings[0].update) &&
             (s1 == base + lv_bindings[1].update) &&
             (mget == base + LV_MODEL_GET) &&
             (pget == base + LV_PARAM_GET) &&
             (sdraw == base + LV_STRING_DRAW);
    if (ok)
        g_a7c2_base = base;
    return ok;
}

static int a7c2_resolve_widget_ops(void)
{
    if (g_wops.local_mode)
        return 1;
#define LOAD(field, sym) do {                                         \
        union { void *p; __typeof__(g_wops.field) f; } u;             \
        u.p = dlsym(RTLD_DEFAULT, sym);                               \
        if (!u.p) {                                                   \
            mlogf("CANVAS_A7C2 missing symbol %s", sym);              \
            return 0;                                                 \
        }                                                             \
        g_wops.field = u.f;                                           \
    } while (0)
    LOAD(local_mode, "_ZNK2ux6wgtsys6Widget7getModeEv");
    LOAD(set_mode,   "_ZN2ux6wgtsys6Widget7setModeENS0_10WidgetModeE");
    LOAD(alpha,      "_ZNK2ux6wgtsys6Widget14getFilterAlphaEv");
    LOAD(xy,         "_ZNK2ux6wgtsys6Widget11getLocalPosEv");
    LOAD(move,       "_ZN2ux6wgtsys6Widget11setLocalPosERKNS_4core7Vector2E");
    LOAD(width,      "_ZNK2ux6wgtsys6Widget8getWidthEv");
    LOAD(height,     "_ZNK2ux6wgtsys6Widget9getHeightEv");
    LOAD(resize,     "_ZN2ux6wgtsys6Widget7setSizeEff");
#undef LOAD
    return 1;
}

static int a7c2_find_host_widget(void *presenter, unsigned d, void **out_widget)
{
    const LvBinding *b = &lv_bindings[d];
    uintptr_t base = g_a7c2_base;
    uintptr_t view = 0, model = 0, layout = 0;

    memcpy(&view,   (const u8 *)presenter + b->view,  sizeof(view));
    memcpy(&model,  (const u8 *)presenter + b->model, sizeof(model));
    memcpy(&layout, (const u8 *)presenter + 0x10u,    sizeof(layout));

    if (layout != base + b->layout[0] && layout != base + b->layout[1])
        return 1;

    uintptr_t table_view = 0, view_vt = 0;
    if (!a7c2_read_ptr(base + LV_VIEW_TABLE, &table_view) ||
        !a7c2_read_ptr(base + LV_VIEW_POOL, &view_vt) ||
        view != base + LV_VIEW_POOL ||
        table_view != view ||
        view_vt != base + LV_VIEW_VT ||
        model != view + LV_MODEL)
        return 2;

    unsigned idx = b->host_index;
    uintptr_t entry_addr = base + LV_VIEW_POOL + LV_MODEL + idx * LV_ENTRY_SIZE;
    uintptr_t entry_type = 0, entry_param = 0, w = 0, w_vt = 0;
    if (!a7c2_read_ptr(entry_addr, &entry_type) ||
        !a7c2_read_ptr(entry_addr + 8u, &entry_param) ||
        !a7c2_read_ptr(base + LV_VIEW_POOL + LV_WIDGETS + idx * 8u, &w) ||
        (uint32_t)entry_type != 2u ||
        w < base + 0x5f66c30u || w >= base + LV_VIEW_POOL || (w & 7u) ||
        !a7c2_read_ptr(w, &w_vt) ||
        w_vt != base + LV_STRING_VT ||
        entry_param != w + LV_STRING_PARAM)
        return 3;

    unsigned char visible_flag = *(const unsigned char *)(w + LV_STRING_PARAM + 0x2cu);
    if (visible_flag || g_wops.local_mode((void *)w) != 3u || !g_wops.alpha((void *)w))
        return 4;

    *out_widget = (void *)w;
    return 0;
}

static void a7c2_release_host(unsigned d)
{
    A7c2HostState *h = &g_hosts[d];
    if (!h->active || !h->widget)
        return;

    uintptr_t base = g_a7c2_base;
    unsigned idx = lv_bindings[d].host_index;
    uintptr_t w = (uintptr_t)h->widget;
    uintptr_t cur_w = 0, cur_vt = 0, cur_param = 0;
    h->active = 0;

    if (!a7c2_read_ptr(base + LV_VIEW_POOL + LV_WIDGETS + idx * 8u, &cur_w) ||
        cur_w != w ||
        !a7c2_read_ptr(w, &cur_vt) ||
        cur_vt != base + LV_STRING_VT ||
        !a7c2_read_ptr(base + LV_VIEW_POOL + LV_MODEL + idx * LV_ENTRY_SIZE + 8u, &cur_param) ||
        cur_param != w + LV_STRING_PARAM ||
        *(const unsigned char *)(w + LV_STRING_PARAM + 0x2cu)) {
        ++h->retired;
        return;
    }

    if (g_wops.local_mode(h->widget) == 2u)
        g_wops.set_mode(h->widget, 3u);
    g_wops.move(h->widget, h->pos);
    g_wops.resize(h->widget, h->width, h->height);
    ++h->restored;
}

static void a7c2_enable_host(unsigned d, void *widget)
{
    static const float origin[2] = { 0.0f, 0.0f };
    A7c2HostState *h = &g_hosts[d];
    h->widget = widget;
    memcpy(h->pos, g_wops.xy(widget), sizeof(h->pos));
    h->width = g_wops.width(widget);
    h->height = g_wops.height(widget);
    h->active = 1;
    g_wops.move(widget, origin);
    g_wops.resize(widget, (float)CANVAS_SCREEN_W, (float)CANVAS_SCREEN_H);
    g_wops.set_mode(widget, 2u);
}

static void a7c2_presenter_update(void *presenter, uint32_t flags, unsigned d)
{
    g_a7c2_orig[d](presenter, flags);
    if (pthread_mutex_trylock(&g_a7c2_lock) != 0)
        return;

    a7c2_release_host(d);

    if (!g_sym_ready || !pilot_canvas_is_active_v1()) {
        pthread_mutex_unlock(&g_a7c2_lock);
        return;
    }

    void *widget = NULL;
    if (a7c2_find_host_widget(presenter, d, &widget) == 0 && widget) {
        a7c2_enable_host(d, widget);
        (void)pilot_canvas_attach_v2(widget, (int)d);
    } else {
        ++g_hosts[d].rejected;
    }

    unsigned total = g_hosts[d].restored + g_hosts[d].retired + g_hosts[d].rejected;
    if (total == 1u || (total % 60u) == 0u) {
        mlogf("CANVAS_A7C2_STAT disp=%u restored=%u retired=%u rejected=%u",
              d, g_hosts[d].restored, g_hosts[d].retired, g_hosts[d].rejected);
    }

    pthread_mutex_unlock(&g_a7c2_lock);
}

static void a7c2_lcd_update(void *presenter, uint32_t flags)
{
    a7c2_presenter_update(presenter, flags, 0u);
}

static void a7c2_evf_update(void *presenter, uint32_t flags)
{
    a7c2_presenter_update(presenter, flags, 1u);
}

static int a7c2_install_host_hooks(void)
{
    if (g_a7c2_hooked)
        return 1;
    if (!g_a7c2_base || !g_api || !g_api->memory_patch)
        return 0;
    if (!a7c2_resolve_widget_ops())
        return 0;

#if defined(PILOT_A7C2_CP_PROBE)
    /* One-shot read-only WB (+0x280..+0x400) and GEOM (-0x40..+0x80) probe. */
    if (g_api->cp_mem && g_api->cp_mem->read) {
        u8 wb[0x180];
        if (g_api->cp_mem->read(A7C2_CP_LENS_INFO_BASE_VA + 0x280ull, wb, sizeof(wb)) == PILOT_STATUS_OK) {
            for (u32 off = 0u; off + 4u <= sizeof(wb); off += 4u) {
                u16 r = (u16)wb[off] | ((u16)wb[off + 1u] << 8);
                u16 b = (u16)wb[off + 2u] | ((u16)wb[off + 3u] << 8);
                if (r >= 0x0080u && r <= 0x0C00u && b >= 0x0080u && b <= 0x0C00u)
                    mlogf("A7C2_WB_CAND +0x%x r=%u(0x%x) b=%u(0x%x)", 0x280u + off, r, r, b, b);
            }
        }
        u8 gm[0xC0];
        if (g_api->cp_mem->read(A7C2_CP_SYNCRC_GEOM_VA - 0x40ull, gm, sizeof(gm)) == PILOT_STATUS_OK) {
            for (u32 off = 0u; off + 16u <= sizeof(gm); off += 2u) {
                u16 w = (u16)gm[off] | ((u16)gm[off + 1u] << 8);
                u16 h = (u16)gm[off + 2u] | ((u16)gm[off + 3u] << 8);
                if (w >= 1280u && w <= 7680u && h >= 720u && h <= 5120u && w > h) {
                    u16 ow = (u16)gm[off + 12u] | ((u16)gm[off + 13u] << 8);
                    u16 oh = (u16)gm[off + 14u] | ((u16)gm[off + 15u] << 8);
                    mlogf("A7C2_GEOM_CAND off=%+d %ux%u out=%ux%u",
                          (int)off - 0x40, w, h, ow, oh);
                }
            }
        }
    }
#endif

    for (unsigned d = 0; d < PILOT_DISPLAY_COUNT; ++d)
        g_a7c2_orig[d] = (a7c2_update_fn)(g_a7c2_base + lv_bindings[d].update);

    int ok_lcd = canvas_patch_exact_got(lv_bindings[0].slot, lv_bindings[0].update,
                                        (void *)a7c2_lcd_update);
    int ok_evf = ok_lcd
        ? canvas_patch_exact_got(lv_bindings[1].slot, lv_bindings[1].update,
                                 (void *)a7c2_evf_update)
        : 0;
    if (ok_lcd && !ok_evf) {
        uintptr_t cur = (uintptr_t)a7c2_lcd_update;
        uintptr_t orig = (uintptr_t)g_a7c2_orig[0];
        (void)g_api->memory_patch(g_a7c2_base + lv_bindings[0].slot,
                                  &cur, &orig, sizeof(orig));
    }
    mlogf("CANVAS_A7C2_HOST lcd=%d evf=%d idx=%u/%u",
          ok_lcd, ok_evf, lv_bindings[0].host_index, lv_bindings[1].host_index);
    if (ok_lcd && ok_evf) {
        g_a7c2_hooked = 1;
        return 1;
    }
    return 0;
}

const CanvasTarget g_canvas_target_a7c2_fw201 = {
    .name = "a7c2_fw201",
    /* Frame hook and CP sensors (OPD/lens/UPM verified live via LV8/LV9) enabled.
     * Touch, DISP, shutter, and TextRM stay disabled. */
    .caps = CANVAS_CAP_FRAME | CANVAS_CAP_CP_SENSORS,
    .off = &g_a7c2_offsets,
    .cp  = &g_a7c2_cp_offsets,
    .probe = a7c2_probe,
    .install_host_hooks = a7c2_install_host_hooks,
};
