// SPDX-License-Identifier: GPL-3.0-only
// Test-card only. Keep saved parameters untouched.
static void sweep_panel(void)
{
    static const int mixed[][PARAMS] = {
        {7,-7,7,-7,7,7,-7,7}, {-7,7,-7,7,-7,-7,7,-7},
        {7,7,7,7,7,7,7,7}, {-7,-7,-7,-7,-7,-7,-7,-7}
    };
    const PilotCpMemApi *cp = pilot->cp_mem;
    if (session.active || session.recovery) return;
    const int restore = 2*PARAMS + (int)(sizeof mixed / sizeof mixed[0]);
    for (int i = 0; i <= restore; ++i) {
        int p[PARAMS] = {0};
        if (i < 2*PARAMS) p[i/2] = (i%2) ? 7 : -7;
        else if (i < restore) memcpy(p, mixed[i-2*PARAMS], sizeof p);
        int rc = preview(p);
        uint32_t dirty = ~0u;
        int match = rc && refresh_idle(cp) && word(cp, REFRESH, &dirty) && !dirty;
        char text[144];
        snprintf(text, sizeof text, "LCD sweep=%d p=%d,%d,%d,%d,%d,%d,%d,%d rc=%d dirty=%u match=%d",
                 i+1,p[0],p[1],p[2],p[3],p[4],p[5],p[6],p[7],rc,dirty,match);
        pm_emit_log(pilot, text);
        if (!match) {
            if (session.active || session.recovery) disable_display(cp);
            return;
        }
        pm_sleep_ms(1800);
    }
}
