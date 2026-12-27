#include <assert.h>
#include "../wake_guard.h"

int main(void) {
    struct vmod_wake_gate g = {0};

    /* Without a PM resume yet, stock CP must still stay continuously idle for VMOD_WAKE_STABLE_MS. */
    assert(!vmod_wake_gate_observe(&g, 1000u, 0, 0, 0u, 1, 1));
    assert(!vmod_wake_gate_observe(&g, 1000u + VMOD_WAKE_STABLE_MS - 1u, 0, 0, 0u, 1, 1));
    assert(vmod_wake_gate_observe(&g, 1000u + VMOD_WAKE_STABLE_MS, 0, 0, 0u, 1, 1));

    /* A transient drop in idle_movie (e.g. dial flip / pending seq) resets stability streak. */
    assert(!vmod_wake_gate_observe(&g, 2000u, 0, 0, 0u, 0, 1));
    assert(!vmod_wake_gate_observe(&g, 2250u, 0, 0, 0u, 1, 1));
    assert(!vmod_wake_gate_observe(&g, 2250u + VMOD_WAKE_STABLE_MS - 1u, 0, 0, 0u, 1, 1));
    assert(vmod_wake_gate_observe(&g, 2250u + VMOD_WAKE_STABLE_MS, 0, 0, 0u, 1, 1));

    /* Suspend always blocks and clears any accumulated streak. */
    assert(!vmod_wake_gate_observe(&g, 3500u, 1, 0, 0u, 1, 1));
    assert(!vmod_wake_gate_observe(&g, 3600u, 0, 0, 0u, 1, 1));
    assert(!vmod_wake_gate_observe(&g, 3600u + VMOD_WAKE_STABLE_MS - 1u, 0, 0, 0u, 1, 1));
    assert(vmod_wake_gate_observe(&g, 3600u + VMOD_WAKE_STABLE_MS, 0, 0, 0u, 1, 1));

    /* After PM resume at t=5000, wait full VMOD_PM_RESUME_SETTLE_MS before starting stability timer. */
    vmod_wake_gate_reset(&g);
    assert(!vmod_wake_gate_observe(&g, 5000u, 0, 1, 5000u, 1, 1));
    assert(!vmod_wake_gate_observe(&g, 5000u + VMOD_PM_RESUME_SETTLE_MS - 1u, 0, 1, 5000u, 1, 1));
    uint64_t t_settled = 5000u + VMOD_PM_RESUME_SETTLE_MS;
    assert(!vmod_wake_gate_observe(&g, t_settled, 0, 1, 5000u, 1, 1));
    assert(!vmod_wake_gate_observe(&g, t_settled + VMOD_WAKE_STABLE_MS - 1u, 0, 1, 5000u, 1, 1));
    assert(vmod_wake_gate_observe(&g, t_settled + VMOD_WAKE_STABLE_MS, 0, 1, 5000u, 1, 1));

    /* Defer backoff blocks retries until cooldown expires, then requires stability again. */
    vmod_wake_gate_defer(&g, 9000u, VMOD_WAKE_RETRY_BACKOFF_MS);
    assert(!vmod_wake_gate_observe(&g, 9000u + VMOD_WAKE_RETRY_BACKOFF_MS - 1u, 0, 0, 0u, 1, 1));
    uint64_t t_cool = 9000u + VMOD_WAKE_RETRY_BACKOFF_MS;
    assert(!vmod_wake_gate_observe(&g, t_cool, 0, 0, 0u, 1, 1));
    assert(!vmod_wake_gate_observe(&g, t_cool + VMOD_WAKE_STABLE_MS - 1u, 0, 0, 0u, 1, 1));
    assert(vmod_wake_gate_observe(&g, t_cool + VMOD_WAKE_STABLE_MS, 0, 0, 0u, 1, 1));

    /* Non-stock CP resets streak. */
    assert(!vmod_wake_gate_observe(&g, 12000u, 0, 0, 0u, 1, 0));
    assert(!vmod_wake_gate_observe(&g, 12100u, 0, 0, 0u, 1, 1));
    assert(!vmod_wake_gate_observe(&g, 12100u + VMOD_WAKE_STABLE_MS - 1u, 0, 0, 0u, 1, 1));
    assert(vmod_wake_gate_observe(&g, 12100u + VMOD_WAKE_STABLE_MS, 0, 0, 0u, 1, 1));

    /* If now_ms < resume_ms (unexpected ordering), wait safely. */
    assert(!vmod_wake_resume_settled(1, 20000u, 19999u));
    return 0;
}
