#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE

#include "sigma_ui.h"
#include "pilot_canvas.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifndef RTLD_DEFAULT
#define RTLD_DEFAULT ((void *)0)
#endif

typedef void (*LvUpdateFn)(void *presenter, uint32_t flag);
typedef void (*UpdateFrameFn)(void *ws);
typedef void (*WidgetSetAlphaFn)(void *widget, uint8_t alpha);
typedef uint8_t (*WidgetGetAlphaFn)(const void *widget);
typedef void (*WidgetSetModeFn)(void *widget, int mode);
typedef int (*WidgetGetModeFn)(const void *widget);
typedef void (*MpSyncFn)(void *widget);
typedef void *(*WgtSysGetInstFn)(void);
typedef void (*WgtSysNotifyDrawFn)(void *sys);

static LvUpdateFn         g_next_lv_update;
static UpdateFrameFn      g_next_update_frame;
static WidgetSetAlphaFn   g_set_alpha;
static WidgetGetAlphaFn   g_get_alpha;
static WidgetSetModeFn    g_set_mode;
static WidgetGetModeFn    g_get_mode;
static MpSyncFn           g_mp_sync;
static WgtSysGetInstFn    g_wgt_sys_inst;
static WgtSysNotifyDrawFn g_wgt_notify_draw;

static const PilotApi    *g_lv_api;
static uintptr_t          g_appfw_base;
static int                g_installed;
static int                g_want_hide;
static int                g_applied_hide;
static void              *g_lv_presenter;

static void              *g_saved_widgets[SIGMA_LV_MAX_WIDGETS];
static uint8_t            g_saved_alpha[SIGMA_LV_MAX_WIDGETS];
static int                g_saved_mode[SIGMA_LV_MAX_WIDGETS];
static uint8_t            g_saved_is_mp[SIGMA_LV_MAX_WIDGETS];
static uint8_t            g_saved_valid[SIGMA_LV_MAX_WIDGETS];
static uint64_t           g_saved_count;

#ifdef PILOT_MODEL_A7C2
/*
 * A7C II movie-mode LCD host fallback.
 *
 * MenuUI's slot43-host adapter only borrows view.widgets[43]. In movie mode Sony
 * clears widgets[43] to NULL, so MenuUI releases the host and never calls
 * pilot_canvas_attach_v2() for the LCD. SigmaUI then draws into RAM while no LCD
 * widget carries the canvas sprites. When slot 43 is unavailable and our menu is
 * open, borrow another dormant view_string widget from the LCD view pool, keep it
 * at mode=2 with full-screen geometry on every LCD presenter update, and restore
 * it as soon as the menu closes or slot 43 becomes available again.
 */
#define SIGMA_FB_VIEW_POOL_OFF       0x06D66C30ull
#define SIGMA_FB_VIEW_TABLE_OFF      0x0758B5F8ull
#define SIGMA_FB_WIDGET_MIN_OFF      0x05F66C30ull
#define SIGMA_FB_VS_VT_OFF           0x058EA050ull
#define SIGMA_FB_VS_PARAM_OFF        0x1D8u
#define SIGMA_FB_PARAM_FLAG_OFF      0x2Cu
#define SIGMA_FB_PARAM_RID_OFF       0x30u
#define SIGMA_FB_MODEL_OFF           0x10u
#define SIGMA_FB_ENTRY_SIZE          0x10u
#define SIGMA_FB_MODEL_TYPE_TEXT     2u

typedef const float *(*WidgetGetPosFn)(void *widget);
typedef void (*WidgetSetPosFn)(void *widget, const float *pos);
typedef float (*WidgetGetDimFn)(void *widget);
typedef void (*WidgetSetSizeFn)(void *widget, float w, float h);
typedef PilotStatus (*CanvasAttachV2Fn)(void *widget, int is_evf);
typedef void (*CanvasTrackWidgetFn)(void *widget, int is_evf);

static WidgetGetPosFn     g_fb_get_pos;
static WidgetSetPosFn     g_fb_set_pos;
static WidgetGetDimFn     g_fb_get_w;
static WidgetGetDimFn     g_fb_get_h;
static WidgetSetSizeFn    g_fb_set_size;
static CanvasAttachV2Fn   g_fb_attach;
static CanvasTrackWidgetFn g_fb_track;
static int                g_fb_gfx_ready;

