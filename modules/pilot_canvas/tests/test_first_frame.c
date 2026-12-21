/* SPDX-License-Identifier: MIT */
/* No intervening LV presenter call between opening Sigma and the frame flush. */
#include <assert.h>
#include "canvas_panel.c"
#include "canvas_texture_overlay.c"

struct gfx_symbols g_sym;
int g_sym_ready;
const PilotApi *g_api;
static CanvasTarget target;
const CanvasTarget *canvas_target_get(void) { return &target; }
uintptr_t canvas_appfw_base(void) { return 0; }
void mlog(const char *s) {}
void mlogf(const char *fmt, ...) {}
void canvas_notify_draw_async(void) {}
void canvas_notify_draw_sync(void) {}
void canvas_sync_texts(void *widget, u32 disp) {}
uint64_t canvas_scope_trace_begin(void) { return 0; }
uint64_t canvas_scope_trace_thread_us(void) { return 0; }
void canvas_scope_trace_end(const char *s, uint64_t a, uint64_t b, int d) {}
PilotCanvas *pilot_canvas_create_v1(u16 w, u16 h, PilotCanvasBackend backend) {
    PilotCanvas *c = calloc(1, sizeof(*c));
    c->sprite = calloc(1, 512);
    return c;
}
static void attach(void *w, void *s, u16 cap) {
    *(uintptr_t *)((u8 *)s + 0x18) = (uintptr_t)w + 0x100;
}
static void *ctor(void *s) { return s; }
static unsigned shown;
static void render(PilotPanel *p, PilotCanvas *c) {
    CanvasTextureLayer *l = p->desc.user_data;
    if (l->active && l->staging && l->staging[0] == 0xabcd) shown++;
}
static void paint(u16 *pixels, u16 w, u16 h, void *arg) { pixels[0] = 0xabcd; }
int main(void) {
    static u8 widget[1024];
    g_sym.widget_init_sprite = attach;
    g_sym.sprite_ctor = ctor;
    canvas_texture_overlay_init();
    for (unsigned i=0; i<OWNED_LAYER_COUNT; i++)
        g_owned_layers[i].panel->desc.on_render = render;
    assert(pilot_canvas_attach_v2(widget, 0) == PILOT_STATUS_OK);
    assert(!shown && !g_owned_layers[0].staging);
    PilotCanvasLayerFrame f = {.width=640, .height=480, .alpha=255};
    for (unsigned i=1; i<=4; i++) {
        PilotCanvasLayer h;
        assert(shared_create(&h) == PILOT_STATUS_OK);
        assert(shared_draw(h, &f, paint, NULL) == PILOT_STATUS_OK);
        canvas_flush_dirty_panels_ui();
        assert(shown == i);
        assert(shared_hide(h, 1) == PILOT_STATUS_OK);
        canvas_flush_dirty_panels_ui();
        assert(shown == i);
    }
    puts("PASS: first submit on all four opens without presenter redraw");
}
