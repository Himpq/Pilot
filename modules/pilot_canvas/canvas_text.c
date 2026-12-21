/* Independent native MultiLineTextSprite slots attached to the Canvas host
 * widget via Widget::initNode, plus UI-thread frame flush hook. */

#include "pilot_canvas_internal.h"
#include "canvas_scope_trace.h"
#include "canvas_target.h"

#define PILOT_CANVAS_MAX_TEXTS      8u
#define PILOT_TEXT_FONT_RID         0x0207A018u
#define PILOT_TEXT_CJK_FONT_RID     0x0207A02Bu
#define PILOT_TEXT_DEFAULT_FONT_RID 0x0207A000u

struct canvas_text_slot {
    int used;
    int active;
    int dirty[PILOT_DISPLAY_COUNT];
    char tag[32];
    char text[160];
    int x, y, w, h;
    u64 deadline_ms;
    void *mls[PILOT_DISPLAY_COUNT];
    void *bound_widget[PILOT_DISPLAY_COUNT];
};

static struct canvas_text_slot g_texts[PILOT_CANVAS_MAX_TEXTS];
static pthread_mutex_t g_text_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_text_any_dirty;
static int g_text_suppressed;

typedef void (*fn_void_self)(void *self);
static fn_void_self g_orig_update_frame;
static fn_void_self g_orig_draw_fb;
static int g_frame_hooked;

#define UI_TASK_CAP 16u
typedef struct {
    int in_use;
    int pending;
    int done;
    int cancelled;
    PilotCanvasUiFn fn;
    void *user;
    pthread_cond_t cond;
} UiTaskSlot;

static pthread_mutex_t g_ui_task_lock = PTHREAD_MUTEX_INITIALIZER;
static UiTaskSlot g_ui_tasks[UI_TASK_CAP];
static int g_ui_tasks_inited;
static pthread_t g_ui_thread;
static int g_ui_thread_known;

static void drain_ui_tasks_locked_init(void)
{
    if (g_ui_tasks_inited)
        return;
    for (u32 i = 0; i < UI_TASK_CAP; ++i)
        pthread_cond_init(&g_ui_tasks[i].cond, NULL);
    g_ui_tasks_inited = 1;
}

static void drain_ui_tasks_ui(void)
{
    pthread_mutex_lock(&g_ui_task_lock);
    g_ui_thread = pthread_self();
    g_ui_thread_known = 1;
    drain_ui_tasks_locked_init();
    for (u32 i = 0; i < UI_TASK_CAP; ++i) {
        UiTaskSlot *t = &g_ui_tasks[i];
        if (!t->in_use || !t->pending)
            continue;
        t->pending = 0;
        if (t->cancelled) {
            t->in_use = 0;
            continue;
        }
        PilotCanvasUiFn fn = t->fn;
        void *user = t->user;
        pthread_mutex_unlock(&g_ui_task_lock);
        fn(user);
        pthread_mutex_lock(&g_ui_task_lock);
        t->done = 1;
        if (t->cancelled)
            t->in_use = 0;
        else
            pthread_cond_broadcast(&t->cond);
    }
    pthread_mutex_unlock(&g_ui_task_lock);
}

__attribute__((visibility("default")))
PilotStatus pilot_canvas_run_on_ui_v1(PilotCanvasUiFn fn, void *user)
{
    if (!fn)
        return PILOT_STATUS_INVALID_ARGUMENT;
    if (!g_frame_hooked)
        return PILOT_STATUS_NOT_FOUND;

    pthread_mutex_lock(&g_ui_task_lock);
    if (g_ui_thread_known && pthread_equal(pthread_self(), g_ui_thread)) {
        pthread_mutex_unlock(&g_ui_task_lock);
        fn(user);
        return PILOT_STATUS_OK;
    }
    drain_ui_tasks_locked_init();
    int slot = -1;
    for (u32 i = 0; i < UI_TASK_CAP; ++i) {
        if (!g_ui_tasks[i].in_use) {
            slot = (int)i;
            break;
        }
    }
    if (slot < 0) {
        pthread_mutex_unlock(&g_ui_task_lock);
        return PILOT_STATUS_SYSTEM;
    }
    UiTaskSlot *t = &g_ui_tasks[slot];
    t->in_use = 1;
    t->pending = 1;
    t->done = 0;
    t->cancelled = 0;
    t->fn = fn;
    t->user = user;
    pthread_mutex_unlock(&g_ui_task_lock);

    canvas_notify_draw_async();

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += 250000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }

    pthread_mutex_lock(&g_ui_task_lock);
    while (!t->done) {
        if (pthread_cond_timedwait(&t->cond, &g_ui_task_lock, &ts) != 0)
            break;
    }
    int ok = t->done;
    if (ok) {
        t->in_use = 0;
    } else {
        t->cancelled = 1;
        if (!t->pending)
            t->in_use = 0;
    }
    pthread_mutex_unlock(&g_ui_task_lock);
    return ok ? PILOT_STATUS_OK : PILOT_STATUS_SYSTEM;
}