static void              *g_fb_widget;
static uint64_t           g_fb_idx = UINT64_MAX;
static int                g_fb_active;
static int                g_fb_skip_idx = -1;
static float              g_fb_pos[2];
static float              g_fb_w;
static float              g_fb_h;
static uint8_t            g_fb_alpha;
#endif

static void lv_logf(const char *msg)
{
    if (g_lv_api && g_lv_api->mlog && g_lv_api->mlog->print)
        (void)g_lv_api->mlog->print(g_lv_api->mlog, msg);
}

static uintptr_t find_appfw_base(void)
{
    FILE *fp = fopen("/proc/self/maps", "r");
    if (!fp)
        return 0;
    char line[512];
    uintptr_t base = 0;
    while (fgets(line, sizeof(line), fp)) {
        unsigned long long lo = 0, hi = 0, off = 0;
        char perms[8] = {0};
        if (sscanf(line, "%llx-%llx %7s %llx", &lo, &hi, perms, &off) == 4) {
            if (off == 0 && perms[2] == 'x' && strstr(line, SIGMA_APPFW_MODULE)) {
                base = (uintptr_t)lo;
                break;
            }
        }
    }
    fclose(fp);
    return base;
}

static int is_mp_widget(const void *w)
{
    if (!w || !g_appfw_base)
        return 0;
    uintptr_t vt_addr = *(const uintptr_t *)w;
    if (vt_addr < g_appfw_base + APPFW_MP_VT_LO_OFF ||
        vt_addr >= g_appfw_base + APPFW_MP_VT_HI_OFF) {
        return 0;
    }
    const uintptr_t *vt = (const uintptr_t *)vt_addr;
    return vt[APPFW_MP_VT_SLOT_SYNC] == (g_appfw_base + APPFW_MP_SLOT_SYNC_FN_OFF);
}

#ifndef APPFW_VIEW_WIDGET_STRIDE
#define APPFW_VIEW_WIDGET_STRIDE sizeof(void *)
#endif

static uint64_t lv_widget_count(const uint8_t *view)
{
#ifdef APPFW_LV_LCD_WIDGET_COUNT
    (void)view;
    return (uint64_t)APPFW_LV_LCD_WIDGET_COUNT;
#else
    return *(const uint64_t *)(view + APPFW_VIEW_WIDGET_COUNT_OFF);
#endif
}

static void *lv_widget_at(uint8_t *view, uint64_t idx)
{
    void *w = NULL;
    memcpy(&w, view + APPFW_VIEW_WIDGETS_OFF + idx * APPFW_VIEW_WIDGET_STRIDE, sizeof(w));
    return w;
}

#ifdef PILOT_MODEL_A7C2
static int fb_resolve_gfx(void)
{
    if (g_fb_gfx_ready)
        return 1;
    union { void *obj; WidgetGetPosFn f; } u_xy;
    union { void *obj; WidgetSetPosFn f; } u_move;
    union { void *obj; WidgetGetDimFn f; } u_w;
    union { void *obj; WidgetGetDimFn f; } u_h;
    union { void *obj; WidgetSetSizeFn f; } u_sz;
    union { void *obj; CanvasAttachV2Fn f; } u_att;
    union { void *obj; CanvasTrackWidgetFn f; } u_trk;

    u_xy.obj  = dlsym(RTLD_DEFAULT, "_ZNK2ux6wgtsys6Widget11getLocalPosEv");
    u_move.obj = dlsym(RTLD_DEFAULT, "_ZN2ux6wgtsys6Widget11setLocalPosERKNS_4core7Vector2E");
    u_w.obj   = dlsym(RTLD_DEFAULT, "_ZNK2ux6wgtsys6Widget8getWidthEv");
    u_h.obj   = dlsym(RTLD_DEFAULT, "_ZNK2ux6wgtsys6Widget9getHeightEv");
    u_sz.obj  = dlsym(RTLD_DEFAULT, "_ZN2ux6wgtsys6Widget7setSizeEff");
    u_att.obj = dlsym(RTLD_DEFAULT, "pilot_canvas_attach_v2");
    u_trk.obj = dlsym(RTLD_DEFAULT, "pilot_canvas_track_widget_v1");

    g_fb_get_pos  = u_xy.f;
    g_fb_set_pos  = u_move.f;
    g_fb_get_w    = u_w.f;
    g_fb_get_h    = u_h.f;
    g_fb_set_size = u_sz.f;
    g_fb_attach   = u_att.f;
    g_fb_track    = u_trk.f;

    if (!g_fb_get_pos || !g_fb_set_pos || !g_fb_get_w || !g_fb_get_h ||
        !g_fb_set_size || !g_fb_attach || !g_get_mode || !g_set_mode)
        return 0;
    g_fb_gfx_ready = 1;
    return 1;
}

