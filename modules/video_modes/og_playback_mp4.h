/* Pure MP4 VisualSampleEntry + H.264 avcC SPS width parser for playback guard. */
#ifndef VMOD_OG_PLAYBACK_MP4_H
#define VMOD_OG_PLAYBACK_MP4_H

#include <stddef.h>
#include <stdint.h>

typedef int (*vmod_mp4_read_fn)(void *ctx, uint64_t off, uint8_t *buf, size_t len);

struct vmod_mp4_dims {
    uint32_t box_w;
    uint32_t box_h;
    uint32_t sps_w;
    uint32_t codec_fcc;
    uint8_t  avc_profile;
};

static inline uint16_t vmod_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t vmod_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline uint64_t vmod_be64(const uint8_t *p) {
    return ((uint64_t)vmod_be32(p) << 32) | (uint64_t)vmod_be32(p + 4);
}

struct vmod_sps_bs {
    const uint8_t *buf;
    size_t len;
    size_t bit;
};

static inline uint32_t vmod_sps_rb(struct vmod_sps_bs *s, uint32_t n) {
    uint32_t v = 0;
    for (uint32_t i = 0; i < n; ++i) {
        if ((s->bit >> 3) >= s->len)
            return 0;
        uint32_t b = (s->buf[s->bit >> 3] >> (7u - (s->bit & 7u))) & 1u;
        s->bit++;
        v = (v << 1) | b;
    }
    return v;
}

static inline uint32_t vmod_sps_ue(struct vmod_sps_bs *s) {
    uint32_t z = 0;
    while ((s->bit >> 3) < s->len && z < 31u && vmod_sps_rb(s, 1u) == 0u)
        z++;
    if (z == 0u)
        return 0u;
    return ((1u << z) - 1u) + vmod_sps_rb(s, z);
}

static inline int vmod_sps_se(struct vmod_sps_bs *s) {
    uint32_t v = vmod_sps_ue(s);
    return (v & 1u) ? (int)((v + 1u) >> 1) : -(int)(v >> 1);
}

/** Parse coded width in pixels from an H.264 SPS NAL unit (0 if invalid). */
static inline uint32_t vmod_parse_h264_sps_width(const uint8_t *nal, size_t nal_len) {
    if (!nal || nal_len < 5u || (nal[0] & 0x1Fu) != 7u)
        return 0u;

    uint8_t rbsp[256];
    size_t rlen = 0;
    for (size_t i = 0; i < nal_len && rlen < sizeof(rbsp);) {
        if (i + 2u < nal_len && nal[i] == 0u && nal[i + 1u] == 0u && nal[i + 2u] == 3u) {
            if (rlen + 2u > sizeof(rbsp))
                break;
            rbsp[rlen++] = 0u;
            rbsp[rlen++] = 0u;
            i += 3u;
        } else {
            rbsp[rlen++] = nal[i++];
        }
    }
    if (rlen < 5u)
        return 0u;

    uint8_t profile_idc = rbsp[1];
    struct vmod_sps_bs s = {rbsp, rlen, 32u};

    (void)vmod_sps_ue(&s); /* seq_parameter_set_id */
    if (profile_idc == 100u || profile_idc == 110u || profile_idc == 122u ||
        profile_idc == 244u || profile_idc == 44u  || profile_idc == 83u  ||
        profile_idc == 86u  || profile_idc == 118u || profile_idc == 128u ||
        profile_idc == 138u || profile_idc == 139u || profile_idc == 134u ||
        profile_idc == 135u) {
        uint32_t cf = vmod_sps_ue(&s);
        if (cf == 3u)
            (void)vmod_sps_rb(&s, 1u);
        (void)vmod_sps_ue(&s);
        (void)vmod_sps_ue(&s);
        (void)vmod_sps_rb(&s, 1u);
        if (vmod_sps_rb(&s, 1u)) {
            uint32_t cnt = (cf != 3u) ? 8u : 12u;
            for (uint32_t idx = 0; idx < cnt; ++idx) {
                if (vmod_sps_rb(&s, 1u)) {
                    uint32_t sz = (idx < 6u) ? 16u : 64u;
                    int last_s = 8, next_s = 8;
                    for (uint32_t j = 0; j < sz; ++j) {
                        if (next_s != 0)
                            next_s = (last_s + vmod_sps_se(&s) + 256) & 255;
                        last_s = (next_s == 0) ? last_s : next_s;
                    }
                }
            }
        }
    }
    (void)vmod_sps_ue(&s);
    uint32_t poc = vmod_sps_ue(&s);
    if (poc == 0u) {
        (void)vmod_sps_ue(&s);
    } else if (poc == 1u) {
        (void)vmod_sps_rb(&s, 1u);
        (void)vmod_sps_se(&s);
        (void)vmod_sps_se(&s);
        uint32_t nref = vmod_sps_ue(&s);
        if (nref > 256u)
            return 0u;
        for (uint32_t i = 0; i < nref; ++i)
            (void)vmod_sps_se(&s);
    }
    (void)vmod_sps_ue(&s);
    (void)vmod_sps_rb(&s, 1u);
    uint32_t w_mbs = vmod_sps_ue(&s) + 1u;
    if (w_mbs == 0u || w_mbs > 1024u)
        return 0u;
    return w_mbs * 16u;
}

