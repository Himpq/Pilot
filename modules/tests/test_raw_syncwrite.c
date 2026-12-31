/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
#define PILOT_RAW_NATIVE_ONLY 3
#include "../fx30_raw/adc14.c"
#include "../fx30_raw/pilot_raw.c"
#include <assert.h>
#include <stdio.h>

static const uint32_t stock_line[16]={
    0xbf004770,0xa000,0xa100,0xa001,0xa002,0xa101,0xa102,0xaf03b5f0,
    0x0700e92d,0x460c4605,0x688e6de9,0x88316808,0xf48cf26f,0x186ef240,0x60e02800,0x28a3f2c0
};
static unsigned char selectors[8];
static unsigned char hook_window[FX30_CP_UIPC_HOOK_WINDOW_LEN];
static unsigned char handler[FX30_CP_UIPC_HANDLER_LEN];
static unsigned char cp_status[16];
static unsigned batch_calls,batch_reject,batch_timeout;
static unsigned char mock_msg[64];

static void put32(unsigned char *p,uint32_t v) {
    p[0]=(unsigned char)v; p[1]=(unsigned char)(v>>8);
    p[2]=(unsigned char)(v>>16); p[3]=(unsigned char)(v>>24);
}
static uint32_t get32(const unsigned char *p) {
    return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);
}
static void uipc_ready(void) {
    memset(hook_window,0,sizeof hook_window);
    memcpy(hook_window+FX30_CP_UIPC_HOOK_OFF,fx30_cp_uipc_hook_patched,4);
    memcpy(handler,fx30_cp_uipc_handler,sizeof handler);
}
static PilotStatus cp_read(uint64_t addr,void *out,size_t size) {
    if (addr==ADC_ADDR) { assert(size==64); memcpy(out,stock_line,size); }
    else if (addr==FX30_CP_UIPC_HOOK_WINDOW_VA) { assert(size==sizeof hook_window); memcpy(out,hook_window,size); }
    else if (addr==FX30_CP_UIPC_HANDLER_VA) { assert(size==sizeof handler); memcpy(out,handler,size); }
    else if (addr==FX30_CP_UIPC_STAT_VA) { assert(size==sizeof cp_status); memcpy(out,cp_status,size); }
    else { assert(size==4 && (addr==SEL_ADDR[0] || addr==SEL_ADDR[1])); memcpy(out,selectors+4*(addr==SEL_ADDR[1]),4); }
    return PILOT_STATUS_OK;
}
static PilotStatus cp_patch(uint64_t addr,const void *old,const void *next,size_t size) {
    (void)addr;(void)old;(void)next;(void)size;
    assert(!"matrix patch is outside the selector sync surface");
    return PILOT_STATUS_SYSTEM;
}

int osal_valloc_msg_wait(uint32_t route,void **out,uint32_t size,int32_t timeout) {
    (void)timeout;
    assert(route==FX30_CP_UIPC_ROUTE && size<=sizeof mock_msg);
    *out=mock_msg;
    return 0;
}
void osal_set_msg_src(void *msg,uint32_t src) {
    assert(msg==mock_msg && src==FX30_CP_UIPC_ROUTE);
}
int osal_snd_msg(uint32_t route,void *msg) {
    unsigned char *b=msg;
    uint32_t seq,res=0;
    assert(route==FX30_CP_UIPC_ROUTE && msg==mock_msg);
    ++batch_calls;
    assert(b[0]==FX30_CP_UIPC_CMD && b[1]==FX30_CP_UIPC_VER_V4 && !b[2] && !b[3]);
    seq=get32(b+4);
    for (unsigned i=0;i<2;i++) {
        unsigned char *e=b+8+i*8;
        unsigned idx=(get32(e)==SEL_ADDR[1]+2);
        assert(get32(e)==SEL_ADDR[idx]+2);
        assert(e[4]==2 && e[5]==0);
        if (!batch_reject) {
            selectors[idx*4+2]=e[6];
            assert(e[7]==selectors[idx*4+3]);
        }
    }
    if (batch_reject) res=3;
    if (!batch_timeout) {
        memset(cp_status,0,sizeof cp_status);
        put32(cp_status,FX30_CP_UIPC_MAGIC);
        put32(cp_status+4,seq);
        put32(cp_status+8,res);
    }
    return 0;
}
int osal_free_msg(uint32_t route,void *msg) {
    assert(route==FX30_CP_UIPC_ROUTE && msg==mock_msg);
    return 0;
}

static uint32_t camera_mode,drive=1,format=1,raw=5;
static const volatile uint32_t *get_mode(void) { return &camera_mode; }
static uint32_t visible(void) { return 1; }
static uint32_t get_raw(void) { return raw; }
static uint32_t get_drive(void) { return drive; }
static uint32_t get_format(void) { return format; }

static void bind_fixture(void)
{
    static const PilotCpMemApi mock={.struct_size=offsetof(PilotCpMemApi,write_async),.read=cp_read,.patch=cp_patch};
    cp=&mock;
    fx.mode=get_mode;
    fx.main_slot_visible=visible;
    fx.raw=get_raw;
    fx.drive=get_drive;
    fx.format=get_format;
    camera_mode=0;
    uipc_ready();
    memcpy(selectors,SEL_STOCK,8);
    memset(cp_status,0,sizeof cp_status);
}

static void settle(struct sync_state *w)
{
    assert(sync_tick(w,sync_write_gate,sync_write_apply)==0);
}

int main(void)
{
    bind_fixture();
    struct sync_state w={0};

    /* Lossless in single drive: two stable samples, then one paired A000 write. */
    drive=0; raw=1;
    settle(&w);
    assert(sync_tick(&w,sync_write_gate,sync_write_apply)==44);
    assert(batch_calls==1 && raw_adc_live()==4);
    assert(sync_tick(&w,sync_write_gate,sync_write_apply)==44 && batch_calls==1);

    /* RAMFX parity: continuous drive does not change the A000 target. */
    drive=1;
    settle(&w);
    assert(sync_tick(&w,sync_write_gate,sync_write_apply)==44 && batch_calls==1);
    memcpy(selectors,SEL_STOCK,8);
    assert(sync_tick(&w,sync_write_gate,sync_write_apply)==44);
    assert(batch_calls==2 && raw_adc_live()==4);

    /* Compressed RAW restores Stock even from continuous drive. */
    raw=5;
    settle(&w);
    assert(sync_tick(&w,sync_write_gate,sync_write_apply)==33);
    assert(batch_calls==3 && raw_adc_live()==3);

    /* Mixed/foreign selector state is refused without another write. */
    selectors[2]=0x20;
    assert(sync_tick(&w,sync_write_gate,sync_write_apply)==-2 && batch_calls==3);
    memcpy(selectors,SEL_STOCK,8);

    /* A rejected batch is not retried: the sync worker latches halted. */
    raw=1; drive=0;
    settle(&w);
    batch_reject=1;
    assert(sync_tick(&w,sync_write_gate,sync_write_apply)==-4 && batch_calls==4);
    assert(sync_tick(&w,sync_write_gate,sync_write_apply)==-4 && batch_calls==4);

    puts("OK: write-enabled RAW sync, continuous parity, stock restore and halt-on-error");
}
