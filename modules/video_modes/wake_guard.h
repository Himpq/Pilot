#ifndef PILOT_VIDEO_MODES_WAKE_GUARD_H
#define PILOT_VIDEO_MODES_WAKE_GUARD_H

#include <stdint.h>

#define VMOD_PM_RESUME_SETTLE_MS   1800u
#define VMOD_WAKE_STABLE_MS         800u
#define VMOD_WAKE_RETRY_BACKOFF_MS 1500u

struct vmod_wake_gate {
    uint64_t stock_since_ms;
    uint64_t cooldown_until_ms;
};

static inline void vmod_wake_gate_reset(struct vmod_wake_gate *g) {
    if (!g) return;
    g->stock_since_ms = 0u;
}

static inline void vmod_wake_gate_defer(struct vmod_wake_gate *g,
                                        uint64_t now_ms,
                                        uint64_t backoff_ms) {
    if (!g) return;
    g->stock_since_ms = 0u;
    g->cooldown_until_ms = now_ms + backoff_ms;
}

static inline int vmod_wake_resume_settled(int has_resume,
                                           uint64_t resume_ms,
                                           uint64_t now_ms) {
    if (!has_resume)
        return 1;
    if (now_ms < resume_ms)
        return 0;
    return (now_ms - resume_ms) >= VMOD_PM_RESUME_SETTLE_MS;
}

static inline int vmod_wake_gate_observe(struct vmod_wake_gate *g,
                                         uint64_t now_ms,
                                         int suspending,
                                         int has_resume,
                                         uint64_t resume_ms,
                                         int idle_movie,
                                         int cp_stock) {
    if (!g || suspending || !idle_movie || !cp_stock ||
        now_ms < g->cooldown_until_ms ||
        !vmod_wake_resume_settled(has_resume, resume_ms, now_ms)) {
        vmod_wake_gate_reset(g);
        return 0;
    }
    if (g->stock_since_ms == 0u || now_ms < g->stock_since_ms) {
        g->stock_since_ms = now_ms ? now_ms : 1u;
        return 0;
    }
    return (now_ms - g->stock_since_ms) >= VMOD_WAKE_STABLE_MS;
}

#endif
