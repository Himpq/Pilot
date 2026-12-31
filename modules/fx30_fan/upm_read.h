/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
/* FX30 6.01 upm.ko .text+0x1ce18: single BO GET, private reply queue. */
#pragma once
#include <dlfcn.h>
#include <stdint.h>
#include <string.h>
struct fan_osal {
    int (*dynamic)(unsigned, unsigned, uintptr_t);
    int (*alloc)(uint32_t, void **, unsigned, int);
    int (*send)(uint32_t, void *);
    int (*recv)(uint32_t, void **, int);
    int (*size)(void *);
    int (*release)(uint32_t, void *);
};
static int fan_bind_osal(struct fan_osal *s)
{
    s->dynamic=dlsym(RTLD_DEFAULT,"osal_dynamic_id");
    s->alloc=dlsym(RTLD_DEFAULT,"osal_valloc_msg_wait");
    s->send=dlsym(RTLD_DEFAULT,"osal_snd_msg");
    s->recv=dlsym(RTLD_DEFAULT,"osal_rcv_msg_tmo");
    s->size=dlsym(RTLD_DEFAULT,"osal_msg_size");
    s->release=dlsym(RTLD_DEFAULT,"osal_free_msg");
    return s->dynamic && s->alloc && s->send && s->recv && s->size && s->release;
}
static int fan_bo_get(const struct fan_osal *s, unsigned id)
{
    const uint32_t route=0x80920871;
    uint32_t q=0, request[52]={ [0]=3, [2]=12, [8]=0x920172, [9]=1 };
    void *msg=NULL;
    int result=-1;
    if (id!=2 && id!=61 && id!=70 && id!=71) return -1;
    if (s->dynamic(0x2a,0x92,(uintptr_t)&q)) return -2;
    request[10]=0xff00u|id;
    request[41]=q;
    if (!s->alloc(route,&msg,sizeof request,1) && msg) {
        memcpy(msg,request,sizeof request);
        if (s->send(route,msg)) s->release(route,msg);
        else {
            msg=NULL;
            if (!s->recv(q,&msg,100) && msg) {
                const uint8_t *r=msg;
                if (s->size(msg)>=34 && !memcmp(r,"\0\0\0\0",4) && r[32]==id)
                    result=(int8_t)r[33];
                else result=-3;
                if (s->release(q,msg)) result=-4;
            } else result=-5;
        }
    }
    return s->dynamic(0x4a,0,q) ? -6 : result;
}

#include <stdio.h>
static int fan_upm_matches(void)
{
    /* FX30 6.01 .note.gnu.build-id descriptor. */
    static const uint8_t expected[]={0x60,0x6e,0x9d,0xe0,0xba,0x59,0xfb,0xb9,0x46,0x36,
        0x85,0x96,0x80,0xd4,0xb0,0xa7,0xfa,0xd7,0xfd,0xdf};
    uint8_t id[sizeof expected];
    FILE *f=fopen("/usr/kmod/upm.ko","rb");
    if (!f) return 0;
    int ok=!fseek(f,0x50,SEEK_SET) && fread(id,1,sizeof id,f)==sizeof id &&
           !memcmp(id,expected,sizeof id);
    fclose(f);
    return ok;
}
