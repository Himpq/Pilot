/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
#include "../fx30_burst/pilot_burst.c"
#include <assert.h>

int main(void)
{
    /* Fake the pointer fields read by the FX30 map adapter, never appFw. */
    uintptr_t outer[3]={1,1,0}, item[5]={0}, node[2]={0};
    uint32_t param=APPFW_PARAM_DRIVE, key=APPFW_VALUE_CONTINUOUS;
    _Static_assert(sizeof(uintptr_t)==8,"use a 64-bit host");
    assert(pilot_module_init(NULL)==PILOT_STATUS_INVALID_ARGUMENT);
    assert(patch_bool_node((uintptr_t)outer,key)==0);
    outer[2]=(uintptr_t)item;
    memcpy(item+1,&param,4);
    assert(patch_enum_bool_node((uintptr_t)outer,param,key)==-1);
    item[2]=item[3]=1;
    item[4]=(uintptr_t)node;
    memcpy(node+1,&key,4);
    assert(patch_enum_bool_node((uintptr_t)outer,param,key+1)==0);
    assert(patch_enum_bool_node((uintptr_t)outer,param,key)==1);
    assert(patch_enum_bool_node((uintptr_t)outer,param,key)==2);
    unsigned char *value=(unsigned char *)node+12;
    *value=2;
    assert(patch_enum_bool_node((uintptr_t)outer,param,key)==-2 && *value==2);
    node[0]=(uintptr_t)node;
    assert(patch_enum_bool_node((uintptr_t)outer,param,key+1)==-3);
    puts("OK: burst support map missing, nested, repeated, foreign and cyclic cases");
    return 0;
}
