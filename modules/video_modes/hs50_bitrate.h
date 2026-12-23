/* SPDX-License-Identifier: MIT */
#ifndef VMOD_HS50_BITRATE_H
#define VMOD_HS50_BITRATE_H

/* VQuality, PictureQuality, AV-CAM bitrate enum, original CreateCh offset. */
static const struct {
    u8 vq, old_pic, pic, old_rate, rate;
    u32 source;
    /* EncStart +AC: scale/value-minus-one pairs for target, HRD rate and CPB.
     * Rate = (value+1) << (6+scale), CPB uses 4+scale. */
    u32 original[6], encoded[6];
} hs50_profiles[] = {
    {35, 0x4b, 0x54, 0x1f, 0x12, 0x3a7938,
     {0, 1171874, 7, 9764, 5, 156249},
     {1, 1953124, 9, 8543, 7, 136717}}, /* 250M, HRD from 260M row 0x3c8378 */
    {44, 0x49, 0x5d, 0x23, 0x0f, 0x3a43c8,
     {0, 703124, 6, 11717, 4, 187499},
     {2, 1171874, 9, 10374, 7, 166014}}, /* 300M row 0x3c8c78 */
};

/* HS 4K 24p/25p/30p 4:2:0 10-bit: reuse stock 50M (vq=14) -> 150M and
 * stock 30M (vq=41) -> 200M. Stock 100M (vq=12) stays untouched. */
static const struct {
    u8 vq, old_pic, pic, old_rate, rate;
    u32 sources[3]; /* 29.97p / 25p / 23.98p CreateCh offsets */
    u32 original[6], encoded[6];
} hs24_profiles[] = {
    {14, 0x34, 0x30, 0x22, 0x17, {0x3a5ad8, 0x3a5b68, 0x3a5bf8},
     {0, 781249, 6, 14159, 4, 226561},
     {1, 1171874, 8, 9764, 6, 156249}}, /* 150M, donor 50p_150M_420 0x3c6c78 */
    {41, 0x37, 0x51, 0x29, 0x15, {0x3a55c8, 0x3a5658, 0x3a56e8},
     {0, 515624, 6, 8543, 4, 136717},
     {8, 12206, 8, 12450, 6, 199217}}, /* 200M, donor 50p_200M_422 0x3c7778 */
};

static int set_hs50_rows(u32 source, u8 *cc, u8 *es) {
    for (size_t i = 0; i < sizeof(hs50_profiles) / sizeof(hs50_profiles[0]); ++i) {
        if (source != hs50_profiles[i].source) continue;
        if (pm_rd_u32(cc, 0x10) != hs50_profiles[i].old_rate ||
            pm_rd_u32(es, 0x14) != hs50_profiles[i].old_rate) return 0;
        if (memcmp(es + 0xac, hs50_profiles[i].original, sizeof(hs50_profiles[i].original)))
            return 0;
        memcpy(es + 0xac, hs50_profiles[i].encoded, sizeof(hs50_profiles[i].encoded));
        pm_wr_u32(cc, 0x10, hs50_profiles[i].rate);
        pm_wr_u32(es, 0x14, hs50_profiles[i].rate);
    }
    return 1;
}

static int set_hs24_rows(u32 source, u8 *cc, u8 *es) {
    for (size_t i = 0; i < sizeof(hs24_profiles) / sizeof(hs24_profiles[0]); ++i) {
        int match = 0;
        for (size_t j = 0; j < 3; ++j)
            if (source == hs24_profiles[i].sources[j]) { match = 1; break; }
        if (!match) continue;
        if (pm_rd_u32(cc, 0x10) != hs24_profiles[i].old_rate ||
            pm_rd_u32(es, 0x14) != hs24_profiles[i].old_rate) return 0;
        if (memcmp(es + 0xac, hs24_profiles[i].original, sizeof(hs24_profiles[i].original)))
            return 0;
        memcpy(es + 0xac, hs24_profiles[i].encoded, sizeof(hs24_profiles[i].encoded));
        pm_wr_u32(cc, 0x10, hs24_profiles[i].rate);
        pm_wr_u32(es, 0x14, hs24_profiles[i].rate);
    }
    return 1;
}

static const char *apply_hs50_bitrate(u64 base, int enable) {
    static const struct { u32 off, stock, target; } rates[] = {
        {0x29093c, 75000, 250000}, {0x290960, 45000, 300000}, /* GetVideoBitrate */
        {0x28511c, 75000, 250000}, {0x285140, 45000, 300000}, /* writer, kbps */
        {0x280bfc, 75000000, 250000000}, {0x280c20, 45000000, 300000000}, /* MovieRemain */
    };
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i) {
        const u32 *from = enable ? &rates[i].stock : &rates[i].target;
        const u32 *to = enable ? &rates[i].target : &rates[i].stock;
        const char *rc = apply_libmpr_item(base + rates[i].off, rates[i].off,
                                            (const u8 *)from, (const u8 *)to, 4, NULL);
        if (strcmp(rc, "APPLY_OK")) return rc;
    }
    for (size_t i = 0; i < sizeof(hs50_profiles) / sizeof(hs50_profiles[0]); ++i) {
        u32 off = 0x27ef58u + hs50_profiles[i].vq;
        const u8 *stock = &hs50_profiles[i].old_pic, *target = &hs50_profiles[i].pic;
        const char *rc = apply_libmpr_item(base + off, off, enable ? stock : target,
                                            enable ? target : stock, 1, NULL);
        if (strcmp(rc, "APPLY_OK")) return rc;
    }
    return "APPLY_OK";
}

static const char *apply_hs24_bitrate(u64 base, int enable) {
    static const struct { u32 off, stock, target; } rates[] = {
        {0x2908e8, 50000, 150000}, {0x290954, 30000, 200000}, /* GetVideoBitrate */
        {0x2850c8, 50000, 150000}, {0x285134, 30000, 200000}, /* writer, kbps */
        {0x280ba8, 50000000, 150000000}, {0x280c14, 30000000, 200000000}, /* MovieRemain */
    };
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); ++i) {
        const u32 *from = enable ? &rates[i].stock : &rates[i].target;
        const u32 *to = enable ? &rates[i].target : &rates[i].stock;
        const char *rc = apply_libmpr_item(base + rates[i].off, rates[i].off,
                                            (const u8 *)from, (const u8 *)to, 4, NULL);
        if (strcmp(rc, "APPLY_OK")) return rc;
    }
    for (size_t i = 0; i < sizeof(hs24_profiles) / sizeof(hs24_profiles[0]); ++i) {
        u32 off = 0x27ef58u + hs24_profiles[i].vq;
        const u8 *stock = &hs24_profiles[i].old_pic, *target = &hs24_profiles[i].pic;
        const char *rc = apply_libmpr_item(base + off, off, enable ? stock : target,
                                            enable ? target : stock, 1, NULL);
        if (strcmp(rc, "APPLY_OK")) return rc;
    }
    return "APPLY_OK";
}
#endif
