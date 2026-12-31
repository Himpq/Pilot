/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
#include "../fx30_raw/adc14.c"
#include "../fx30_raw/adc14_state.h"
#include <assert.h>
#include <stdio.h>
static unsigned char selectors[8];
static unsigned char hook_window[FX30_CP_UIPC_HOOK_WINDOW_LEN];
static unsigned char handler[FX30_CP_UIPC_HANDLER_LEN];
static unsigned char cp_status[16];
static unsigned writes,fail,foreign;
static unsigned batch_calls,batch_send_fail,batch_timeout,batch_reject;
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
static void uipc_stock(void) {
    memset(hook_window,0,sizeof hook_window);
    memcpy(hook_window+FX30_CP_UIPC_HOOK_OFF,fx30_cp_uipc_hook_stock,4);
    memset(handler,0,sizeof handler);
}
static PilotStatus get(uint64_t addr,void *out,size_t size) {
    if (addr==ADC_ADDR) { assert(size==64); memcpy(out,stock_line,size); }
    else if (addr==FX30_CP_UIPC_HOOK_WINDOW_VA) { assert(size==sizeof hook_window); memcpy(out,hook_window,size); }
    else if (addr==FX30_CP_UIPC_HANDLER_VA) { assert(size==sizeof handler); memcpy(out,handler,size); }
    else if (addr==FX30_CP_UIPC_STAT_VA) { assert(size==sizeof cp_status); memcpy(out,cp_status,size); }
    else { assert(size==4 && (addr==SEL_ADDR[0] || addr==SEL_ADDR[1])); memcpy(out,selectors+4*(addr==SEL_ADDR[1]),4); }
    return PILOT_STATUS_OK;
}
static PilotStatus patch(uint64_t addr,const void *old,const void *next,size_t size) {
    unsigned char *p=selectors+4*(addr==SEL_ADDR[1]);
    assert(size==4 && !memcmp(p,old,4)); memcpy(p,next,4);
    if (++writes==fail) { if (foreign) p[0]=0; return PILOT_STATUS_SYSTEM; }
    return PILOT_STATUS_OK;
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
    if (batch_send_fail) return -1;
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

static void abi_init_test(void) {
    PilotCpMemApi shortmem={.struct_size=offsetof(PilotCpMemApi,write_async),.read=get,.patch=patch};
    PilotCpMemApi tiny={.struct_size=offsetof(PilotCpMemApi,patch),.read=get};
    PilotApi api={0};
    api.abi_version=PILOT_ABI_VERSION;
    api.struct_size=sizeof api;
    api.feature_flags=PILOT_FEATURE_CP_MEMORY;
    api.cp_mem=&shortmem;
    assert(raw_adc_init(&api)==PILOT_STATUS_OK);
    api.cp_mem=&tiny;
    assert(raw_adc_init(&api)==PILOT_STATUS_UNSUPPORTED);
    assert(raw_adc_live()==-1); /* never retain a rejected backend */
}

int main(void) {
    abi_init_test();
    const PilotCpMemApi mock={.struct_size=offsetof(PilotCpMemApi,write_async),.read=get,.patch=patch}; cp=&mock;
    const char *stage; int site,status;
    uint32_t line[16]; memcpy(line,stock_line,sizeof line); assert(!strcmp(adc_state(line),"Stock table"));
    uipc_stock();
    memcpy(selectors,SEL_STOCK,8); assert(raw_adc_live()==3);
    assert(raw_adc_change_report(4,&stage,&site,&status)==-9 && writes==0 && batch_calls==0);
    assert(!strcmp(stage,"uipc-stock") && site==-1 && status==0);
    memcpy(selectors,SEL_A000,8);
    assert(pilot_adc14_change(4)==1 && writes==0 && batch_calls==0); /* already in target: no bridge write needed */
    memcpy(selectors,SEL_STOCK,8);
    uipc_ready(); assert(raw_adc_live()==3);
    assert(pilot_adc14_change(4)==1 && raw_adc_live()==4 && batch_calls==1 && writes==0);
    assert(pilot_adc14_change(4)==1 && batch_calls==1);
    assert(pilot_adc14_change(3)==1 && raw_adc_live()==3 && batch_calls==2 && writes==0);

    batch_reject=1;
    assert(raw_adc_change_report(4,&stage,&site,&status)==-7 && raw_adc_live()==3 && batch_calls==3);
    assert(!strcmp(stage,"final-check") && site==-1 && status==PILOT_STATUS_RANGE);
    batch_reject=0;

    batch_timeout=1;
    assert(raw_adc_change_report(4,&stage,&site,&status)==-8 && raw_adc_live()==4 && batch_calls==4);
    batch_timeout=0;

    memcpy(selectors,SEL_STOCK,8);
    batch_send_fail=1;
    assert(raw_adc_change_report(4,&stage,&site,&status)==-7 && raw_adc_live()==3 && batch_calls==5);
    batch_send_fail=0;

    foreign=1;
    selectors[4]=0;
    assert(raw_adc_live()==-2);
    assert(pilot_adc14_change(3)==-2 && batch_calls==5);
    puts("OK: atomic paired selectors, idempotence, landed errors and foreign refusal");
}