static inline int vmod_is_video_sample_fcc(uint32_t fcc) {
    return fcc == 0x61766331u || /* avc1 */
           fcc == 0x68766331u || /* hvc1 */
           fcc == 0x68657631u || /* hev1 */
           fcc == 0x6D703476u || /* mp4v */
           fcc == 0x61766333u || /* avc3 */
           fcc == 0x64766831u || /* dvh1 */
           fcc == 0x64766865u;   /* dvhe */
}

static inline int vmod_is_mp4_container_fcc(uint32_t fcc) {
    return fcc == 0x6D6F6F76u || /* moov */
           fcc == 0x7472616Bu || /* trak */
           fcc == 0x6D646961u || /* mdia */
           fcc == 0x6D696E66u || /* minf */
           fcc == 0x7374626Cu;   /* stbl */
}

static inline void vmod_mp4_parse_stsd(vmod_mp4_read_fn rd, void *ctx,
                                       uint64_t pay_off, uint64_t pay_len,
                                       struct vmod_mp4_dims *out) {
    if (pay_len < 86ULL)
        return;
    uint8_t stsd[1024];
    size_t to_read = (pay_len > sizeof(stsd)) ? sizeof(stsd) : (size_t)pay_len;
    if (rd(ctx, pay_off, stsd, to_read) != 0)
        return;

    uint32_t esz = vmod_be32(stsd);
    uint32_t etyp = vmod_be32(stsd + 4);
    if (!vmod_is_video_sample_fcc(etyp))
        return;

    out->codec_fcc = etyp;
    uint32_t w = (uint32_t)vmod_be16(stsd + 32);
    uint32_t h = (uint32_t)vmod_be16(stsd + 34);
    if (w > out->box_w) {
        out->box_w = w;
        out->box_h = h;
    }

    size_t q = 86u;
    size_t qend = (esz > 0u && (size_t)esz < to_read) ? (size_t)esz : to_read;
    while (q + 8u <= qend) {
        uint32_t ssz = vmod_be32(stsd + q);
        uint32_t styp = vmod_be32(stsd + q + 4);
        if (ssz < 8u || q + ssz > qend)
            break;
        if (styp == 0x61766343u && ssz >= 16u) { /* avcC */
            out->avc_profile = stsd[q + 8u + 1u];
            uint8_t n_sps = stsd[q + 8u + 5u] & 0x1Fu;
            if (n_sps >= 1u) {
                uint16_t slen = vmod_be16(stsd + q + 8u + 6u);
                if (q + 16u + slen <= q + ssz) {
                    uint32_t sw = vmod_parse_h264_sps_width(stsd + q + 16u, slen);
                    if (sw > out->sps_w)
                        out->sps_w = sw;
                }
            }
        }
        q += ssz;
    }
}

/** Walk MP4 boxes inside [start, end) to extract video dimensions & SPS width. */
static inline void vmod_mp4_walk_boxes(vmod_mp4_read_fn rd, void *ctx,
                                       uint64_t start, uint64_t end, int depth,
                                       struct vmod_mp4_dims *out) {
    if (depth > 8 || start >= end)
        return;
    uint64_t off = start;
    uint32_t iters = 0;
    while (off + 8ULL <= end && ++iters <= 64u) {
        uint8_t hdr[16];
        size_t hread = (off + 16ULL <= end) ? 16u : 8u;
        if (rd(ctx, off, hdr, hread) != 0)
            return;
        uint64_t sz = (uint64_t)vmod_be32(hdr);
        uint32_t typ = vmod_be32(hdr + 4);
        uint64_t hlen = 8ULL;
        if (sz == 1ULL) {
            if (hread < 16u)
                return;
            sz = vmod_be64(hdr + 8);
            hlen = 16ULL;
        } else if (sz == 0ULL) {
            sz = end - off;
        }
        if (sz < hlen || off + sz > end)
            return;

        if (vmod_is_mp4_container_fcc(typ)) {
            vmod_mp4_walk_boxes(rd, ctx, off + hlen, off + sz, depth + 1, out);
            if (out->box_w > 4096u || out->sps_w > 4096u)
                return;
        } else if (typ == 0x73747364u) { /* stsd */
            uint64_t pay_off = off + hlen + 8ULL;
            uint64_t pay_len = (off + sz > pay_off) ? (off + sz - pay_off) : 0ULL;
            vmod_mp4_parse_stsd(rd, ctx, pay_off, pay_len, out);
        }
        off += sz;
    }
}

#endif
