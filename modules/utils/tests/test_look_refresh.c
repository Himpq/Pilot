/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "pilot_mod_util.h"
#include <assert.h>

static unsigned waits[16], wait_count;
static void record_sleep(uint32_t ms)
{
    assert(wait_count < 16);
    waits[wait_count++] = ms;
}
#define pm_sleep_ms record_sleep
#include "../pilot_utils.c"
#undef pm_sleep_ms

static unsigned calls, epoch, suspend_after;
static Fl23Request responses[2];
static unsigned steps[16], changed_slots;

static void reset(void)
{
    calls = wait_count = 0;
    suspend_after = UINT32_MAX;
    responses[0] = responses[1] = FL23_SENT;
}

int fl23_set_slots(const PilotApi *api, int c5, int c6, char *detail, size_t cap)
{
    (void)api;
    assert(c5 >= 0 && c5 < 2 && c6 >= 0 && c6 < 2);
    snprintf(detail, cap, "applied");
    return 1;
}

const char *const *fl23_get_choice_labels(void)
{
    static const char *const labels[] = {"OFF", "FL2"};
    return labels;
}

Fl23Request fl23_send_color(Fl23Color *color, int target)
{
    assert(calls < 16);
    changed_slots = color->changed5 | (color->changed6 << 1);
    steps[calls++] = target;
    if (target) assert(color->ids[0] != 0);
    Fl23Request status = responses[target];
    if (status == FL23_SENT) color->ids[target] = calls;
    return status;
}

size_t fl23_get_choice_count(void) { return 2; }

static uint32_t test_epoch(const PilotPmHub *hub)
{
    (void)hub;
    return epoch;
}

static int interrupted(const PilotPmHub *hub, uint32_t expected)
{
    (void)hub;
    return (expected && expected != epoch) || calls >= suspend_after;
}

int fl23_resume_reapply(const PilotApi *api, int c5, int c6, int settled,
                        char *detail, size_t cap)
{
    (void)api;
    assert(c5 == 1 && !c6 && settled);
    snprintf(detail, cap, "cp_intact");
    return 1;
}

int main(void)
{
    PilotPmHub hub = {.magic = PILOT_PM_HUB_MAGIC, .epoch = test_epoch,
                      .is_interrupted = interrupted};
    g_pm_hub = &hub;
    reset();
    refresh_look("boot", &hub, 0, 1, 1);
    assert(calls == 2 && steps[0] == 0 && steps[1] == 1 && changed_slots == 3);
    assert(wait_count == 1 && waits[0] == 20);

    epoch = 1;
    reset();
    refresh_look("boot", &hub, 0, 1, 1);
    assert(!calls);
    g_desired.c5_look = 1;
    PilotPmResumeInfo info = {.hub = &hub, .epoch = 1, .ap_ready = 1,
                              .cp_ready = 1, .settled_ms = 200};
    on_pm_resume(&info, NULL);
    assert(calls == 2 && !steps[0] && steps[1] && changed_slots == 1);
    assert(wait_count == 1 && waits[0] == 20 && g_applied.c5_look == 1);

    reset();
    handle_menu_looks(1, 1);
    assert(calls == 2 && !steps[0] && steps[1] && changed_slots == 2);
    assert(wait_count == 1 && waits[0] == 20);
    reset();
    handle_menu_looks(0, 0);
    assert(calls == 2 && changed_slots == 3);

    reset();
    suspend_after = 1;
    on_pm_resume(&info, NULL);
    assert(calls == 1 && !steps[0] && wait_count == 1 && waits[0] == 20);

    reset();
    responses[0] = FL23_FW_MISMATCH;
    on_pm_resume(&info, NULL);
    assert(calls == 1 && !wait_count);
    reset();
    responses[0] = FL23_BUSY;
    on_pm_resume(&info, NULL);
    assert(calls == 6 && wait_count == 5 && waits[0] == 40);
    reset();
    responses[1] = FL23_BUSY;
    on_pm_resume(&info, NULL);
    assert(calls == 7 && !steps[0] && waits[0] == 20);
    for (unsigned i = 1; i < calls; ++i) assert(steps[i]);
    return 0;
}
