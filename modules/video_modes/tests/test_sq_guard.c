#include <assert.h>
#include <stdio.h>
#include "../sq_guard.h"

int main(void) {
    /* Normal capture and playback modes are safe. */
    assert(vmod_classify_context(2u, 0u) == VMOD_GUARD_SAFE);
    assert(vmod_classify_context(3u, 12u) == VMOD_GUARD_SAFE);
    assert(vmod_classify_context(3u, 16u) == VMOD_GUARD_SAFE);
    assert(vmod_classify_context(3u, 27u) == VMOD_GUARD_SAFE);
    assert(vmod_classify_context(4u, 12u) == VMOD_GUARD_SAFE);
    assert(vmod_classify_context(5u, 12u) == VMOD_GUARD_SAFE);
    assert(!vmod_guard_needs_unpatch(VMOD_GUARD_SAFE));
    assert(!vmod_guard_permits_revert_config(VMOD_GUARD_SAFE));

    /* Power-off / STR / early boot sysmodes are transient: never unpatch in
     * the shutdown hook (would race with shutdown/OG lifecycle) and never
     * overwrite g_desired_mode or config.txt (#37). */
    assert(vmod_classify_context(0u, 12u) == VMOD_GUARD_TRANSIENT);
    assert(vmod_classify_context(0u, 0u) == VMOD_GUARD_TRANSIENT);
    assert(vmod_classify_context(1u, 12u) == VMOD_GUARD_TRANSIENT);
    assert(vmod_classify_context(6u, 12u) == VMOD_GUARD_TRANSIENT);
    assert(!vmod_guard_needs_unpatch(VMOD_GUARD_TRANSIENT));
    assert(!vmod_guard_permits_revert_config(VMOD_GUARD_TRANSIENT));

    /* S&Q (17..21, 28) and Time-lapse (22..26, 29) require permanent Stock revert. */
    for (uint32_t em = 17u; em <= 26u; ++em) {
        assert(vmod_classify_context(3u, em) == VMOD_GUARD_SQ_TL);
        assert(vmod_classify_context(0u, em) == VMOD_GUARD_SQ_TL);
    }
    assert(vmod_classify_context(3u, 28u) == VMOD_GUARD_SQ_TL);
    assert(vmod_classify_context(3u, 29u) == VMOD_GUARD_SQ_TL);
    assert(vmod_guard_needs_unpatch(VMOD_GUARD_SQ_TL));
    assert(vmod_guard_permits_revert_config(VMOD_GUARD_SQ_TL));

    puts("test_sq_guard OK");
    return 0;
}
