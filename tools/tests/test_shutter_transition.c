/* cc -std=c11 tools/tests/test_shutter_transition.c -o /tmp/test_transition && /tmp/test_transition */
#include <assert.h>
#include <stddef.h>
#include "../../modules/shutter_angle/shutter_transition.h"

static int busy;
static int calls;

static int owner(uint64_t target)
{
    ++calls;
    return !busy && target == 0x123456789ULL;
}

int main(void)
{
    ShutterTransitionEntry entry = {0xA9B67BFDu, 0, 0};
    assert(shutter_transition_ready(&entry, NULL));
    entry.load = 0x58000050u;
    assert(!shutter_transition_ready(&entry, owner));
    entry.branch = 0xD61F0200u;
    entry.target = 0x123456789ULL;
    assert(!shutter_transition_ready(&entry, NULL));
    assert(calls == 0);
    assert(shutter_transition_ready(&entry, owner));
    busy = 1;
    assert(!shutter_transition_ready(&entry, owner));
    busy = 0;
    ++entry.target;
    assert(!shutter_transition_ready(&entry, owner));
    entry.load = 0;
    assert(!shutter_transition_ready(&entry, owner));
    assert(calls == 3);
}
