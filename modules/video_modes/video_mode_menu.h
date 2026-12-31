#ifndef VIDEO_MODE_MENU_H
#define VIDEO_MODE_MENU_H

/* Movie settings and menu rows in A6700 appFw.so 2.00. */
enum {
    VMOD_FMT_HS_4K = 6,
    VMOD_FMT_S_4K,
    VMOD_FMT_S_HD,
    VMOD_FMT_SI_4K,
    VMOD_FMT_SI_HD,
};

enum {
    VMOD_RATE_60P,
    VMOD_RATE_50P,
    VMOD_RATE_30P,
    VMOD_RATE_25P,
    VMOD_RATE_24P,
    VMOD_RATE_120P,
    VMOD_RATE_100P,
};

typedef struct {
    uint32_t get_value;
    uint32_t set_value;
} VmodMovieSetting;

static const VmodMovieSetting kMovieFileFormat = { 0x2F74CE0u, 0x2351BA8u };
static const VmodMovieSetting kMovieFrameRates[] = {
    { 0x2F74D58u, 0x23685F4u }, /* HS 4K, setting 0x412 */
    { 0x2F74D80u, 0x2368578u }, /* S 4K, setting 0x413 */
    { 0x2F74DA8u, 0x23684FCu }, /* S HD, setting 0x414 */
    { 0x2F74DD0u, 0x2368480u }, /* S-I 4K, setting 0x415 */
    { 0x2F74DF8u, 0x2368404u }, /* S-I HD, setting 0x416 */
};
static const VmodMovieSetting kHs4kQuality24p = { 0x2F74E98u, 0x2369074u };
static const VmodMovieSetting kHs4kQuality50p = { 0x2F74E70u, 0x23690F0u };

#define VMOD_REGION_GETTER_OFF 0x2F82E50u
#define VMOD_MENU_HIDE_OFF     0x237DFC4u /* mov w0, #0; ret */

#define VMOD_M_6K       (1u << VMODE_6K)
#define VMOD_M_OG4K     (1u << VMODE_OG4K)
#define VMOD_M_OG57K    (1u << VMODE_OG57K)
#define VMOD_M_OG3K     (1u << VMODE_OG3K)
#define VMOD_M_OG3K_BIN (1u << VMODE_OG3K_BIN)
#define VMOD_M_HD       ((1u << VMODE_OG2K) | (1u << VMODE_1080OS))
#define VMOD_M_4K_OG    (VMOD_M_OG4K | VMOD_M_OG57K | VMOD_M_OG3K)
#define VMOD_M_ALL      (VMOD_M_6K | VMOD_M_4K_OG | VMOD_M_HD | VMOD_M_OG3K_BIN)

typedef struct {
    uint32_t slot;    /* row + 0x40, stock visibility callback */
    uint32_t stock;
    uint8_t hide_mask;
    uint8_t pal_only;
} VmodMenuItem;