static uint8_t *fb_lcd_view(void *presenter)
{
    if (!presenter || !g_appfw_base)
        return NULL;
    uint8_t *view = *(uint8_t **)((uint8_t *)presenter + APPFW_PRESENTER_VIEW_OFF);
    if (view != (uint8_t *)(g_appfw_base + SIGMA_FB_VIEW_POOL_OFF))
        return NULL;
    if (*(uint8_t **)(g_appfw_base + SIGMA_FB_VIEW_TABLE_OFF) != view)
        return NULL;
    return view;
}

/* Strict dormant view_string check. For slot 43 pass idx == APPFW_LV_LCD_TEXT_IDX. */
static int fb_widget_ok(uint8_t *view, uint64_t count, uint64_t idx, int allow_mode2)
{
    if (!view || idx >= count || idx >= SIGMA_LV_MAX_WIDGETS || !g_appfw_base || !g_get_alpha)
        return 0;
    uintptr_t w = (uintptr_t)lv_widget_at(view, idx);
    if (!w || (w & 7u) != 0u ||
        w < g_appfw_base + SIGMA_FB_WIDGET_MIN_OFF ||
        w >= g_appfw_base + SIGMA_FB_VIEW_POOL_OFF)
        return 0;
    const uint8_t *entry = view + SIGMA_FB_MODEL_OFF + idx * SIGMA_FB_ENTRY_SIZE;
    uint64_t mtype = 0;
    uintptr_t mparam = 0;
    memcpy(&mtype, entry, sizeof(mtype));
    memcpy(&mparam, entry + 8u, sizeof(mparam));
    if ((uint32_t)mtype != SIGMA_FB_MODEL_TYPE_TEXT ||
        mparam != w + SIGMA_FB_VS_PARAM_OFF)
        return 0;
    if (*(const uintptr_t *)w != g_appfw_base + SIGMA_FB_VS_VT_OFF)
        return 0;
    const uint8_t *param = (const uint8_t *)(w + SIGMA_FB_VS_PARAM_OFF);
    if (param[SIGMA_FB_PARAM_FLAG_OFF] != 0u)
        return 0;
    uint8_t cur_alpha = g_get_alpha((const void *)w);
    if (cur_alpha == 0u) {
        /* Our HUD hide may have zeroed this slot's alpha while it was not the
         * active fallback; accept it if we saved a non-zero alpha for it. */
        if (!(g_applied_hide && g_saved_valid[idx] &&
              g_saved_widgets[idx] == (void *)w && g_saved_alpha[idx] != 0u))
            return 0;
    }
    int mode = g_get_mode((const void *)w);
    if (mode != SIGMA_WIDGET_MODE_HIDE && !(allow_mode2 && mode == 2))
        return 0;
    return 1;
}