static void canvas_flush_dirty_texts_ui(void)
{
    static __thread int s_in_flush;
    if (!g_text_any_dirty || s_in_flush)
        return;
    s_in_flush = 1;
    g_text_any_dirty = 0;

    void *widgets[PILOT_DISPLAY_COUNT] = { NULL, NULL };
    if (canvas_panel_get_attached_widgets(widgets) > 0) {
        for (u32 d = 0; d < PILOT_DISPLAY_COUNT; ++d) {
            if (widgets[d])
                canvas_sync_texts(widgets[d], d);
        }
    }
    s_in_flush = 0;
}

static void flush_panels_timed(void)
{
    const uint64_t start_us = canvas_scope_trace_begin();
    const uint64_t cpu_us = start_us ? canvas_scope_trace_thread_us() : 0;
    canvas_flush_dirty_panels_ui();
    canvas_scope_trace_end("flush_panels", start_us, cpu_us, 0);
}

static void flush_texts_timed(void)
{
    const uint64_t start_us = canvas_scope_trace_begin();
    const uint64_t cpu_us = start_us ? canvas_scope_trace_thread_us() : 0;
    canvas_flush_dirty_texts_ui();
    canvas_scope_trace_end("flush_texts", start_us, cpu_us, 0);
}

static void native_frame_timed(const char *stage, fn_void_self fn, void *self)
{
    if (!fn)
        return;
    const uint64_t start_us = canvas_scope_trace_begin();
    const uint64_t cpu_us = start_us ? canvas_scope_trace_thread_us() : 0;
    fn(self);
    canvas_scope_trace_end(stage, start_us, cpu_us, 0);
}

static void pilot_update_frame_hook(void *ws)
{
    drain_ui_tasks_ui();
    /* Flush dirty panels BEFORE WidgetSystem::updateFrame() so Sony's UI engine
     * sees the mutated Sprite and schedules GraphicsEngine::drawFramebuffer()
     * immediately on this VSYNC instead of waiting for a native widget redraw. */
    flush_panels_timed();
    native_frame_timed("native_update_frame", g_orig_update_frame, ws);
    flush_texts_timed();
}

static void pilot_draw_fb_hook(void *ge)
{
    drain_ui_tasks_ui();
    flush_panels_timed();
    flush_texts_timed();
    native_frame_timed("native_draw_framebuffer", g_orig_draw_fb, ge);
}

int canvas_install_frame_hook(void)
{
    if (g_frame_hooked)
        return 1;
    const CanvasTarget *t = canvas_target_get();
    if (!(t->caps & CANVAS_CAP_FRAME) || !t->off ||
        !t->off->update_frame_got || !t->off->draw_fb_got)
        return 0;
    if (!canvas_appfw_base())
        return 0;

    union { void *p; fn_void_self f; } u_upd, u_draw;
    u_upd.p  = dlsym(RTLD_DEFAULT, "_ZN2ux6wgtsys12WidgetSystem11updateFrameEv");
    u_draw.p = dlsym(RTLD_DEFAULT, "_ZN2ux6gfxeng14GraphicsEngine15drawFramebufferEv");
    g_orig_update_frame = u_upd.f;
    g_orig_draw_fb      = u_draw.f;

    int ok_upd  = u_upd.p  ? canvas_patch_appfw_got(t->off->update_frame_got, (void *)pilot_update_frame_hook) : 0;
    int ok_draw = u_draw.p ? canvas_patch_appfw_got(t->off->draw_fb_got, (void *)pilot_draw_fb_hook) : 0;
    mlogf("CANVAS_FRAME_GOT upd=%d draw=%d", ok_upd, ok_draw);
    if (ok_upd || ok_draw) {
        g_frame_hooked = 1;
        return 1;
    }
    return 0;
}

