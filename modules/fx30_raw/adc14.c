/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
/* FX30 6.01 ADC14 selector table, ported from the RAMFX formal line.
 * Enum table, not a measurement of ADC bit depth. Verify-before-write;
 * mixed tables are refused outright; a failed transfer may have landed,
 * so nothing is ever blindly retried or rolled back.
 *
 * RAW backend API (linked directly into pilot_raw.so):
 *   int pilot_adc14_probe(void)         state 0..3 or negative
 *   int pilot_adc14_change(unsigned)    mode 3 = restore stock, 4 = force A000
 * Modes 1/2 (control/candidate matrix writes) are not part of the formal
 * user surface; they remain reachable only through the exported function. */
#define _GNU_SOURCE
#include "pilot.h"
#include "../fx30_common/cp_uipc_tx.h"
#include <dlfcn.h>
#include <pthread.h>
#include <string.h>
#include <stddef.h>
#include <time.h>

#if defined(__aarch64__) && defined(__GLIBC__)
__asm__(".symver dlsym,dlsym@GLIBC_2.17");
#endif

static const PilotCpMemApi *cp;
#include "adc14_read.h"
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static int read_stable(uint32_t addr,unsigned char *out,unsigned len)
{
    return adc_stable_read(cp,addr,out,len);
}

/* matrix table transaction: modes 1..3, exact ramfx semantics.
 * target = mode1->3 (A100 control), mode2->0 (A000 candidate), mode3->1 (stock). */
static int matrix_transaction(unsigned mode)
{
    unsigned char before[64], after[64], actual[64];
    if (mode < 1 || mode > 3) return -1;
    if (read_stable(ADC_ADDR, before, 64)) return -2;
    int state = decode(before);
    if (state < 0) return state;
    if (state == 2) return -5;               /* mixed: always refused */
    int target = mode == 1 ? 3 : mode == 2 ? 0 : 1;
    if (state == target) return target;
    if (state != 1 && target != 1) return -6; /* only via stock */
    memcpy(after, before, sizeof after);
    after[5] = (unsigned char)(0xa0 + (target >> 1));
    after[9] = (unsigned char)(0xa0 + (target & 1));
    if (!cp || !cp->patch || cp->patch(ADC_ADDR, before, after, 64) != PILOT_STATUS_OK) return -7;
    if (read_stable(ADC_ADDR, actual, 64) || memcmp(actual, after, 64)) return -7;
    return target;
}

static int selector_mode(void) { return adc_selector_snapshot(cp); }

int raw_adc_live(void)
{
    pthread_mutex_lock(&g_lock);
    int mode=selector_mode();
    pthread_mutex_unlock(&g_lock);
    return mode;
}

/* Send both selector bytes as two entries in one UIPC v4 batch.  The CP
 * handler validates all entries, then performs the write pass with CPSID I
 * and one cache-maintenance sequence.  Splitting these sites into separate
 * patch calls leaves a milliseconds-long mixed sync/async selector window. */
static PilotStatus send_selector_batch(const unsigned char next[8], int *ack,
                                       uint32_t *cp_res)
{
    const unsigned char first[2]={next[2],next[3]};
    const unsigned char second[2]={next[6],next[7]};
    const struct fx30_uipc_entry entries[]={
        {SEL_ADDR[0]+2,2,first},
        {SEL_ADDR[1]+2,2,second},
    };
    return fx30_uipc_send_entries(cp,entries,2,ack,cp_res,NULL);
}

/* -7: failed but verified restored. -8: uncertain; no automatic retry.
 * -9: no write was attempted because the running CP lacks a verified UIPC bridge. */
static int change_locked(unsigned mode, const char **stage, int *site, int *status)
{
    if (mode==1 || mode==2) return matrix_transaction(mode);
    if (mode!=3 && mode!=4) return -1;
    *stage="precheck";
    int before=selector_mode();
    if (before<0) return before;
    if ((unsigned)before==mode) return 1;
    int uipc=fx30_cp_uipc_probe_runtime(cp);
    if (uipc!=FX30_CP_UIPC_READY) {
        *site=-1;
        *status=0;
        *stage=uipc==FX30_CP_UIPC_STOCK ? "uipc-stock" :
                uipc==FX30_CP_UIPC_HOOK_ONLY ? "uipc-hook-only" :
                uipc==FX30_CP_UIPC_HANDLER_ONLY ? "uipc-handler-only" :
                uipc==FX30_CP_UIPC_FOREIGN ? "uipc-foreign" : "uipc-read-error";
        return -9;
    }
    const unsigned char *next=mode==3 ? SEL_STOCK : SEL_A000;
    int ack=0;
    uint32_t cp_res=0;
    *site=-1;
    *stage="batch-patch";
    *status=send_selector_batch(next,&ack,&cp_res);
    int now=selector_mode();
    if (*status==PILOT_STATUS_OK && ack && now==(int)mode) {
        *stage="final-check";
        return 1;
    }
    if (*status==PILOT_STATUS_UNSUPPORTED && !ack) {
        *stage="uipc-osal";
        return -9;
    }
    *stage="final-check";
    if (now==before && !ack) return -7;
    if (now==before && ack && *status!=PILOT_STATUS_OK) return -7;
    return -8;
}

int raw_adc_change_report(unsigned mode, const char **stage, int *site, int *status)
{
    *stage="request"; *site=-1; *status=0;
    pthread_mutex_lock(&g_lock);
    int rc=change_locked(mode,stage,site,status);
    pthread_mutex_unlock(&g_lock);
    return rc;
}

__attribute__((visibility("default")))
int pilot_adc14_change(unsigned mode)
{
    const char *stage; int site,status;
    return raw_adc_change_report(mode,&stage,&site,&status);
}

__attribute__((visibility("default")))
int pilot_adc14_probe(void)
{
    unsigned char data[64];
    pthread_mutex_lock(&g_lock);
    int rc = read_stable(ADC_ADDR, data, 64);
    if (!rc) rc = decode(data);
    pthread_mutex_unlock(&g_lock);
    return rc;
}

PilotStatus raw_adc_init(const PilotApi *api)
{
    PilotStatus result=PILOT_STATUS_OK;
    if (!api || api->abi_version != PILOT_ABI_VERSION || api->struct_size < sizeof(*api))
        result=PILOT_STATUS_INVALID_ARGUMENT;
    else if (!(api->feature_flags & PILOT_FEATURE_CP_MEMORY) || !api->cp_mem ||
             api->cp_mem->struct_size < offsetof(PilotCpMemApi, write_async) ||
             !api->cp_mem->read || !api->cp_mem->patch)
        result=PILOT_STATUS_UNSUPPORTED;
    pthread_mutex_lock(&g_lock);
    cp = result==PILOT_STATUS_OK ? api->cp_mem : NULL;
    pthread_mutex_unlock(&g_lock);
    return result;
}
