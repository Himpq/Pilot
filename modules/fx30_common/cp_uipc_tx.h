/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
/* FX30 6.01 CP UIPC v4 transmit helper.
 * This only builds/sends messages and waits for the status receipt.  Callers
 * remain responsible for target classification, preimages and recovery policy. */
#pragma once
#include "cp_uipc.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#define FX30_CP_UIPC_ROUTE 0x90030001u
#define FX30_CP_UIPC_CMD 0x7eu
#define FX30_CP_UIPC_VER_V4 4u
#define FX30_CP_UIPC_STAT_VA 0x00b79a20u
#define FX30_CP_UIPC_MAGIC 0x50544348u
#define FX30_CP_UIPC_TIMEOUT 1000
#define FX30_CP_UIPC_WAIT_US 1000000u
#define FX30_CP_UIPC_SELF_END 0x00b79a40u

struct fx30_uipc_entry {
    uint32_t addr;
    uint16_t size;
    const uint8_t *data;
};

typedef int (*fx30_osal_valloc_fn)(uint32_t route, void **out_msg,
                                   uint32_t size, int32_t timeout);
typedef void (*fx30_osal_set_src_fn)(void *msg, uint32_t src);
typedef int (*fx30_osal_snd_fn)(uint32_t route, void *msg);
typedef int (*fx30_osal_free_fn)(uint32_t route, void *msg);

static fx30_osal_valloc_fn fx30_osal_valloc;
static fx30_osal_set_src_fn fx30_osal_set_src;
static fx30_osal_snd_fn fx30_osal_snd;
static fx30_osal_free_fn fx30_osal_free;
static int fx30_osal_probe;
static uint32_t fx30_uipc_seq;
static pthread_mutex_t fx30_uipc_local_lock=PTHREAD_MUTEX_INITIALIZER;

static int fx30_uipc_osal(void)
{
    if (fx30_osal_probe) return fx30_osal_probe > 0;
    fx30_osal_valloc=(fx30_osal_valloc_fn)dlsym(RTLD_DEFAULT,"osal_valloc_msg_wait");
    fx30_osal_set_src=(fx30_osal_set_src_fn)dlsym(RTLD_DEFAULT,"osal_set_msg_src");
    fx30_osal_snd=(fx30_osal_snd_fn)dlsym(RTLD_DEFAULT,"osal_snd_msg");
    fx30_osal_free=(fx30_osal_free_fn)dlsym(RTLD_DEFAULT,"osal_free_msg");
    fx30_osal_probe=(fx30_osal_valloc && fx30_osal_snd && fx30_osal_free) ? 1 : -1;
    return fx30_osal_probe > 0;
}

static void fx30_put_le16(uint8_t *p, uint16_t v)
{
    p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8);
}

static void fx30_put_le32(uint8_t *p, uint32_t v)
{
    p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8);
    p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24);
}

static uint32_t fx30_get_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) |
           ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}

static void fx30_sleep_us(unsigned us)
{
    struct timespec ts;
    ts.tv_sec=us/1000000u;
    ts.tv_nsec=(long)(us%1000000u)*1000L;
    nanosleep(&ts,NULL);
}

static PilotStatus fx30_uipc_map_result(uint32_t res)
{
    if (res==0) return PILOT_STATUS_OK;
    if (res==2) return PILOT_STATUS_UNSUPPORTED;
    if (res==4) return PILOT_STATUS_CONFLICT;
    if (res==3 || res==7) return PILOT_STATUS_RANGE;
    return PILOT_STATUS_IO;
}

/* Serialize custom UIPC clients without pretending to own the framework's
 * internal cp_mem mutex.  The mutex covers threads in this DSO; the flock
 * covers separately loaded Pilot modules.  A lock failure is fatal for the
 * attempted write because selector operations must never run unsynchronized. */
static int fx30_uipc_lock_clients(void)
{
    int fd;
    pthread_mutex_lock(&fx30_uipc_local_lock);
    fd=open("/tmp/pilot-fx30-uipc.lock",O_RDWR|O_CREAT|O_CLOEXEC,0600);
    if (fd<0 || flock(fd,LOCK_EX)<0) {
        if (fd>=0) close(fd);
        pthread_mutex_unlock(&fx30_uipc_local_lock);
        return -1;
    }
    return fd;
}

