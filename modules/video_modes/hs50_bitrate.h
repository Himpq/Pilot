/* SPDX-License-Identifier: MIT */
#ifndef VMOD_HS50_BITRATE_H
#define VMOD_HS50_BITRATE_H

/* VQuality, PictureQuality, AV-CAM bitrate enum, original 50p CreateCh offset. */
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
#endif