void canvas_mark_all_texts_dirty(void)
{
    pthread_mutex_lock(&g_text_lock);
    for (u32 i = 0; i < PILOT_CANVAS_MAX_TEXTS; ++i) {
        if (!g_texts[i].used)
            continue;
        for (u32 d = 0; d < PILOT_DISPLAY_COUNT; ++d)
            g_texts[i].dirty[d] = 1;
    }
    g_text_any_dirty = 1;
    pthread_mutex_unlock(&g_text_lock);
}

int canvas_has_active_external_texts(void)
{
    int active = 0;
    pthread_mutex_lock(&g_text_lock);
    for (u32 i = 0; i < PILOT_CANVAS_MAX_TEXTS; ++i) {
        if (g_texts[i].used && g_texts[i].active) {
            active = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_text_lock);
    return active;
}

__attribute__((visibility("default")))
PilotStatus pilot_canvas_text_set_v1(const char *tag,
                                     int x, int y, int w, int h,
                                     const char *text, u32 duration_ms)
{
    if (!tag || !tag[0] || !text || !text[0] || w <= 0 || h <= 0)
        return PILOT_STATUS_INVALID_ARGUMENT;

    u64 now = canvas_now_ms();
    pthread_mutex_lock(&g_text_lock);

    struct canvas_text_slot *slot = NULL;
    struct canvas_text_slot *free_slot = NULL;
    for (u32 i = 0; i < PILOT_CANVAS_MAX_TEXTS; ++i) {
        if (g_texts[i].used && strcmp(g_texts[i].tag, tag) == 0) {
            slot = &g_texts[i];
            break;
        }
        if (!g_texts[i].used && !free_slot)
            free_slot = &g_texts[i];
    }
    if (!slot)
        slot = free_slot;
    if (!slot) {
        pthread_mutex_unlock(&g_text_lock);
        return PILOT_STATUS_RANGE;
    }

    slot->used = 1;
    snprintf(slot->tag, sizeof(slot->tag), "%s", tag);
    if (!slot->active || slot->x != x || slot->y != y ||
        slot->w != w || slot->h != h || strcmp(slot->text, text) != 0) {
        slot->x = x;
        slot->y = y;
        slot->w = w;
        slot->h = h;
        snprintf(slot->text, sizeof(slot->text), "%s", text);
        for (u32 d = 0; d < PILOT_DISPLAY_COUNT; ++d)
            slot->dirty[d] = 1;
        g_text_any_dirty = 1;
    }
    slot->active = 1;
    slot->deadline_ms = (duration_ms > 0u && now > 0u) ? (now + duration_ms) : 0u;
    pthread_mutex_unlock(&g_text_lock);
    return PILOT_STATUS_OK;
}

__attribute__((visibility("default")))
PilotStatus pilot_canvas_text_clear_v1(const char *tag)
{
    if (!tag || !tag[0])
        return PILOT_STATUS_INVALID_ARGUMENT;
    pthread_mutex_lock(&g_text_lock);
    for (u32 i = 0; i < PILOT_CANVAS_MAX_TEXTS; ++i) {
        if (g_texts[i].used && strcmp(g_texts[i].tag, tag) == 0) {
            if (g_texts[i].active) {
                g_texts[i].active = 0;
                g_texts[i].deadline_ms = 0u;
                for (u32 d = 0; d < PILOT_DISPLAY_COUNT; ++d)
                    g_texts[i].dirty[d] = 1;
                g_text_any_dirty = 1;
            }
            break;
        }
    }
    pthread_mutex_unlock(&g_text_lock);
    return PILOT_STATUS_OK;
}

__attribute__((visibility("default")))
PilotStatus pilot_canvas_text_clear_all_v1(void)
{
    pthread_mutex_lock(&g_text_lock);
    for (u32 i = 0; i < PILOT_CANVAS_MAX_TEXTS; ++i) {
        if (g_texts[i].used && g_texts[i].active) {
            g_texts[i].active = 0;
            g_texts[i].deadline_ms = 0u;
            for (u32 d = 0; d < PILOT_DISPLAY_COUNT; ++d)
                g_texts[i].dirty[d] = 1;
            g_text_any_dirty = 1;
        }
    }
    pthread_mutex_unlock(&g_text_lock);
    return PILOT_STATUS_OK;
}

__attribute__((visibility("default")))
PilotStatus pilot_canvas_set_text_suppressed_v1(int suppressed)
{
    int next = suppressed ? 1 : 0;
    pthread_mutex_lock(&g_text_lock);
    if (g_text_suppressed != next) {
        g_text_suppressed = next;
        for (u32 i = 0; i < PILOT_CANVAS_MAX_TEXTS; ++i) {
            if (!g_texts[i].used)
                continue;
            for (u32 d = 0; d < PILOT_DISPLAY_COUNT; ++d)
                g_texts[i].dirty[d] = 1;
        }
        g_text_any_dirty = 1;
    }
    pthread_mutex_unlock(&g_text_lock);
    canvas_notify_draw_async();
    return PILOT_STATUS_OK;
}

static int text_has_non_ascii(const char *s)
{
    for (const unsigned char *p = (const unsigned char *)s; p && *p; ++p) {
        if (*p >= 0x80u)
            return 1;
    }
    return 0;
}

void canvas_sync_texts(void *widget, u32 disp)
{
    if (!widget || disp >= PILOT_DISPLAY_COUNT || !g_sym.text_ctor ||
        !g_sym.widget_init_node || !g_sym.text_set_font ||
        !g_sym.text_set_string || !g_sym.text_draw ||
        !g_sym.elem_set_local_pos || !g_sym.elem_set_visible)
        return;

    u64 now = canvas_now_ms();
    static const u32 fonts_ascii[2] = {
        PILOT_TEXT_FONT_RID, PILOT_TEXT_DEFAULT_FONT_RID
    };
    static const u32 fonts_cjk[2] = {
        PILOT_TEXT_CJK_FONT_RID, PILOT_TEXT_DEFAULT_FONT_RID
    };

    pthread_mutex_lock(&g_text_lock);
    int suppressed = g_text_suppressed;
    for (u32 i = 0; i < PILOT_CANVAS_MAX_TEXTS; ++i) {
        struct canvas_text_slot *s = &g_texts[i];
        if (!s->used)
            continue;

        if (s->active && s->deadline_ms > 0u && now >= s->deadline_ms) {
            s->active = 0;
            s->deadline_ms = 0u;
            for (u32 d = 0; d < PILOT_DISPLAY_COUNT; ++d)
                s->dirty[d] = 1;
        }

        int want_visible = s->active && !suppressed;

        if (!s->mls[disp]) {
            if (!want_visible)
                continue;
            s->mls[disp] = calloc(1, 0x400);
            if (!s->mls[disp])
                continue;
            g_sym.text_ctor(s->mls[disp]);
            g_sym.widget_init_node(widget, s->mls[disp]);
            s->bound_widget[disp] = widget;
            s->dirty[disp] = 1;
            mlogf("CANVAS_TEXT_INIT disp=%u slot=%u tag=%s mls=%p widget=%p",
                  disp, i, s->tag, s->mls[disp], widget);
        } else if (s->bound_widget[disp] != widget ||
                   !node_attached_to_widget(s->mls[disp], widget)) {
            g_sym.widget_init_node(widget, s->mls[disp]);
            s->bound_widget[disp] = widget;
            s->dirty[disp] = 1;
        }

        if (!s->dirty[disp])
            continue;

        void *mls = s->mls[disp];
        if (!want_visible) {
            g_sym.elem_set_visible(mls, false);
            mlogf("CANVAS_TEXT_HIDE disp=%u slot=%u tag=%s", disp, i, s->tag);
        } else {
            float pos[2] = { (float)s->x, (float)s->y };
            g_sym.elem_set_local_pos(mls, pos);
            if (g_sym.node_set_clip_pos)
                g_sym.node_set_clip_pos(mls, 0.0f, 0.0f);
            if (g_sym.text_set_clip_size)
                g_sym.text_set_clip_size(mls, (float)s->w, (float)s->h);
            const u32 *fonts = text_has_non_ascii(s->text) ? fonts_cjk : fonts_ascii;
            g_sym.text_set_font(mls, fonts, 2u);
            g_sym.text_set_string(mls, s->text);
            g_sym.text_draw(mls);
            if (g_sym.text_freeze)
                g_sym.text_freeze(mls);
            g_sym.elem_set_visible(mls, true);
            mlogf("CANVAS_TEXT_DRAW disp=%u slot=%u tag=%s xy=%d,%d wh=%d,%d font=0x%x bytes=%zu",
                  disp, i, s->tag, s->x, s->y, s->w, s->h, fonts[0], strlen(s->text));
        }
        s->dirty[disp] = 0;
    }
    pthread_mutex_unlock(&g_text_lock);
}