static void fx30_uipc_unlock_clients(int fd)
{
    if (fd>=0) {
        (void)flock(fd,LOCK_UN);
        close(fd);
    }
    pthread_mutex_unlock(&fx30_uipc_local_lock);
}

static uint32_t fx30_uipc_next_seq(void)
{
    /* Status receipts are sticky.  A module-local counter starting at one can
     * collide with a stale framework receipt (or another DSO using the same
     * helper), producing a false ACK before the CP has handled this request.
     * Keep custom clients in a high sequence namespace and mix in monotonic
     * time plus this DSO's static address; the low counter makes back-to-back
     * sends distinct even on a coarse clock.  This is collision avoidance, not
     * cross-client serialization. */
    struct timespec ts;
    uintptr_t token=(uintptr_t)&fx30_uipc_seq;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    fx30_uipc_seq+=0x9e3779b1u;
    uint32_t mix=(uint32_t)ts.tv_nsec ^ ((uint32_t)ts.tv_sec<<16) ^
                 (uint32_t)token ^ (uint32_t)(token>>16) ^ fx30_uipc_seq;
    return 0x40000000u | (mix & 0x3fffffffu);
}

static PilotStatus fx30_uipc_wait_ack(const PilotCpMemApi *cp, uint32_t seq,
                                      int *ack, uint32_t *cp_res)
{
    uint8_t st[16];
    unsigned waited=0;
    *ack=0; *cp_res=0;
    while (waited<FX30_CP_UIPC_WAIT_US) {
        unsigned step=waited<5000u ? 200u : 1000u;
        fx30_sleep_us(step); waited+=step;
        if (cp->read(FX30_CP_UIPC_STAT_VA,st,sizeof st)==PILOT_STATUS_OK &&
            fx30_get_le32(st)==FX30_CP_UIPC_MAGIC && fx30_get_le32(st+4)==seq) {
            *ack=1;
            *cp_res=fx30_get_le32(st+8);
            return fx30_uipc_map_result(*cp_res);
        }
    }
    return PILOT_STATUS_IO;
}

static PilotStatus fx30_uipc_send_message(const PilotCpMemApi *cp, uint32_t bytes,
                                          void **msg_out, uint32_t *seq_out)
{
    void *msg=NULL;
    uint32_t seq;
    if (!cp || !cp->read || cp->struct_size < offsetof(PilotCpMemApi,write) ||
        !bytes || bytes>4096u) return PILOT_STATUS_INVALID_ARGUMENT;
    if (!fx30_uipc_osal()) return PILOT_STATUS_UNSUPPORTED;
    seq=fx30_uipc_next_seq();
    /* If a sticky receipt already carries this exact high sequence, choose a
     * different one before the message is emitted.  The custom-client lock
     * prevents another helper user from racing in after this check. */
    {
        uint8_t st[16];
        if (cp->read(FX30_CP_UIPC_STAT_VA,st,sizeof st)==PILOT_STATUS_OK &&
            fx30_get_le32(st)==FX30_CP_UIPC_MAGIC && fx30_get_le32(st+4)==seq)
            seq=0x40000000u | ((seq+0x101u)&0x3fffffffu);
    }
    if (fx30_osal_valloc(FX30_CP_UIPC_ROUTE,&msg,bytes,FX30_CP_UIPC_TIMEOUT)!=0 || !msg)
        return PILOT_STATUS_IO;
    if (fx30_osal_set_src) fx30_osal_set_src(msg,FX30_CP_UIPC_ROUTE);
    /* osal_set_msg_src is part of the message ABI; do not blindly erase the
     * allocation after calling it.  Upstream explicitly initializes only the
     * UIPC payload fields, so mirror that layout exactly. */
    ((uint8_t *)msg)[0]=FX30_CP_UIPC_CMD;
    ((uint8_t *)msg)[1]=FX30_CP_UIPC_VER_V4;
    ((uint8_t *)msg)[2]=0;
    ((uint8_t *)msg)[3]=0;
    fx30_put_le32((uint8_t *)msg+4,seq);
    *msg_out=msg;
    *seq_out=seq;
    return PILOT_STATUS_OK;
}

