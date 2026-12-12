#include <assert.h>
#include <string.h>
#include "pilot.h"
#include "../video_nr.h"

static uint8_t image[3][24];
static int writes, lost_ack;
static int index_of(uint64_t a) {
    for (int i=0;i<3;i++) if (nr_sites[i].address == a) return i;
    assert(0);
    return -1;
}
static PilotStatus read_nr(uint64_t a, void *out, size_t n) {
    assert(n == 24);
    memcpy(out, image[index_of(a)], n);
    return 0;
}
static PilotStatus patch_nr(uint64_t a, const void *old, const void *next, size_t n) {
    int i = index_of(a);
    assert(n == 24 && !memcmp(old, image[i], n));
    memcpy(image[i], next, n);
    writes++;
    if (lost_ack) {
        lost_ack = 0;
        return PILOT_STATUS_IO;
    }
    return 0;
}
int main(void) {
    PilotCpMemApi cp = {.read=read_nr, .patch=patch_nr};
    struct nr_state state = {0};
    for (int i=0;i<3;i++) memcpy(image[i], nr_sites[i].stock, 24);
    for (int from=0;from<4;from++) for (int to=0;to<4;to++) {
        assert(!nr_sync(&cp, from, &state));
        assert(!nr_sync(&cp, to, &state) && nr_active(&state)==to);
        int count = writes;
        assert(!nr_sync(&cp, to, &state) && writes==count);
        for (int i=0;i<3;i++) for (int j=0;j<24;j++) {
            const struct nr_site *s = &nr_sites[i];
            int changed = (to & (i ? NR_SPACE : NR_TIME)) && j == s->offset;
            assert(image[i][j] == (changed ? s->replacement : s->stock[j]));
        }
    }
    assert(!nr_sync(&cp, 0, &state));
    image[2][0] ^= 1;
    assert(nr_sync(&cp, 3, &state)==PILOT_STATUS_CONFLICT);
    assert(!nr_active(&state) && !memcmp(image[1], nr_sites[1].stock, 24));
    image[2][0] ^= 1;
    lost_ack=1;
    assert(nr_sync(&cp, 2, &state)==PILOT_STATUS_IO && !nr_active(&state));
    assert(!nr_sync(&cp, 3, &state));
    memcpy(image[1], nr_sites[1].stock, 24);
    assert(!nr_sync(&cp, 3, &state) && image[1][8]==0xff);
    assert(!nr_sync(&cp, 0, &state));
    for (int i=0;i<3;i++) assert(!memcmp(image[i], nr_sites[i].stock, 24));
}
