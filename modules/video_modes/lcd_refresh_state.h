#ifndef PILOT_VMOD_LCD_REFRESH_STATE_H
#define PILOT_VMOD_LCD_REFRESH_STATE_H

#include <stdint.h>

#define VMOD_LCD_MAX_ATTEMPTS 12u

/* Worker-owned. Retired and confirmed differ when a burst is abandoned. */
struct vmod_lcd_refresh_state {
    uint32_t retired;
    uint32_t confirmed;
    unsigned failures;
};

static inline int vmod_lcd_pending(const struct vmod_lcd_refresh_state *state,
                                   uint32_t event) {
    return event != state->retired;
}

static inline void vmod_lcd_cancel(struct vmod_lcd_refresh_state *state,
                                   uint32_t event) {
    state->retired = event;
    state->failures = 0;
}

static inline void vmod_lcd_confirm(struct vmod_lcd_refresh_state *state,
                                    uint32_t event) {
    state->confirmed = event;
    vmod_lcd_cancel(state, event);
}

/* Keep a finite budget even if fresh events arrive while the panel is busy.
 * Exhaustion retires only the attempted generation, never a newer event. */
static inline int vmod_lcd_defer(struct vmod_lcd_refresh_state *state,
                                 uint32_t event) {
    if (++state->failures < VMOD_LCD_MAX_ATTEMPTS)
        return 1;
    vmod_lcd_cancel(state, event);
    return 0;
}

#endif

