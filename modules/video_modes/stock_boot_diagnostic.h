#ifndef PILOT_VIDEO_MODES_STOCK_BOOT_DIAGNOSTIC_H
#define PILOT_VIDEO_MODES_STOCK_BOOT_DIAGNOSTIC_H

#ifndef VMOD_STOCK_BOOT_DIAGNOSTIC
#define VMOD_STOCK_BOOT_DIAGNOSTIC 0
#endif

enum {
    VMODE_STOCK    = 0,
    VMODE_OG2K     = 1,
    VMODE_6K       = 2,
    VMODE_1080OS   = 3,
    VMODE_OG4K     = 4,
    VMODE_OG57K    = 5,
    VMODE_OG3K     = 6,
    VMODE_OG3K_BIN = 7,
    VMODE_COUNT    = 8
};

#define VMOD_DIAG_SAMPLE_US 40000u
#define VMOD_DIAG_STABLE_CHECKS 7u
#define VMOD_DIAG_MAX_CHECKS 25u

static inline int vmod_boot_target(int saved, int diagnostic) {
    return diagnostic ? VMODE_STOCK : saved;
}

static inline int vmod_is_shared_al6k_og(int mode) {
    return mode == VMODE_OG4K || mode == VMODE_OG57K || mode == VMODE_OG3K;
}

static inline int vmod_is_large_og(int mode) {
    return vmod_is_shared_al6k_og(mode) || mode == VMODE_OG3K_BIN;
}

static inline int vmod_switch_direct_swap(int from_mode, int to_mode) {
    return vmod_is_shared_al6k_og(from_mode) && vmod_is_shared_al6k_og(to_mode);
}

static inline int vmod_switch_needs_pb(int from_mode, int to_mode) {
    if (from_mode == to_mode)
        return 0;
    if (from_mode == VMODE_OG2K || to_mode == VMODE_OG2K)
        return 1;
    return (vmod_is_large_og(from_mode) || vmod_is_large_og(to_mode)) &&
           !vmod_switch_direct_swap(from_mode, to_mode);
}

static inline int vmod_diag_steady_sample(unsigned *stable, int ready) {
    *stable = ready ? (*stable + 1u) : 0u;
    return *stable >= VMOD_DIAG_STABLE_CHECKS;
}

#endif
