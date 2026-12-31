/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
#define _GNU_SOURCE
#include "../fx30_common/app_base.h"
#include "../fx30_common/fx30_abi.h"
PILOT_DECLARE_MODULE_MODEL();

/* FX30 6.01: the native 0x603 picker already contains four rows.
 * Only expose 0xa00. Never call the setter, replace Sony's inhibit callback,
 * alter thermal limits, or persist a policy when loading the module. */
#define FAN_PARENT 0x432a888u
#define FAN_ROWS   0x432c0d0u
#define FAN_GATE   (FAN_ROWS + 3u * 0x98u + 0x22u)
static int match(const PilotApi *api, uintptr_t address, uint64_t value, size_t len)
{
    uint64_t actual=0;
    return api->memory_read(address,&actual,len)==PILOT_STATUS_OK && actual==value;
}
static PilotStatus expose_fan(const PilotApi *api, uintptr_t base)
{
    const uintptr_t parent=base+FAN_PARENT, gate=base+FAN_GATE;
    const uint8_t zero=0, one=1;
    if (!match(api,parent+0x54,4,4) || !match(api,parent+0x58,base+FAN_ROWS,8) ||
        !match(api,parent+0x64,0x603,4) || !match(api,parent+0x78,base+0x1dfdf6c,8) ||
        !match(api,parent+0x88,base+0x1e4f048,8)) return PILOT_STATUS_UNSUPPORTED;
    for (unsigned i=0;i<4;i++) {
        uintptr_t row=base+FAN_ROWS+i*0x98u;
        if (!match(api,row,0x9fd+i,4) || !match(api,row+0x40,i,4) ||
            !match(api,row+0x44,0x603,4) || !match(api,row+0x38,base+0x1e34708,8) ||
            !match(api,row+0x78,base+0x1dfdf34-i*0x38u,8) ||
            (i<3 && !match(api,row+0x22,1,1))) return PILOT_STATUS_UNSUPPORTED;
    }
    if (!match(api,gate-0x22+4,0x21c6811,4)) return PILOT_STATUS_UNSUPPORTED;
    uint8_t state;
    if (api->memory_read(gate,&state,1)!=PILOT_STATUS_OK) return PILOT_STATUS_SYSTEM;
    if (state==1) return PILOT_STATUS_OK;
    if (state!=0) return PILOT_STATUS_CONFLICT;
    PilotStatus rc=api->memory_patch(gate,&zero,&one,1);
    if (rc!=PILOT_STATUS_OK) return rc;
    if (match(api,gate,1,1)) return PILOT_STATUS_OK;
    if (api->memory_patch(gate,&one,&zero,1)!=PILOT_STATUS_OK || !match(api,gate,0,1))
        return PILOT_STATUS_CONFLICT;
    return PILOT_STATUS_SYSTEM;
}
#include "pilot_ui.h"
#include "upm_read.h"
#include "cooling.inc"
static const struct fx_anchor funcs[]={{0x1dfdf6c,0x47464a80},{0x1e4f048,0x139c2461}};

__attribute__((visibility("default"))) PilotStatus pilot_module_init(const PilotApi *api)
{
    if (!api || api->abi_version<PILOT_ABI_VERSION || api->struct_size<sizeof(*api))
        return PILOT_STATUS_INVALID_ARGUMENT;
    uintptr_t base=0;
    dl_iterate_phdr(find_app,&base);

    if (!api->memory_patch || !fx_check_anchors(api,base,funcs,2)) return PILOT_STATUS_UNSUPPORTED;
    PilotStatus rc=expose_fan(api,base);
    if (api->mlog && api->mlog->print) (void)api->mlog->print(api->mlog,
        rc==PILOT_STATUS_OK ? "fan: native Always Off visible; policy unchanged" : "fan: native gate failed");
    if (rc!=PILOT_STATUS_OK) return rc;
    /* Native menu visibility does not depend on the optional Still backend. */
    if (!fan_upm_matches() || !fan_bind_osal(&fan_bus)) return PILOT_STATUS_OK;
    fan_log=api->mlog;
    rc=pilot_ui_register_options("pilot_fan.so",fan_page,1);
    /* Preserve the existing native picker on installations without Pilot UI. */
    return rc==PILOT_STATUS_NOT_FOUND ? PILOT_STATUS_OK : rc;
}
