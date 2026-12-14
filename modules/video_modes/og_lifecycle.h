#ifndef PILOT_VIDEO_MODES_OG_LIFECYCLE_H
#define PILOT_VIDEO_MODES_OG_LIFECYCLE_H

#ifndef VMOD_EXPERIMENTAL_LCD_REFRESH
#define VMOD_EXPERIMENTAL_LCD_REFRESH 0
#endif

#define VMOD_CAPTURE_STILL 2u
#define VMOD_CAPTURE_MOVIE 3u
#define VMOD_OG_SAMPLE_US 40000u
#define VMOD_OG_STILL_SAMPLES 2u
#define VMOD_OG_MOVIE_SAMPLES 7u

enum vmod_og_action { VMOD_OG_WAIT, VMOD_OG_SUSPEND, VMOD_OG_APPLY };

struct vmod_og_lifecycle {
    unsigned observed;
    unsigned stable;
    unsigned wake_tick;
    unsigned suspend_defer_logged;
};

static inline void vmod_og_reset(struct vmod_og_lifecycle *state) {
    state->observed = state->stable = state->wake_tick = state->suspend_defer_logged = 0;
}

static inline enum vmod_og_action vmod_og_observe(struct vmod_og_lifecycle *state,
        unsigned capture, int applied_og, int selected_og, int same_mode) {
    if (capture != VMOD_CAPTURE_STILL && capture != VMOD_CAPTURE_MOVIE) {
        vmod_og_reset(state);
        return VMOD_OG_WAIT;
    }
    if (capture != state->observed) {
        vmod_og_reset(state);
        state->observed = capture;
    }
    if (state->stable < VMOD_OG_MOVIE_SAMPLES)
        ++state->stable;
    if (capture == VMOD_CAPTURE_STILL && applied_og && state->stable >= VMOD_OG_STILL_SAMPLES)
        return VMOD_OG_WAIT; /* Keep OG resident across Stills; avoid dial-turn teardown races */
    if (capture == VMOD_CAPTURE_MOVIE && state->stable >= VMOD_OG_MOVIE_SAMPLES &&
        !same_mode && (applied_og || selected_og))
        return VMOD_OG_APPLY;
    return VMOD_OG_WAIT;
}

#endif

