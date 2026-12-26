/* SPDX-License-Identifier: MIT */
#ifndef VMOD_OG3K_RECORD_DIAG_H
#define VMOD_OG3K_RECORD_DIAG_H

/* Existing worker tick only. No recording callback or CP transfer. */
static void observe_og3k_rec(const PilotApi *api) {
    static u32 last[4];
    static int seen;
    u64 appfw = __atomic_load_n(&g_appfw_base, __ATOMIC_ACQUIRE);
    if (!appfw || !api->memory_read) return;
    u32 raw[13];
    if (api->memory_read((uintptr_t)(appfw + APPFW_MOVIE_REC_STATE_OFF),
                         raw, sizeof(raw)) != PILOT_STATUS_OK) return;
    u32 state[] = { raw[0], raw[4], raw[8], raw[12] };
    if (seen && !memcmp(state, last, sizeof(last))) return;
    memcpy(last, state, sizeof(last));
    seen = 1;
    u64 base = pm_find_so_base("libmpr.so");
    unsigned matches = 0;
    for (size_t i = 0; base && i < AL3K_LIBMPR_COUNT; ++i) {
        const al6k_ap_patch_t *item = &AL3K_LIBMPR[i];
        u8 data[16];
        if (item->len <= sizeof(data) &&
            api->memory_read((uintptr_t)(base + item->addr), data, item->len) == PILOT_STATUS_OK &&
            memcmp(data, item->new_b, item->len) == 0) matches |= 1u << i;
    }
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    char line[144];
    snprintf(line, sizeof(line),
             "VMOD_OG3K_REC ms=%llu state=%u/%u/%u/%u writer_mask=%04x",
             (unsigned long long)ts.tv_sec * 1000ull + (unsigned long long)ts.tv_nsec / 1000000ull,
             state[0], state[1], state[2], state[3], matches);
    pm_emit_log(api, line);
}
#endif