static const VmodMenuItem kMovieMenuItems[] = {
    /* File format */
    { 0x4BA1EF8u, 0x2351858u, VMOD_M_6K, 0 }, /* S 4K (legacy row) */
    { 0x4BA1F98u, 0x2351858u, VMOD_M_6K, 0 }, /* S HD (legacy row) */
    { 0x4BA2038u, 0x2351858u, VMOD_M_6K, 0 },
    { 0x4BA20D8u, 0x2351858u, VMOD_M_6K, 0 },
    { 0x4BA2178u, 0x2351858u, VMOD_M_6K, 0 },
    { 0x4BA2218u, 0x2351858u, VMOD_M_6K, 0 }, /* HS 8K */
    { 0x4BA22B8u, 0x2351858u, VMOD_M_OG3K_BIN, 0 }, /* HS 4K (both regions for 3K Bin; OG57K now supports PAL HS 25p) */
    { 0x4BA2358u, 0x2351858u, VMOD_M_6K, 0 }, /* S 4K */
    { 0x4BA23F8u, 0x2351858u, VMOD_M_6K | VMOD_M_OG3K_BIN, 0 }, /* S HD */
    { 0x4BA2498u, 0x2351858u, VMOD_M_6K, 0 }, /* S-I 4K */
    { 0x4BA2538u, 0x2351858u, VMOD_M_6K | VMOD_M_OG3K_BIN, 0 }, /* S-I HD */

    /* XAVC HS 4K frame rates (k=4 100p/30p slot 0x4C37D68 is managed separately) */
    { 0x4C37B28u, 0x2351580u, VMOD_M_6K | VMOD_M_4K_OG | VMOD_M_OG3K_BIN, 0 }, /* 60p */
    { 0x4C37BC8u, 0x2351280u, VMOD_M_OG57K, 0 }, /* 50p */
    { 0x4C37D08u, 0x2351670u, VMOD_M_ALL, 0 }, /* 120p */
    /* XAVC S 4K frame rates */
    { 0x4C31778u, 0x2351578u, VMOD_M_6K | VMOD_M_4K_OG, 0 }, /* 60p */
    { 0x4C31818u, 0x235127Cu, VMOD_M_OG57K, 0 }, /* 50p */
    { 0x4C318B8u, 0x2351574u, VMOD_M_OG57K, 0 }, /* 30p (enabled in 3K/4K OG and 3K Bin OG) */
    { 0x4C319F8u, 0x2351570u, VMOD_M_OG3K_BIN, 0 }, /* 24p */
    { 0x4C31A98u, 0x22F93F8u, VMOD_M_ALL, 0 }, /* 120p */
    { 0x4C31B38u, 0x22F9464u, VMOD_M_ALL & ~VMOD_M_OG3K_BIN, 0 }, /* 100p */
    /* XAVC S-I 4K frame rates */
    { 0x4C3CBB8u, 0x235155Cu, VMOD_M_6K | VMOD_M_4K_OG, 0 }, /* 60p */
    { 0x4C3CC58u, 0x2351268u, VMOD_M_OG57K, 0 }, /* 50p */
    { 0x4C3CCF8u, 0x2351558u, VMOD_M_OG57K, 0 }, /* 30p (enabled in 3K/4K OG and 3K Bin OG) */
    { 0x4C3CE38u, 0x2351554u, VMOD_M_OG3K_BIN, 0 }, /* 24p */
    /* XAVC S HD frame rates */
    { 0x4C31F98u, 0x2351560u, VMOD_M_ALL, 0 }, /* 120p */
    { 0x4C32038u, 0x235126Cu, VMOD_M_ALL & ~(1u << VMODE_OG2K), 0 }, /* 100p */

    /* XAVC HS 4K Record Setting, the 4:2:2 rows and low-bitrate rows in 5760w modes */
    { 0x4C553D8u, 0x2351858u, VMOD_M_6K, 0 }, /* 50p 200M (4:2:2) */
    { 0x4C55518u, 0x2351858u, VMOD_M_6K, 0 }, /* 50p 100M (4:2:2) */
    { 0x4C48D88u, 0x2351858u, VMOD_M_6K | VMOD_M_OG57K, 0 }, /* 24p 100M (4:2:2) */
    { 0x4C48EC8u, 0x2351858u, VMOD_M_6K | VMOD_M_OG57K, 0 }, /* 24p 50M  (4:2:2) */
    { 0x4C49008u, 0x2351858u, VMOD_M_OG57K, 0 }, /* 24p 30M (reused as 200M in 6K) */
};

static uint32_t movie_target_format(int mode, int pal, uint32_t format) {
    if (mode == VMODE_6K)
        return VMOD_FMT_HS_4K;
    if (mode == VMODE_OG2K || mode == VMODE_1080OS)
        return format == VMOD_FMT_SI_HD ? format : VMOD_FMT_S_HD;
    if (mode == VMODE_OG3K_BIN)
        return (format == VMOD_FMT_S_4K || format == VMOD_FMT_SI_4K) ? format : VMOD_FMT_S_4K;
    if (format == VMOD_FMT_HS_4K || format == VMOD_FMT_S_4K || format == VMOD_FMT_SI_4K)
        return format;
    return pal ? VMOD_FMT_S_4K : VMOD_FMT_HS_4K;
}