static void fb_release(void)
{
    if (!g_fb_active)
        return;
    void *w = g_fb_widget;
    uint64_t idx = g_fb_idx;
    g_fb_active = 0;
    g_fb_widget = NULL;
    g_fb_idx = UINT64_MAX;
    __atomic_store_n(&g_fb_skip_idx, -1, __ATOMIC_RELAXED);

    /* Only restore when the widget is still ours and not claimed by native UI. */
    if (w && g_get_mode(w) == 2 &&
        ((const uint8_t *)w + SIGMA_FB_VS_PARAM_OFF)[SIGMA_FB_PARAM_FLAG_OFF] == 0u) {
        g_set_mode(w, SIGMA_WIDGET_MODE_HIDE);
        if (g_fb_get_pos && g_fb_set_pos) {
            const float origin[2] = {0.0f, 0.0f};
            const float *cur = g_fb_get_pos(w);
            if (cur && memcmp(cur, origin, sizeof(origin)) == 0)
                g_fb_set_pos(w, g_fb_pos);
        }
        if (g_fb_get_w && g_fb_get_h && g_fb_set_size) {
            if (g_fb_get_w(w) == 640.0f && g_fb_get_h(w) == 480.0f)
                g_fb_set_size(w, g_fb_w, g_fb_h);
        }
        if (g_set_alpha && g_fb_alpha && g_get_alpha(w) == 0u)
            g_set_alpha(w, g_fb_alpha);
        if (g_wgt_sys_inst && g_wgt_notify_draw) {
            void *sys = g_wgt_sys_inst();
            if (sys)
                g_wgt_notify_draw(sys);
        }
    }
    char buf[128];
    snprintf(buf, sizeof(buf), "SIGMA_FB_HOST release idx=%llu w=%p",
             (unsigned long long)idx, w);
    lv_logf(buf);
}

/* Returns the borrowed LCD slot index to skip during HUD hiding, or -1. */
static int fb_maintain(void *presenter, int want)
{
    uint8_t *view = fb_lcd_view(presenter);
    if (!view) {
        if (!want)
            fb_release();
        return -1;
    }
    uint64_t count = lv_widget_count(view);
    if (!want) {
        fb_release();
        return -1;
    }
    if (fb_widget_ok(view, count, APPFW_LV_LCD_TEXT_IDX, 1)) {
        /* MenuUI owns a healthy slot 43; never run a second LCD host. */
        fb_release();
        return -1;
    }
    if (!fb_resolve_gfx())
        return -1;

    if (g_fb_active &&
        (!g_fb_widget || !fb_widget_ok(view, count, g_fb_idx, 1) ||
         lv_widget_at(view, g_fb_idx) != g_fb_widget)) {
        fb_release();
    }

    if (!g_fb_active) {
        uint64_t pick = UINT64_MAX;
        /* Pass 1: unbound slot (rid == 0xffffffff, e.g. slot 127). Pass 2: any dormant slot. */
        for (int pass = 0; pass < 2 && pick == UINT64_MAX; ++pass) {
            for (uint64_t i = 0u; i < count; ++i) {
                if (i == APPFW_LV_LCD_TEXT_IDX)
                    continue;
                if (!fb_widget_ok(view, count, i, 0))
                    continue;
                uint32_t rid = 0;
                const uint8_t *param = (const uint8_t *)lv_widget_at(view, i) + SIGMA_FB_VS_PARAM_OFF;
                memcpy(&rid, param + SIGMA_FB_PARAM_RID_OFF, sizeof(rid));
                if (pass == 0 && rid != 0xFFFFFFFFu)
                    continue;
                pick = i;
                break;
            }
        }
        if (pick == UINT64_MAX)
            return -1;

        void *w = lv_widget_at(view, pick);
        memcpy(g_fb_pos, g_fb_get_pos(w), sizeof(g_fb_pos));
        g_fb_w     = g_fb_get_w(w);
        g_fb_h     = g_fb_get_h(w);
        g_fb_alpha = g_get_alpha(w);
        if (!g_fb_alpha && g_applied_hide && g_saved_valid[pick] &&
            g_saved_widgets[pick] == w)
            g_fb_alpha = g_saved_alpha[pick];
        if (!g_fb_alpha)
            g_fb_alpha = 255u;
        g_fb_widget = w;
        g_fb_idx    = pick;
        g_fb_active = 1;
        if (g_fb_track)
            g_fb_track(w, 0);

        uint32_t rid = 0;
        memcpy(&rid, (const uint8_t *)w + SIGMA_FB_VS_PARAM_OFF + SIGMA_FB_PARAM_RID_OFF, sizeof(rid));
        char buf[128];
        snprintf(buf, sizeof(buf), "SIGMA_FB_HOST borrow idx=%llu w=%p rid=%08x",
                 (unsigned long long)pick, w, rid);
        lv_logf(buf);
    }

    void *w = g_fb_widget;
    const float origin[2] = {0.0f, 0.0f};
    const float *cur_pos = g_fb_get_pos(w);
    if (cur_pos && memcmp(cur_pos, origin, sizeof(origin)) != 0)
        g_fb_set_pos(w, origin);
    if (g_fb_get_w(w) != 640.0f || g_fb_get_h(w) != 480.0f)
        g_fb_set_size(w, 640.0f, 480.0f);
    if (g_get_mode(w) != 2)
        g_set_mode(w, 2);
    if (g_set_alpha && g_fb_alpha && g_get_alpha(w) != g_fb_alpha)
        g_set_alpha(w, g_fb_alpha);
    (void)g_fb_attach(w, 0);
    if (g_wgt_sys_inst && g_wgt_notify_draw) {
        void *sys = g_wgt_sys_inst();
        if (sys)
            g_wgt_notify_draw(sys);
    }
    return (int)g_fb_idx;
}
#endif

