/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
#define PILOT_RAW_NATIVE_ONLY 0
#include "../fx30_raw/pilot_raw.c"
#include <assert.h>

static uint32_t mode, drive, format, raw, target;
static int state, ignore_write;
static const volatile uint32_t *get_mode(void) { return &mode; }
static uint32_t visible(void) { return 1; }
static uint32_t get_raw(void) { return raw; }
static uint32_t get_drive(void) { return drive; }
static uint32_t get_format(void) { return format; }
PilotStatus raw_adc_init(const PilotApi *api) { (void)api; return 0; }
static int result=1,mock_status;
static void restore_raw(uint32_t v) { raw=v; }
int raw_adc_live(void) { return state==0 ? 3 : state==2 ? -2 : state; }
int raw_adc_change_report(unsigned value,const char **stage,int *site,int *status) {
    *stage="patch"; *site=0; *status=mock_status; target=value; return result;
}
static uintptr_t sony(uintptr_t row, uintptr_t a, uintptr_t b, uintptr_t c,
                      uintptr_t d, uintptr_t e, uintptr_t f, uintptr_t g)
{
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g;
    if (ignore_write==2) state=4; /* CP changed but native setter ignored the request */
    if (!ignore_write) assert(raw_value_for_row(row,&raw));
    return 42;
}
static uintptr_t choose(unsigned row) { return raw_cmd387_hook(row,0x4eeae190u,0,0,0,0,0,0); }
static uint8_t record[4]={0,0xaa,0x55,0xff};
#define cached record[0]
static unsigned steps,blocked;
static unsigned query(unsigned key,unsigned product,unsigned flags) {
    assert(key==0x387 && product==1 && !flags); return blocked==1 || (blocked==2 && steps==2) ? 0 : cached;
}
static void adapt(void *manager,unsigned product,unsigned add) {
    assert(manager==&cached && product==1 && add==(steps%2)); ++steps;
}
static int refresh387(uint8_t *v,void *m,unsigned prod,raw_query_fn q,raw_adapt_fn a) {
    unsigned key=0x387; return refresh_slots(&v,&key,1,m,prod,q,a);
}
static uint8_t slots[3];
static unsigned multi_query(unsigned key,unsigned product,unsigned flags) {
    assert(product==1 && !flags);
    unsigned i=(key-0x387)/6; assert(i<3);
    if (blocked && steps==2 && i==2) return 0;
    return slots[i];
}
static void test_slots(void) {
    unsigned keys[]={0x387,0x38d,0x393};
    uint8_t *v[]={slots,slots+1,slots+2};
    slots[1]=1; blocked=1;
    assert(refresh_slots(v,keys,3,&cached,1,multi_query,adapt)<0);
    assert(steps==4 && !slots[0] && slots[1] && !slots[2]);
    steps=blocked=0;
    assert(refresh_slots(v,keys,3,&cached,1,multi_query,adapt)==5);
    assert(steps==2 && slots[0] && slots[1] && slots[2]);
    assert(refresh_slots(v,keys,3,&cached,1,multi_query,adapt)==0 && steps==2);
    assert(secondary_read_only(0,0x0b,0,0,0,0,0,0)==0 && !target);
    steps=0;
}
static int sync_calls, allow_idle, fail_sync;
static int idle(void) { return allow_idle; }
static int apply(unsigned mode) {
    ++sync_calls;
    if (fail_sync) return -8;
    state=mode;
    return 1;
}
static void test_sync(void) {
    struct sync_state w={0};
    raw=1; state=3;
    assert(sync_tick(&w,idle,apply)==0);
    assert(sync_tick(&w,idle,apply)==43 && !sync_calls);
    allow_idle=1;
    assert(sync_tick(&w,idle,apply)==44 && sync_calls==1);
    assert(sync_tick(&w,idle,apply)==44 && sync_calls==1);
    state=3; /* CP reset with unchanged AP settings */
    assert(sync_tick(&w,idle,apply)==44 && sync_calls==2);
    drive=1; assert(sync_tick(&w,idle,apply)==0);
    assert(sync_tick(&w,idle,apply)==44 && sync_calls==2);
    state=3; allow_idle=0;
    assert(sync_tick(&w,idle,apply)==43 && sync_calls==2);
    allow_idle=1;
    assert(sync_tick(&w,idle,apply)==44 && sync_calls==3);
    raw=0; assert(!sync_tick(&w,idle,apply));
    assert(sync_tick(&w,idle,apply)==44 && sync_calls==3);
    raw=5; assert(!sync_tick(&w,idle,apply));
    assert(sync_tick(&w,idle,apply)==33 && sync_calls==4);
    raw=1; format=3; assert(!sync_tick(&w,idle,apply));
    assert(sync_tick(&w,idle,apply)==33 && sync_calls==4);
    format=1;drive=2; assert(!sync_tick(&w,idle,apply));
    assert(!sync_tick(&w,idle,apply) && sync_calls==4);format=0;
    mode=1; assert(!sync_tick(&w,idle,apply)); mode=0;drive=0;
    raw=99; assert(!sync_tick(&w,idle,apply));raw=0;
    state=2; assert(!sync_tick(&w,idle,apply));
    assert(sync_tick(&w,idle,apply)==-2 && sync_calls==4);
    state=3; fail_sync=1;sync_tick(&w,idle,apply);
    assert(sync_tick(&w,idle,apply)==-4 && sync_calls==5);
    assert(sync_tick(&w,idle,apply)==-4 && sync_calls==5);
    raw=state=0;
}
int main(void)
{
    test_slots();
    assert(refresh387(&cached,&cached,1,query,adapt)==1 && steps==2 && cached==1);
    assert(refresh387(&cached,&cached,1,query,adapt)==0 && steps==2);
    cached=0; steps=0; blocked=1;
    assert(refresh387(&cached,&cached,1,query,adapt)<0 && steps==2 && !cached);
    steps=0; blocked=2;
    assert(refresh387(&cached,&cached,1,query,adapt)<0 && steps==4 && !cached);
    cached=2; steps=0;
    assert(refresh387(&cached,&cached,1,query,adapt)<0 && !steps && cached==2);
    assert(record[1]==0xaa && record[2]==0x55 && record[3]==0xff);
    fx.set_raw=restore_raw; fx.mode=get_mode; fx.main_slot_visible=visible; fx.raw=get_raw;
    fx.drive=get_drive; fx.format=get_format; g_orig_cmd387=sony;
    test_sync();
    assert(!pthread_mutex_lock(&g_bridge_lock));
    assert(!choose(11) && !target);
    pthread_mutex_unlock(&g_bridge_lock);
    /* FX30 card log: second argument stayed constant across all selections. */
    assert(raw_cmd387_hook(10,0x4d10d190u,0,0,0,0,0,0)==42 && raw==0 && target==4);
    assert(raw_cmd387_hook(11,0x4d10d190u,0,0,0,0,0,0)==42 && raw==1 && target==4);
    assert(raw_cmd387_hook(15,0x4d10d190u,0,0,0,0,0,0)==42 && raw==5 && target==3);
    assert(!raw_cmd387_hook(0x4d10d190u,11,0,0,0,0,0,0) && raw==5 && target==3);
    for (format=0; format<=4; ++format) {
        assert(choose(11)==42 && target==(format<=2 ? 4u : 3u));
        assert(choose(10)==42 && target==(format<=2 ? 4u : 3u) && raw==0);
        assert(choose(15)==42 && target==3 && raw==5);
        assert(choose(16)==42 && target==3);
    }
    target=0; assert(!choose(11)); format=0;
    for (drive=1; drive<=4; ++drive) assert(!choose(11) && !choose(10));
    drive=0; mode=1; assert(!choose(11)); mode=0;
    state=2; assert(!choose(11)); state=-1; assert(!choose(11)); state=0;
    assert(!choose(12) && raw==5 && !target);
    ignore_write=1; assert(!choose(11) && target==3);
    ignore_write=2; assert(!choose(11) && recovery_required);
    recovery_required=0; state=0;
    ignore_write=0; result=-7; assert(!choose(10) && raw==5 && !recovery_required);
    assert(a000_io_blocked);
    a000_io_blocked=0;
    raw=5; drive=1; assert(observe()==13); state=4; assert(observe()==14);
    drive=2; assert(observe()==24); state=0; drive=0;
    raw=0; assert(observe()==43); state=4; assert(observe()==44);
    format=3; assert(observe()==34); drive=1; format=0; assert(observe()==14);
    mode=1; assert(!observe()); mode=drive=0;
    raw=5; state=0; mock_status=PILOT_STATUS_IO; target=0;
    assert(!choose(11) && raw==5 && a000_io_blocked && observe()==-5);
    target=0; result=1;
    assert(!choose(10) && !choose(11) && !target && raw==5);
    assert(choose(15)==42 && target==3);
    state=4; assert(observe()==34); state=0;
    result=-8; assert(!choose(15) && recovery_required && observe()==-4);
    assert(!choose(11));
    puts("OK: native RAW / ADC14 linkage, drive guards and readback");
}
