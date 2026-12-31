/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 *
 * OpenGate 3:2 RTMD KLV geometry fixup (ILCE-6700 FW 2.00).
 *
 * Problem:
 *   In 3:2 OpenGate modes (2K/3K/3K Bin/4K/5.76K OG), CP's Collo/LMB metadata
 *   pipeline still populates 16:9 sensor dimensions (e.g. 5952x3348, capture
 *   area 5950.5x3347.125) into the Sony RTMD track while the encoded video
 *   stream is 3:2. Post-stabilizers (Gyroflow, Catalyst Browse) compute
 *   vertical focal length / pixel aspect from CaptureAreaSize vs video frame
 *   dimensions, introducing a 32/27 (+18.5%) vertical stretch/shear during
 *   gyro stabilization and distortion correction.
 *
 * Fix:
 *   Hook mpr::KlvConverter::ExecuteSerialize (libmpr.so + 0x17E3AC) and,
 *   after Sony serializes each frame's RTMD buffer, rescale 16:9 vertical
 *   geometry tags in-place by 32/27 when an active 3:2 OpenGate mode/format
 *   is recording:
 *     - ImagerControlInformation (UUID ...20520000...):
 *         0xe405 ImagerDimension     (u16 w, u16 h)      5952x3348 -> 5952x3968
 *         0xe409 CaptureAreaOrigin   (s32 x, s32 y)      y * 32 / 27
 *         0xe40a CaptureAreaSize     (u32 w, u32 h)      53554 -> 63471
 *     - DistortionCorrection (UUID ...20520002...):
 *         0xe42f DistortionMesh hdr  bytes[10..13] (w,h) 5952x3348 -> 5952x3968
 *
 *   All edits preserve exact KLV byte lengths, never mutate shared CP/LMB
 *   buffers, and guard against double-scaling by verifying ~16:9 aspect ratio.
 */
#ifndef OG_RTMD_FIX_H
#define OG_RTMD_FIX_H

#include <stdint.h>
#include <string.h>

#define MPR_KLV_EXEC_SERIALIZE_OFF 0x17E3ACULL

typedef struct {
    uint16_t old_imager_w;
    uint16_t old_imager_h;
    uint16_t new_imager_h;
    uint32_t old_area_w;
    uint32_t old_area_h;
    uint32_t new_area_h;
    uint16_t old_mesh_h;
    uint16_t new_mesh_h;
    int      patched_imager;
    int      patched_area;
    int      patched_mesh;
} OgRtmdPatchStats;

static inline uint16_t og_rtmd_rd_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static inline void og_rtmd_wr_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

static inline uint32_t og_rtmd_rd_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |
           (uint32_t)p[3];
}

static inline void og_rtmd_wr_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static inline int og_rtmd_is_16x9(uint32_t w, uint32_t h) {
    if (w < 64u || h < 36u)
        return 0;
    /* Exact 16:9 has w*9 == h*16. Allow +-3.125% tolerance for subpixel/EIS
     * crop rounding; 3:2 is 15.6% away so it can never match or double-scale. */
    uint64_t lhs = (uint64_t)w * 9ULL;
    uint64_t rhs = (uint64_t)h * 16ULL;
    uint64_t diff = (lhs >= rhs) ? (lhs - rhs) : (rhs - lhs);
    return (diff * 32ULL) <= lhs;
}

static inline uint32_t og_rtmd_scale_u32(uint32_t h) {
    return (uint32_t)(((uint64_t)h * 32ULL + 13ULL) / 27ULL);
}

static inline int32_t og_rtmd_scale_s32(int32_t v) {
    int64_t num = (int64_t)v * 32LL;
    num += (num >= 0) ? 13LL : -13LL;
    return (int32_t)(num / 27LL);
}

