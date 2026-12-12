#ifndef PILOT_VIDEO_MODES_SQ_GUARD_H
#define PILOT_VIDEO_MODES_SQ_GUARD_H

#include <stdint.h>

/* Safe sysmodes: 2=REC_STILL, 3=REC_MOVIE, 4=PLAY_STILL, 5=PLAY_MOVIE.
 * On A6700 FW 2.00, S&Q and Time-lapse run with sysmode=3 (REC_MOVIE) while
 * model::exposure_mode (BSS 0x8D3DE48, getter 0x2F82748) distinguishes them:
 *   0..11 = STILL, 12..16 & 27 = MOVIE,
 *   17..21 & 28 = S&Q, 22..26 & 29 = TIMELAPSE.
 *
 * Non-capture sysmodes (e.g. 0 during power-off/STR/early boot) must NOT be
 * conflated with S&Q: they may temporarily suspend active patches, but must
 * never overwrite g_desired_mode or config.txt. */

enum vmod_mode_guard {
    VMOD_GUARD_SAFE = 0,
    VMOD_GUARD_TRANSIENT = 1,
    VMOD_GUARD_SQ_TL = 2
};

static inline int vmod_is_foreign_sysmode(uint32_t sm) {
    return sm != 2u && sm != 3u && sm != 4u && sm != 5u;
}

static inline int vmod_is_sq_or_tl_exposure_mode(uint32_t em) {
    return (em >= 17u && em <= 26u) || em == 28u || em == 29u;
}

static inline enum vmod_mode_guard vmod_classify_context(uint32_t sm, uint32_t em) {
    if (vmod_is_sq_or_tl_exposure_mode(em))
        return VMOD_GUARD_SQ_TL;
    if (vmod_is_foreign_sysmode(sm))
        return VMOD_GUARD_TRANSIENT;
    return VMOD_GUARD_SAFE;
}

static inline int vmod_guard_permits_revert_config(enum vmod_mode_guard guard) {
    return guard == VMOD_GUARD_SQ_TL;
}

static inline int vmod_guard_needs_unpatch(enum vmod_mode_guard guard) {
    /* Only confirmed S&Q / Time-lapse needs synchronous unpatch in the sysmode
     * hook. Power-off / STR transitions (sm=0) must NOT run 400+ CP writes or
     * race with service_og_lifecycle during shutdown; wake recovery handles
     * re-applying after CP reboots. */
    return guard == VMOD_GUARD_SQ_TL;
}

#endif