static void enforce_mp_hidden_ui(void *presenter)
{
    if (!presenter || !g_set_mode || !g_mp_sync)
        return;

    uint8_t *view = *(uint8_t **)((uint8_t *)presenter + APPFW_PRESENTER_VIEW_OFF);
    if (!view)
        return;
    uint64_t count = lv_widget_count(view);
    if (count == 0u || count > SIGMA_LV_MAX_WIDGETS)
        return;

    uint64_t limit = g_saved_count < count ? g_saved_count : count;
    for (uint64_t i = 0u; i < limit; ++i) {
        if (!g_saved_valid[i] || !g_saved_is_mp[i])
            continue;
        void *w = lv_widget_at(view, i);
        if (!w || w != g_saved_widgets[i])
            continue;
        int cur_mode = g_get_mode ? g_get_mode(w) : -1;
        uint16_t cached_vis = *(const uint16_t *)((const uint8_t *)w + APPFW_MP_CACHED_VIS_OFF);
        if (cur_mode != SIGMA_WIDGET_MODE_HIDE) {
            g_set_mode(w, SIGMA_WIDGET_MODE_HIDE);
            g_mp_sync(w);
        } else if (cached_vis != 0u) {
            g_mp_sync(w);
        }
    }
}

static void apply_lv_visibility_ui(void *presenter, int want_hide)
{
    if (!presenter || !g_set_alpha)
        return;

    uint8_t *view = *(uint8_t **)((uint8_t *)presenter + APPFW_PRESENTER_VIEW_OFF);
    if (!view)
        return;
    uint64_t count = lv_widget_count(view);
    if (count == 0u || count > SIGMA_LV_MAX_WIDGETS)
        return;

    int was_applied = g_applied_hide;

#ifdef PILOT_MODEL_A7C2
    int fb_skip = __atomic_load_n(&g_fb_skip_idx, __ATOMIC_RELAXED);
#else
    int fb_skip = -1;
#endif

    if (want_hide) {
        unsigned mp_count = 0u;
        g_saved_count = count;
        for (uint64_t i = 0u; i < count; ++i) {
            if (i == APPFW_LV_LCD_TEXT_IDX || (fb_skip >= 0 && i == (uint64_t)fb_skip)) {
                g_saved_valid[i] = 0u;
                continue;
            }
            void *w = lv_widget_at(view, i);
            if (!w)
                continue;
            int mp = is_mp_widget(w);
            if (!g_saved_valid[i] || g_saved_widgets[i] != w) {
                g_saved_widgets[i] = w;
                g_saved_alpha[i]   = g_get_alpha ? g_get_alpha(w) : 255u;
                g_saved_mode[i]    = g_get_mode ? g_get_mode(w) : 0;
                g_saved_is_mp[i]   = mp ? 1u : 0u;
                g_saved_valid[i]   = 1u;
            }
            if (g_saved_is_mp[i] && g_set_mode && g_mp_sync) {
                ++mp_count;
                if (!g_get_mode || g_get_mode(w) != SIGMA_WIDGET_MODE_HIDE) {
                    g_set_mode(w, SIGMA_WIDGET_MODE_HIDE);
                    g_mp_sync(w);
                } else if (*(const uint16_t *)((const uint8_t *)w + APPFW_MP_CACHED_VIS_OFF) != 0u) {
                    g_mp_sync(w);
                }
            } else {
                g_set_alpha(w, 0u);
            }
        }
        g_applied_hide = 1;
        if (was_applied != g_applied_hide) {
            char buf[96];
            snprintf(buf, sizeof(buf), "SIGMA_LV_HIDE_APPLY hide=1 count=%llu mp=%u",
                     (unsigned long long)count, mp_count);
            lv_logf(buf);
        }
    } else if (g_applied_hide) {
        unsigned mp_count = 0u;
        for (uint64_t i = 0u; i < count; ++i) {
            void *w = lv_widget_at(view, i);
            if (i != APPFW_LV_LCD_TEXT_IDX &&
                !(fb_skip >= 0 && i == (uint64_t)fb_skip) &&
                g_saved_valid[i] && g_saved_widgets[i] == w && w) {
                if (g_saved_is_mp[i] && g_set_mode && g_mp_sync) {
                    ++mp_count;
                    g_set_mode(w, g_saved_mode[i]);
                    g_mp_sync(w);
                } else {
                    g_set_alpha(w, g_saved_alpha[i]);
                }
            }
            g_saved_valid[i]   = 0u;
            g_saved_is_mp[i]   = 0u;
            g_saved_widgets[i] = NULL;
        }
        g_saved_count = 0u;
        g_applied_hide = 0;
        if (was_applied != g_applied_hide) {
            char buf[96];
            snprintf(buf, sizeof(buf), "SIGMA_LV_HIDE_APPLY hide=0 count=%llu mp=%u",
                     (unsigned long long)count, mp_count);
            lv_logf(buf);
        }
    }
}

