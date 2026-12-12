#ifndef VMOD_VIDEO_NR_H
#define VMOD_VIDEO_NR_H

enum { NR_TIME = 1, NR_SPACE = 2 };
struct nr_site {
    uint32_t address;
    uint8_t offset, replacement;
    uint8_t stock[24];
};
static const struct nr_site nr_sites[] = {
    /* CamNrv D840 store uses the zeroed r3 instead of r0. */
    {0x76ce00, 14, 0x8b, {
        0x06,0xe0,0x00,0x23,0x13,0x60,0x4d,0xf6,0x40,0x02,0x90,0xf8,
        0x24,0x00,0x88,0x50,0x01,0x20,0xc1,0xf8,0x10,0x09,0x70,0x47}},
    /* CAMNRS CalcParam: both outcomes enter the native clear path at 380d9a. */
    {0x380d90, 8, 0xff, {
        0x39,0x20,0x99,0xf8,0x8a,0x01,0x01,0x28,0x05,0xd1,0x00,0x20,
        0x70,0x82,0xc6,0xe9,0x00,0x00,0xb0,0x60,0xf1,0xe0,0x99,0xf8}},
    /* IsCamNrsDisabled: ORR instead of AND for valid CamNrOnOff values. */
    {0x382710, 8, 0x41, {
        0x1a,0xf8,0x00,0x10,0x03,0x29,0x02,0xd2,0x01,0xf0,0x01,0x00,
        0x04,0xe0,0x0f,0xf6,0x40,0x40,0xa6,0xf3,0x47,0xf0,0x00,0x20}},
};

static PilotStatus nr_site_sync(const PilotCpMemApi *cp, const struct nr_site *site,
                                int off, int *owned) {
    if (!cp || !cp->read || !cp->patch) return PILOT_STATUS_UNSUPPORTED;
    uint8_t actual[sizeof site->stock], target[sizeof site->stock];
    memcpy(target, site->stock, sizeof target);
    target[site->offset] = site->replacement;
    PilotStatus rc = cp->read(site->address, actual, sizeof actual);
    if (rc) return rc;
    if (!memcmp(actual, site->stock, sizeof actual)) {
        *owned = 0;
        if (!off) return PILOT_STATUS_OK;
    } else if (!*owned || memcmp(actual, target, sizeof actual)) {
        return PILOT_STATUS_CONFLICT;
    } else if (off) {
        return PILOT_STATUS_OK;
    }
    const uint8_t *next = off ? target : site->stock;
    rc = cp->patch(site->address, actual, next, sizeof actual);
    if (rc == PILOT_STATUS_CONFLICT) return rc;
    /* A lost acknowledgement may follow a completed write. */
    PilotStatus readback = cp->read(site->address, actual, sizeof actual);
    if (readback) {
        *owned = 1;
        return readback;
    }
    if (!memcmp(actual, target, sizeof actual)) *owned = 1;
    if (!memcmp(actual, site->stock, sizeof actual)) *owned = 0;
    if (rc) return rc;
    return memcmp(actual, next, sizeof actual) ? PILOT_STATUS_IO : PILOT_STATUS_OK;
}

struct nr_state { int owned[3]; };

static int nr_active(const struct nr_state *state) {
    return (state->owned[0] ? NR_TIME : 0) |
           ((state->owned[1] || state->owned[2]) ? NR_SPACE : 0);
}

static PilotStatus nr_sync(const PilotCpMemApi *cp, int mask, struct nr_state *state) {
    PilotStatus error = PILOT_STATUS_OK;
    for (unsigned i = 0; i < 3; ++i) {
        int off = mask & (i ? NR_SPACE : NR_TIME);
        if (!off && !state->owned[i]) continue;
        PilotStatus rc = nr_site_sync(cp, &nr_sites[i], off, &state->owned[i]);
        if (rc && !error) error = rc;
        if (rc && mask) break;
    }
    if (error && mask) {
        /* Undo both spatial sites even if the second compare failed. */
        PilotStatus restore = nr_sync(cp, 0, state);
        if (restore) return restore;
    }
    return error;
}
#endif