/* Send a packed v4 batch: 8-byte header, then each 6-byte entry header
 * immediately followed by that entry's data.  No padding is inserted. */
static PilotStatus fx30_uipc_send_entries_unlocked(const PilotCpMemApi *cp,
                                          const struct fx30_uipc_entry *entries,
                                          unsigned count, int *ack, uint32_t *cp_res,
                                          uint32_t *seq_out)
{
    void *msg=NULL;
    uint32_t seq=0;
    uint32_t bytes=8;
    PilotStatus rc;
    if (!entries || !count) return PILOT_STATUS_INVALID_ARGUMENT;
    for (unsigned i=0;i<count;i++) {
        if (!entries[i].size || !entries[i].data) return PILOT_STATUS_INVALID_ARGUMENT;
        bytes+=6u+entries[i].size;
        if (bytes>4096u) return PILOT_STATUS_RANGE;
    }
    rc=fx30_uipc_send_message(cp,bytes,&msg,&seq);
    if (rc!=PILOT_STATUS_OK) return rc;
    uint8_t *p=(uint8_t *)msg+8;
    for (unsigned i=0;i<count;i++) {
        fx30_put_le32(p,entries[i].addr);
        fx30_put_le16(p+4,entries[i].size);
        memcpy(p+6,entries[i].data,entries[i].size);
        p+=6u+entries[i].size;
    }
    if (fx30_osal_snd(FX30_CP_UIPC_ROUTE,msg)!=0) {
        (void)fx30_osal_free(FX30_CP_UIPC_ROUTE,msg);
        return PILOT_STATUS_IO;
    }
    if (seq_out) *seq_out=seq;
    return fx30_uipc_wait_ack(cp,seq,ack,cp_res);
}

static PilotStatus fx30_uipc_send_entries(const PilotCpMemApi *cp,
                                          const struct fx30_uipc_entry *entries,
                                          unsigned count, int *ack, uint32_t *cp_res,
                                          uint32_t *seq_out)
{
    int fd=fx30_uipc_lock_clients();
    if (fd<0) return PILOT_STATUS_IO;
    PilotStatus rc=fx30_uipc_send_entries_unlocked(cp,entries,count,ack,cp_res,seq_out);
    fx30_uipc_unlock_clients(fd);
    return rc;
}

/* Upstream's non-mutating capability probe.  The 20-byte size=0 frame is a
 * malformed v4 write by design and must receive PATCH_BAD_WIDTH (7); it never
 * selects a target write entry. */
static PilotStatus fx30_uipc_probe_v4_unlocked(const PilotCpMemApi *cp, int *ack,
                                      uint32_t *cp_res, uint32_t *seq_out)
{
    enum { PROBE_BYTES=20 };
    void *msg=NULL;
    uint32_t seq=0;
    PilotStatus rc=fx30_uipc_send_message(cp,PROBE_BYTES,&msg,&seq);
    if (rc!=PILOT_STATUS_OK) return rc;
    uint8_t *b=(uint8_t *)msg;
    fx30_put_le32(b+8,FX30_CP_UIPC_SELF_END);
    fx30_put_le16(b+12,0);
    b[14]=0; b[15]=0;
    fx30_put_le32(b+16,seq);
    if (fx30_osal_snd(FX30_CP_UIPC_ROUTE,msg)!=0) {
        (void)fx30_osal_free(FX30_CP_UIPC_ROUTE,msg);
        return PILOT_STATUS_IO;
    }
    if (seq_out) *seq_out=seq;
    return fx30_uipc_wait_ack(cp,seq,ack,cp_res);
}

static __attribute__((unused)) PilotStatus fx30_uipc_probe_v4(const PilotCpMemApi *cp, int *ack,
                                      uint32_t *cp_res, uint32_t *seq_out)
{
    int fd=fx30_uipc_lock_clients();
    if (fd<0) return PILOT_STATUS_IO;
    PilotStatus rc=fx30_uipc_probe_v4_unlocked(cp,ack,cp_res,seq_out);
    fx30_uipc_unlock_clients(fd);
    return rc;
}