static void sigma_lv_update_hook(void *presenter, uint32_t flag)
{
    __atomic_store_n(&g_lv_presenter, presenter, __ATOMIC_RELEASE);
    if (g_next_lv_update)
        g_next_lv_update(presenter, flag);

    int want = __atomic_load_n(&g_want_hide, __ATOMIC_ACQUIRE);
#ifdef PILOT_MODEL_A7C2
    int fb_skip = fb_maintain(presenter, want);
    __atomic_store_n(&g_fb_skip_idx, fb_skip, __ATOMIC_RELEASE);
#endif
    if (want || g_applied_hide)
        apply_lv_visibility_ui(presenter, want);
}

static void sigma_update_frame_hook(void *ws)
{
    void *presenter = __atomic_load_n(&g_lv_presenter, __ATOMIC_ACQUIRE);
    int want = __atomic_load_n(&g_want_hide, __ATOMIC_ACQUIRE);
    if (presenter) {
        if (want != g_applied_hide)
            apply_lv_visibility_ui(presenter, want);
        else if (want && g_applied_hide)
            enforce_mp_hidden_ui(presenter);
    }

    if (g_next_update_frame)
        g_next_update_frame(ws);
}

int sigma_lv_hide_install(const PilotApi *api)
{
    if (__atomic_load_n(&g_installed, __ATOMIC_ACQUIRE))
        return 1;
    if (!api || !api->memory_read || !api->memory_patch)
        return 0;

    uintptr_t base = find_appfw_base();
    if (!base)
        return 0;

    union { void *p; WidgetSetAlphaFn f; } u_sa;
    union { void *p; WidgetGetAlphaFn f; } u_ga;
    union { void *p; WidgetSetModeFn f; } u_sm;
    union { void *p; WidgetGetModeFn f; } u_gm;
    union { void *p; WgtSysGetInstFn f; } u_wi;
    union { void *p; WgtSysNotifyDrawFn f; } u_nd;

    u_sa.p = dlsym(RTLD_DEFAULT, SIGMA_SYM_SET_ALPHA);
    u_ga.p = dlsym(RTLD_DEFAULT, SIGMA_SYM_GET_ALPHA);
    u_sm.p = dlsym(RTLD_DEFAULT, SIGMA_SYM_SET_MODE);
    u_gm.p = dlsym(RTLD_DEFAULT, SIGMA_SYM_GET_MODE);
    u_wi.p = dlsym(RTLD_DEFAULT, SIGMA_SYM_WIDGET_SYSTEM);
    u_nd.p = dlsym(RTLD_DEFAULT, SIGMA_SYM_NOTIFY_DRAW);

    g_set_alpha       = u_sa.f;
    g_get_alpha       = u_ga.f;
    g_set_mode        = u_sm.f;
    g_get_mode        = u_gm.f;
    g_wgt_sys_inst    = u_wi.f;
    g_wgt_notify_draw = u_nd.f;

    if (!g_set_alpha)
        return 0;

    g_lv_api     = api;
    g_appfw_base = base;
    g_mp_sync    = (MpSyncFn)(base + APPFW_MP_SYNC_FN_OFF);

    uintptr_t slot = base + APPFW_LV_LCD_VTABLE_UPDATE_OFF;
    uintptr_t cur = 0u;
    if (api->memory_read(slot, &cur, sizeof(cur)) != PILOT_STATUS_OK || !cur)
        return 0;
    if (cur != (uintptr_t)sigma_lv_update_hook) {
        g_next_lv_update = (LvUpdateFn)cur;
        uintptr_t repl = (uintptr_t)sigma_lv_update_hook;
        if (api->memory_patch(slot, &cur, &repl, sizeof(repl)) != PILOT_STATUS_OK) {
            g_next_lv_update = NULL;
            return 0;
        }
    }

    uintptr_t ugot = base + APPFW_GOT_UPDATE_FRAME;
    uintptr_t ucur = 0u;
    if (api->memory_read(ugot, &ucur, sizeof(ucur)) == PILOT_STATUS_OK && ucur &&
        ucur != (uintptr_t)sigma_update_frame_hook) {
        g_next_update_frame = (UpdateFrameFn)ucur;
        uintptr_t urepl = (uintptr_t)sigma_update_frame_hook;
        if (api->memory_patch(ugot, &ucur, &urepl, sizeof(urepl)) != PILOT_STATUS_OK)
            g_next_update_frame = NULL;
    }

    __atomic_store_n(&g_installed, 1, __ATOMIC_RELEASE);
    return 1;
}