/* Patch one serialized RTMD frame buffer in-place. Returns number of tags modified. */
static int og_rtmd_patch_klv_buffer(uint8_t *buf, uint32_t len, OgRtmdPatchStats *st) {
    static const uint8_t kUdamUl[16] = {
        0x06, 0x0E, 0x2B, 0x34, 0x02, 0x53, 0x01, 0x01,
        0x0C, 0x02, 0x01, 0x01, 0x7F, 0x01, 0x00, 0x00
    };
    static const uint8_t kUuidImager[16] = {
        0x96, 0x69, 0x08, 0x00, 0x46, 0x78, 0x03, 0x1C,
        0x20, 0x52, 0x00, 0x00, 0xF0, 0xC0, 0x11, 0x81
    };
    static const uint8_t kUuidDistort[16] = {
        0x96, 0x69, 0x08, 0x00, 0x46, 0x78, 0x03, 0x1C,
        0x20, 0x52, 0x00, 0x02, 0xF0, 0xC0, 0x11, 0x81
    };

    if (st) memset(st, 0, sizeof(*st));
    if (!buf || len < 20u) return 0;

    int changes = 0;
    uint32_t pos = 0;

    while (pos + 17u <= len) {
        if (buf[pos] != 0x06u || buf[pos + 1u] != 0x0Eu ||
            buf[pos + 2u] != 0x2Bu || buf[pos + 3u] != 0x34u) {
            pos++;
            continue;
        }
        const uint8_t *ul = buf + pos;
        uint32_t p = pos + 16u;
        uint8_t b0 = buf[p++];
        uint32_t vlen = 0;
        if ((b0 & 0x80u) == 0u) {
            vlen = b0;
        } else {
            uint32_t nb = b0 & 0x7Fu;
            if (nb == 0u || nb > 4u || p + nb > len)
                break;
            for (uint32_t i = 0; i < nb; ++i)
                vlen = (vlen << 8) | (uint32_t)buf[p++];
        }
        if (vlen > len - p)
            break;

        uint32_t val_end = p + vlen;
        if (memcmp(ul, kUdamUl, 16u) == 0) {
            int set_kind = 0; /* 1=ImagerControlInformation, 2=DistortionCorrection */
            int scaled_imager = 0;
            uint32_t q = p;
            while (q + 4u <= val_end) {
                uint16_t tag = og_rtmd_rd_be16(buf + q);
                uint16_t tlen = og_rtmd_rd_be16(buf + q + 2u);
                q += 4u;
                if (tlen > val_end - q)
                    break;
                uint8_t *val = buf + q;

                if (tag == 0xE000u && tlen == 16u) {
                    if (memcmp(val, kUuidImager, 16u) == 0)
                        set_kind = 1;
                    else if (memcmp(val, kUuidDistort, 16u) == 0)
                        set_kind = 2;
                    else
                        break; /* unrelated UDAM set, skip remainder */
                } else if (set_kind == 1) {
                    if (tag == 0xE405u && tlen == 4u) {
                        uint16_t w = og_rtmd_rd_be16(val);
                        uint16_t h = og_rtmd_rd_be16(val + 2u);
                        if (og_rtmd_is_16x9(w, h)) {
                            uint32_t nh = og_rtmd_scale_u32(h);
                            if (nh <= 0xFFFFu) {
                                og_rtmd_wr_be16(val + 2u, (uint16_t)nh);
                                scaled_imager = 1;
                                changes++;
                                if (st) {
                                    st->old_imager_w = w;
                                    st->old_imager_h = h;
                                    st->new_imager_h = (uint16_t)nh;
                                    st->patched_imager = 1;
                                }
                            }
                        }
                    } else if (tag == 0xE409u && tlen == 8u && scaled_imager) {
                        int32_t oy = (int32_t)og_rtmd_rd_be32(val + 4u);
                        int32_t noy = og_rtmd_scale_s32(oy);
                        if (noy != oy) {
                            og_rtmd_wr_be32(val + 4u, (uint32_t)noy);
                            changes++;
                        }
                    } else if (tag == 0xE40Au && tlen == 8u) {
                        uint32_t sw = og_rtmd_rd_be32(val);
                        uint32_t sh = og_rtmd_rd_be32(val + 4u);
                        if (og_rtmd_is_16x9(sw, sh)) {
                            uint32_t nsh = og_rtmd_scale_u32(sh);
                            og_rtmd_wr_be32(val + 4u, nsh);
                            changes++;
                            if (st) {
                                st->old_area_w = sw;
                                st->old_area_h = sh;
                                st->new_area_h = nsh;
                                st->patched_area = 1;
                            }
                        }
                    }
                } else if (set_kind == 2) {
                    if (tag == 0xE42Fu && tlen >= 14u) {
                        uint16_t w = og_rtmd_rd_be16(val + 10u);
                        uint16_t h = og_rtmd_rd_be16(val + 12u);
                        if (og_rtmd_is_16x9(w, h)) {
                            uint32_t nh = og_rtmd_scale_u32(h);
                            if (nh <= 0xFFFFu) {
                                og_rtmd_wr_be16(val + 12u, (uint16_t)nh);
                                changes++;
                                if (st) {
                                    st->old_mesh_h = h;
                                    st->new_mesh_h = (uint16_t)nh;
                                    st->patched_mesh = 1;
                                }
                            }
                        }
                    }
                }
                q += tlen;
            }
        }
        pos = val_end;
    }

    return changes;
}

#endif /* OG_RTMD_FIX_H */
