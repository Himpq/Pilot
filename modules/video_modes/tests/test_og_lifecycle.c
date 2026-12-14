#include <assert.h>
#include "../og_lifecycle.h"

int main(void) {
    struct vmod_og_lifecycle s = {0};
    /* Saved OG cold-boot: native photo stays Stock, then native Movie starts. */
    for (unsigned i = 0; i < 10; ++i)
        assert(vmod_og_observe(&s, VMOD_CAPTURE_STILL, 0, 1, 0) == VMOD_OG_WAIT);
    for (unsigned i = 1; i < VMOD_OG_MOVIE_SAMPLES; ++i)
        assert(vmod_og_observe(&s, VMOD_CAPTURE_MOVIE, 0, 1, 0) == VMOD_OG_WAIT);
    assert(vmod_og_observe(&s, VMOD_CAPTURE_MOVIE, 0, 1, 0) == VMOD_OG_APPLY);
    assert(vmod_og_observe(&s, VMOD_CAPTURE_MOVIE, 1, 1, 1) == VMOD_OG_WAIT);

    /* Busy native transition breaks stability; Stills keeps OG resident (no suspend). */
    assert(vmod_og_observe(&s, 0, 1, 1, 1) == VMOD_OG_WAIT);
    assert(vmod_og_observe(&s, VMOD_CAPTURE_STILL, 1, 1, 1) == VMOD_OG_WAIT);
    assert(vmod_og_observe(&s, 4, 1, 1, 1) == VMOD_OG_WAIT);
    assert(vmod_og_observe(&s, VMOD_CAPTURE_STILL, 1, 1, 1) == VMOD_OG_WAIT);
    assert(vmod_og_observe(&s, VMOD_CAPTURE_STILL, 1, 1, 1) == VMOD_OG_WAIT);
    assert(vmod_og_observe(&s, VMOD_CAPTURE_STILL, 0, 1, 0) == VMOD_OG_WAIT);

    /* Photo exit/re-entry in Stock must not act until Movie has settled again. */
    for (unsigned i = 1; i < VMOD_OG_MOVIE_SAMPLES; ++i)
        assert(vmod_og_observe(&s, VMOD_CAPTURE_MOVIE, 0, 1, 0) == VMOD_OG_WAIT);
    assert(vmod_og_observe(&s, 0, 0, 1, 0) == VMOD_OG_WAIT);
    for (unsigned i = 1; i < VMOD_OG_MOVIE_SAMPLES; ++i)
        assert(vmod_og_observe(&s, VMOD_CAPTURE_MOVIE, 0, 1, 0) == VMOD_OG_WAIT);
    assert(vmod_og_observe(&s, VMOD_CAPTURE_MOVIE, 0, 1, 0) == VMOD_OG_APPLY);

    /* With no OG selection or activation the lifecycle must not switch anything. */
    for (unsigned i = 0; i < 10; ++i)
        assert(vmod_og_observe(&s, VMOD_CAPTURE_MOVIE, 0, 0, 1) == VMOD_OG_WAIT);
    return 0;
}