static void lv_visibility_ui_task(void *user)
{
    (void)user;
    void *presenter = __atomic_load_n(&g_lv_presenter, __ATOMIC_ACQUIRE);
    int want = __atomic_load_n(&g_want_hide, __ATOMIC_ACQUIRE);
    if (presenter) {
#ifdef PILOT_MODEL_A7C2
        if (!want)
            fb_release();
#endif
        apply_lv_visibility_ui(presenter, want);
    }
}

int sigma_lv_hide_is_installed(void)
{
    return __atomic_load_n(&g_installed, __ATOMIC_ACQUIRE);
}

void sigma_lv_set_hidden_deferred(int hidden)
{
    int h = hidden ? 1 : 0;
    __atomic_store_n(&g_want_hide, h, __ATOMIC_RELEASE);
    if (pilot_canvas_set_text_suppressed(h) != PILOT_STATUS_OK &&
        g_wgt_sys_inst && g_wgt_notify_draw) {
        void *sys = g_wgt_sys_inst();
        if (sys)
            g_wgt_notify_draw(sys);
    }
}

void sigma_lv_sync_ui(void)
{
    void *presenter = __atomic_load_n(&g_lv_presenter, __ATOMIC_ACQUIRE);
    int want = __atomic_load_n(&g_want_hide, __ATOMIC_ACQUIRE);
    if (presenter && want != g_applied_hide)
        apply_lv_visibility_ui(presenter, want);
}

void sigma_lv_set_hidden(int hidden)
{
    int h = hidden ? 1 : 0;
    __atomic_store_n(&g_want_hide, h, __ATOMIC_RELEASE);
    PilotStatus sup_st = pilot_canvas_set_text_suppressed(h);
    if (__atomic_load_n(&g_lv_presenter, __ATOMIC_ACQUIRE))
        (void)pilot_canvas_run_on_ui(lv_visibility_ui_task, NULL);
    else if (sup_st != PILOT_STATUS_OK && g_wgt_sys_inst && g_wgt_notify_draw) {
        void *sys = g_wgt_sys_inst();
        if (sys)
            g_wgt_notify_draw(sys);
    }
}