static uint32_t movie_target_rate(int mode, int pal, uint32_t format, uint32_t rate) {
    /* Sony's enum is ordered differently from the actual frame rates. */
    if (mode == VMODE_OG3K_BIN) {
        if ((pal && (rate == VMOD_RATE_25P || rate == VMOD_RATE_50P ||
                     (format == VMOD_FMT_S_4K && rate == VMOD_RATE_100P))) ||
            (!pal && (rate == VMOD_RATE_30P || rate == VMOD_RATE_60P)))
            return rate;
        return pal ? VMOD_RATE_25P : VMOD_RATE_30P;
    }
    uint32_t lowest = pal ? VMOD_RATE_25P : VMOD_RATE_24P;
    if (format == VMOD_FMT_HS_4K) {
        if (pal) {
            if (mode == VMODE_OG57K)
                return VMOD_RATE_25P;
            if (rate == VMOD_RATE_25P || rate == VMOD_RATE_50P)
                return rate;
            return mode == VMODE_6K ? VMOD_RATE_50P : VMOD_RATE_25P;
        }
        if ((mode == VMODE_OG4K || mode == VMODE_OG3K) &&
            (rate == VMOD_RATE_24P || rate == VMOD_RATE_30P))
            return rate;
        return VMOD_RATE_24P;
    }

    if (rate == lowest)
        return rate;
    if (mode == VMODE_OG2K) {
        if ((pal && (rate == VMOD_RATE_50P || rate == VMOD_RATE_100P)) ||
            (!pal && (rate == VMOD_RATE_30P || rate == VMOD_RATE_60P)))
            return rate;
    } else if (mode == VMODE_1080OS) {
        if ((pal && rate == VMOD_RATE_50P) ||
            (!pal && (rate == VMOD_RATE_30P || rate == VMOD_RATE_60P)))
            return rate;
    }
    if ((mode == VMODE_OG4K || mode == VMODE_OG3K) &&
        ((pal && rate == VMOD_RATE_50P) || (!pal && rate == VMOD_RATE_30P)))
        return rate;
    return lowest;
}

static uint32_t movie_target_6k_quality(uint32_t rate, uint32_t quality) {
    if (rate == VMOD_RATE_50P)
        return quality == 21u || quality == 26u ? quality : 12u; /* 250 / 300 / 150M */
    return quality == 17u || quality == 24u || quality == 27u ? quality : 24u; /* 100 / 150 / 200M */
}

static int movie_format_in_mode(int mode, int pal, uint32_t format) {
    (void)pal;
    if (mode == VMODE_6K)
        return format == VMOD_FMT_HS_4K;
    if (mode == VMODE_OG2K || mode == VMODE_1080OS)
        return format == VMOD_FMT_S_HD || format == VMOD_FMT_SI_HD;
    if (mode == VMODE_OG3K_BIN)
        return format == VMOD_FMT_S_4K || format == VMOD_FMT_SI_4K;
    if (mode == VMODE_OG4K || mode == VMODE_OG3K || mode == VMODE_OG57K)
        return format == VMOD_FMT_HS_4K || format == VMOD_FMT_S_4K || format == VMOD_FMT_SI_4K;
    return 0;
}

static uint32_t movie_clamp_format(int mode, int pal, uint32_t format) {
    if (mode == VMODE_STOCK)
        return format;
    return movie_target_format(mode, pal, format);
}

static uint32_t movie_clamp_rate(int mode, int pal, uint32_t format, uint32_t rate) {
    if (mode == VMODE_STOCK)
        return rate;
    if (mode == VMODE_OG3K_BIN) {
        if ((pal && (rate == VMOD_RATE_25P || rate == VMOD_RATE_50P ||
                     (format == VMOD_FMT_S_4K && rate == VMOD_RATE_100P))) ||
            (!pal && (rate == VMOD_RATE_30P || rate == VMOD_RATE_60P)))
            return rate;
        return pal ? VMOD_RATE_25P : VMOD_RATE_30P;
    }
    uint32_t fallback = pal ? VMOD_RATE_25P : VMOD_RATE_24P;
    if (rate == VMOD_RATE_120P)
        return fallback;
    if (rate == VMOD_RATE_100P)
        return mode == VMODE_OG2K ? rate : fallback;
    if (format == VMOD_FMT_S_HD || format == VMOD_FMT_SI_HD)
        return rate;
    if (mode == VMODE_OG2K || mode == VMODE_1080OS)
        return rate;
    if (mode == VMODE_6K) {
        if (pal && (rate == VMOD_RATE_25P || rate == VMOD_RATE_50P))
            return rate;
        return fallback;
    }
    if (mode == VMODE_OG4K || mode == VMODE_OG3K) {
        if (rate == fallback)
            return rate;
        if ((pal && rate == VMOD_RATE_50P) || (!pal && rate == VMOD_RATE_30P))
            return rate;
        return fallback;
    }
    if (mode == VMODE_OG57K)
        return fallback;
    return fallback;
}

#endif
