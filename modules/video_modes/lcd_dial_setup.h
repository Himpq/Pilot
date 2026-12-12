#ifndef PILOT_VIDEO_MODES_LCD_DIAL_SETUP_H
#define PILOT_VIDEO_MODES_LCD_DIAL_SETUP_H

#include <stdint.h>

struct vmod_dial_setup {
    unsigned last_capture;
    unsigned pending;
    unsigned settling;
    uint64_t ready_since_ms;
};

static inline void vmod_dial_observe(struct vmod_dial_setup *s, unsigned capture, unsigned panel) {
    if (capture == 4u || panel == 0u) {
        *s = (struct vmod_dial_setup){0};
        return;
    }
    if ((capture != 2u && capture != 3u) || panel != 1u) {
        s->settling = 0;
        return;
    }
    if (s->last_capture != capture) {
        s->pending = s->last_capture != 0u;
        s->settling = 0;
        s->last_capture = capture;
    }
}

static inline int vmod_dial_due(struct vmod_dial_setup *s, int ready, uint64_t now_ms) {
    if (!s->pending || !ready) {
        s->settling = 0;
        return 0;
    }
    if (!s->settling) {
        s->ready_since_ms = now_ms;
        s->settling = 1;
    }
    return now_ms - s->ready_since_ms >= 250u;
}

#endif
