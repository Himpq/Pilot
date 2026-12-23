/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#define _GNU_SOURCE
#include <assert.h>
#include "../sigma_input_hook.c"
#include "pilot_appfw_state.h"
#include "pilot_ux_layer.h"
#include "../sigma_i18n.h"
static unsigned photo = 17;
static int playing = 1, presents, hides, fail_hide;
#define pilot_appfw_is_playback_sysmode(a,b) (playing)
#define pilot_appfw_read_playback_unique_id(a,b,c,d) (photo)
#define pilot_ux_overlay_init(a,b) 0
#define pilot_ux_overlay_present_argb8888(...) (++presents, 0)
#define pilot_ux_overlay_hide(a) (++hides, fail_hide ? -10 : 0)
#define sigma_is_zh() 0
#define sigma_tr(a,b) (a)
#include "../sigma_playback.c"
#include "../../pilot_share/share_ui.h"

int sigma_ui_get_dial_role(int id) { (void)id; return SIGMA_DIAL_ROLE_NAV; }
static void fill(const SigmaUiDrawCtx *c, int x, int y, int w, int h, uint32_t rgb)
{
    (void)rgb;
    assert(x >= 0 && y >= 0 && x + w <= c->fb_w && y + h <= c->fb_h);
}
static void line(const SigmaUiDrawCtx *c,int x,int y,int w,uint32_t col)
{ fill(c,x,y,w,1,col); }
static void rect(const SigmaUiDrawCtx *c,int x,int y,int w,int h,int t,uint32_t col)
{ (void)t; fill(c,x,y,w,h,col); }
static int measure(const char *s,int f) { (void)f; return (int)strlen(s)*10; }
static void text(const SigmaUiDrawCtx *c,int x,int y,const char *s,int f,uint32_t col)
{ fill(c,x,y,measure(s,f),1,col); }
const SigmaUiDrawOps *sigma_ui_draw_ops_v1(void)
{
    static const SigmaUiDrawOps ops = {sizeof(ops),fill,rect,line,text,measure};
    return &ops;
}
static int entered, left, chosen = -1;
static void enter(uint32_t id) { assert(id == photo); ++entered; }
static void leave(void) { ++left; }
static void select_row(int row) { chosen = row; }
static int snapshot(SigmaPbView *v, int reload, int zh)
{
    (void)zh;
    if (!reload) return 0;
    v->kind = SIGMA_PB_LIST;
    v->count = 8;
    strcpy(v->rows[7].label, "Last");
    return 1;
}
static const SigmaPbTool tool = {sizeof(tool),"one","One",enter,leave,snapshot,select_row};
static const SigmaPbTool other = {sizeof(other),"two","Two",enter,leave,snapshot,select_row};
static uint32_t press[SIGMA_INPUT_WORDS] = {PILOT_A6700_PLAYBACK_C2,0,1};
static uint32_t release[SIGMA_INPUT_WORDS] = {PILOT_A6700_PLAYBACK_C2};
static void *pending;
static int receive(unsigned q, void **msg, long t)
{
    (void)q; (void)t;
    *msg = pending;
    pending = NULL;
    return *msg ? 0 : -1;
}
static unsigned size_of_msg(void *m) { (void)m; return sizeof(press); }
static int discard(unsigned q,void *m) { (void)m; (void)q; return 0; }
static void *feed(void *msg)
{
    pending = msg;
    void *result = NULL;
    sigma_receive_hook(SIGMA_APP_INPUT_QUEUE,&result,0);
    return result;
}
static void key(uint32_t code)
{
    SigmaInputEvent e = {.source=SIGMA_SRC_APP_INPUT,.words={code,0,1}};
    sigma_pb_event(&e);
    sigma_pb_tick();
}
static void tap(int row)
{
    SigmaInputEvent e = {.source=SIGMA_SRC_TOUCH,.words={SIGMA_TOUCH_DOWN,260,120+64*row}};
    sigma_pb_event(&e);
    e.words[0]=SIGMA_TOUCH_UP;
    sigma_pb_event(&e);
    sigma_pb_tick();
}
int main(void)
{
    const SigmaPbHost *h = sigma_playback_v1();
    sigma_pb_init(NULL,1);
    sigma_input_set_mode(SIGMA_MODE_MENU);
    g_next_receive = receive;
    g_message_size = size_of_msg;
    g_free_msg = discard;
    assert(feed(press)==press);
    assert(!h->add(&tool) && h->add(&tool) && !h->add(&other));
    playing=0;
    assert(!strcmp(sigma_key_name(SIGMA_KEY_DELETE, SIGMA_SRC_APP_INPUT), "DEL_C3"));
    assert(feed(press)==press);
    playing=1;
    assert(PILOT_A6700_PLAYBACK_C2 == 0x70E7u);
    assert(!strcmp(sigma_key_name(press[0], SIGMA_SRC_APP_INPUT), "PB_C2"));
    assert(!feed(press) && feed(release)==press && feed(NULL)==release);
    assert(!feed(press));
    g_hold_start_ms=now_ms()-400;
    assert(sigma_input_poll_hold_trigger()==2);
    sigma_pb_open();
    sigma_pb_tick();
    assert(!feed(release) && opened && !active && presents==1);
    key(SIGMA_DIAL_WHEEL);
    key(SIGMA_KEY_CENTER);
    assert(active==&other && entered==1);
    key(SIGMA_KEY_UP);
    assert(panel.selected==7 && first_row()==3);
    tap(4);
    assert(chosen == -1 && panel.selected == 7);
    key(SIGMA_KEY_RIGHT);
    assert(chosen == -1 && panel.selected == 7);
    key(SIGMA_KEY_CENTER);
    assert(chosen == 7);
    key(SIGMA_KEY_MENU);
    assert(!active && opened && left==1);
    tap(0);
    assert(active==&tool);
    h->remove(&tool);
    sigma_pb_tick();
    assert(!opened && left==2 && hides==1);
    assert(!h->toggle(&other));
    sigma_pb_tick();
    ++photo;
    sigma_pb_tick();
    assert(!opened && left==3);
    sigma_pb_open();
    sigma_pb_tick();
    playing=0;
    sigma_pb_tick();
    assert(!opened && !sigma_input_is_menu_open());
    playing = 1;
    sigma_pb_open();
    sigma_pb_tick();
    fail_hide = 1;
    sigma_pb_request_close();
    sigma_pb_tick();
    assert(!opened && hide && !sigma_input_is_menu_open());
    fail_hide = 0;
    sigma_pb_tick();
    assert(!hide);
    uint32_t exit_keys[] = {SIGMA_KEY_PLAYBACK, SIGMA_KEY_SHUTTER_HALF, SIGMA_KEY_SHUTTER_FULL};
    for (int i = 0; i < 3; ++i) {
        sigma_pb_open();
        sigma_pb_tick();
        uint32_t msg[SIGMA_INPUT_WORDS] = {exit_keys[i], 0, 1};
        assert(feed(msg) == msg);
        SigmaInputEvent ev;
        assert(sigma_input_pop(&ev));
        sigma_pb_event(&ev);
        sigma_pb_tick();
        assert(!opened && !hide && !sigma_input_is_menu_open());
    }
    uint32_t buttons[] = {SIGMA_KEY_FN, SIGMA_KEY_C1, SIGMA_KEY_AEL, SIGMA_KEY_AF_ON,
                          SIGMA_KEY_C2, PILOT_A6700_PLAYBACK_C2};
    for (int i = 0; i < 6; ++i) {
        sigma_pb_open();
        sigma_pb_tick();
        uint32_t msg[SIGMA_INPUT_WORDS] = {buttons[i], 0, 1};
        assert(!feed(msg));
        SigmaInputEvent e;
        assert(sigma_input_pop(&e));
        sigma_pb_event(&e);
        sigma_pb_tick();
        assert(!opened && !feed(msg));
        msg[2] = 0;
        assert(!feed(msg) && !sigma_input_pop(&e));
        if (buttons[i] == SIGMA_KEY_AEL) {
            msg[2] = 1;
            assert(feed(msg) == msg);
        }
    }
    sigma_pb_open();
    sigma_pb_tick();
    key(SIGMA_KEY_RIGHT);
    assert(active == &other);
    key(SIGMA_KEY_LEFT);
    assert(opened && !active);
    key(SIGMA_KEY_LEFT);
    assert(!opened);
    sigma_pb_open();
    sigma_pb_tick();
    key(SIGMA_KEY_RIGHT);
    SigmaInputEvent t = {.source=SIGMA_SRC_TOUCH,.words={SIGMA_TOUCH_DOWN,260,32}};
    sigma_pb_event(&t);
    t.words[0] = SIGMA_TOUCH_UP;
    sigma_pb_event(&t);
    sigma_pb_tick();
    assert(opened && !active);
    t.words[0] = SIGMA_TOUCH_DOWN;
    t.words[1] = 60;
    sigma_pb_event(&t);
    t.words[0] = SIGMA_TOUCH_UP;
    sigma_pb_event(&t);
    sigma_pb_tick();
    assert(!opened);
    h->remove(&other);
    assert(!count && feed(press)==press);
    playing = 1;
    assert(!h->add(&ps_tool));
    sigma_pb_open();
    sigma_pb_tick();
    key(SIGMA_KEY_CENTER);
    assert(share.job == PS_SCAN && view.kind == SIGMA_PB_BUSY);
    share.job = 0;
    share.kind = SIGMA_PB_LIST;
    share.peers.count = 8;
    share.peers.peers[7].rssi = -128;
    strcpy(share.peers.peers[7].name, "Test device");
    force = 1;
    sigma_pb_tick();
    assert(!strcmp(view.rows[7].value, "-128 dBm"));
    tap(3);
    assert(panel.selected == 3 && !share.job);
    key(SIGMA_KEY_RIGHT);
    assert(panel.selected == 3 && !share.job);
    tap(0);
    key(SIGMA_KEY_UP);
    assert(panel.selected == 7 && !share.job);
    key(SIGMA_KEY_CENTER);
    key(SIGMA_KEY_CENTER);
    assert(share.job == PS_SEND && !strcmp(share.target.name, "Test device"));
    assert(view.kind == SIGMA_PB_PROGRESS);
    key(SIGMA_KEY_MENU);
    assert(!share.visible && share.job == PS_SEND);
    key(SIGMA_KEY_CENTER);
    assert(share.job == PS_SEND && view.kind == SIGMA_PB_PROGRESS);
    share.job = 0;
    share.kind = SIGMA_PB_DONE;
    share.changed = 1;
    next_frame = 0;
    sigma_pb_tick();
    assert(opened && share.visible && view.kind == SIGMA_PB_DONE);
    key(SIGMA_KEY_CENTER);
    assert(!opened && !share.visible && !share.job && !sigma_input_is_menu_open() && !hide);
    h->remove(&ps_tool);
    sigma_pb_tick();
    assert(!opened && !share.visible);
    puts("Playback input, registry, navigation, touch and teardown passed");
}
