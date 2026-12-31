/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
#include <time.h>
static struct fan_osal fan_bus;
/* libfan 6.01: +0x371c updates the selector, +0x3820 the target,
 * +0x4364 the last level sent downstream. None of these measures RPM. */
static const volatile uint32_t *fan_state;
static int find_fan_controller(struct dl_phdr_info *info, size_t size, void *unused)
{
    (void)size; (void)unused;
    if (!info->dlpi_name || strcmp(info->dlpi_name,"/usr/lib/libfan.so")) return 0;
    uintptr_t b=info->dlpi_addr;
    int code=0,data=0;
    for (unsigned i=0;i<info->dlpi_phnum;i++) {
        const ElfW(Phdr) *h=&info->dlpi_phdr[i];
        if (h->p_type!=PT_LOAD || !(h->p_flags&PF_R)) continue;
        if ((h->p_flags&PF_X) && h->p_vaddr<=0x1e08 && h->p_vaddr+h->p_memsz>=0x4368) code=1;
        if ((h->p_flags&PF_W) && h->p_vaddr<=0x16330 && h->p_vaddr+h->p_memsz>=0x16420) data=1;
    }
    if (code && data && *(const uint32_t *)(b+0x1e08)==0x5280d222 &&
        *(const uint32_t *)(b+0x3770)==0xb9041c40 && *(const uint32_t *)(b+0x3820)==0xb9000660 &&
        *(const uint32_t *)(b+0x4364)==0xb90332d4)
        fan_state=(const volatile uint32_t *)(b+0x16330);
    return 1;
}
static int fan_confirmed(int on)
{
    unsigned level=on ? 7u : 0u;
    return fan_state && fan_state[59]==(on ? 2u : 0u) &&
           fan_state[1]==level && fan_state[0]==level;
}
static const PilotModuleLogApi *fan_log;
/* Last controller-confirmed Still state, not a tachometer or Sony policy. */
static int fan_requested;

static const char *fan_request(const struct fan_osal *s, int on)
{
    /* upm.ko +0x23f28: only UPM_TSK_FAN consumes this 8-byte event.
     * Never send SET_BATTERY_OPTION, change global mode or address the motor. */
    const uint32_t route=0x80920915;
    const char *error="Fan state unavailable";
    if (on!=0 && on!=1) return error;
    int mode=fan_bo_get(s,2);
    if (mode!=2) return mode<0 ? error : "Switch to Still mode";
    int policy=fan_bo_get(s,71);
    if (policy<0 || policy>3 || fan_bo_get(s,70)!=0) return error;
    void *msg=NULL;
    if (s->alloc(route,&msg,8,1) || !msg) return "Fan queue unavailable";
    /* Recheck after allocation. Leave any non-normal heat state to Sony. */
    if (fan_bo_get(s,61)!=0 || fan_bo_get(s,2)!=mode) {
        s->release(route,msg);
        return "Mode changed or heat alert";
    }
    /* Movie standby + OFF_IN_REC only inside this message. Unlike MINIMUM,
     * this selects (6,2,0) -> libfan target 7. Off replays Still
     * with the real policy. Both rec and heat were checked as zero. */
    const uint8_t event[8]={1,0,0,0x80,on ? 1 : mode,on ? 3 : policy,0,0};
    memcpy(msg,event,sizeof event);
    if (s->send(route,msg)) {
        s->release(route,msg);
        return "Fan request failed";
    }
    return NULL;
}

static void fan_select(PilotUiOption *o, void *user)
{
    (void)user;
    if (!o) return;
    if (!fan_state) dl_iterate_phdr(find_fan_controller,NULL);
    const char *error=(!fan_state && o->value) ? "Fan controller unavailable" :
                       fan_request(&fan_bus,o->value);
    int wanted=o->value;
    if (!error) {
        for (int i=0;i<20 && !fan_confirmed(wanted);i++)
            nanosleep(&(struct timespec){0,10000000L},NULL);
        if (fan_bo_get(&fan_bus,2)!=2) error="Still mode not confirmed";
        else if (fan_confirmed(wanted)) fan_requested=wanted;
        else {
            if (fan_confirmed(!wanted)) fan_requested=!wanted;
            error="Fan output unconfirmed";
        }
    }
    o->value=fan_requested;
    if (fan_log && fan_log->print) {
        char line[144];
        snprintf(line,sizeof line,"Still Fan request=%d selector=%d target=%d sent=%d result=%s",
            wanted,fan_state ? (int)fan_state[59] : -1,fan_state ? (int)fan_state[1] : -1,
            fan_state ? (int)fan_state[0] : -1,error ? error : "confirmed");
        (void)fan_log->print(fan_log,line);
    }
    (void)pilot_ui_show_text(error ? error : fan_requested ? "Fan controller: 7" :
                             "Fan controller: 0",2500u);
}
static PilotUiOption fan_page[]={
    {.label="Still Fan",.kind=PILOT_UI_OPT_BOOL,.on_change=fan_select},
};
