#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../og_playback_mp4.h"
#include "../a6700_dmmyc_sites.h"

struct mem_reader {
    const uint8_t *buf;
    size_t len;
};

static int mem_read_cb(void *ctx, uint64_t off, uint8_t *dst, size_t len) {
    struct mem_reader *r = (struct mem_reader *)ctx;
    if (off > r->len || len > r->len - (size_t)off)
        return -1;
    memcpy(dst, r->buf + off, len);
    return 0;
}

static size_t append_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
    return 4u;
}

static size_t build_box(uint8_t *dst, const char tag[4], const uint8_t *payload, size_t plen) {
    append_be32(dst, (uint32_t)(8u + plen));
    memcpy(dst + 4, tag, 4u);
    if (plen && payload)
        memcpy(dst + 8, payload, plen);
    return 8u + plen;
}

static size_t wrap_moov_stsd(uint8_t *out, const uint8_t *stsd_payload, size_t stsd_len) {
    uint8_t b1[1536], b2[1536], b3[1536], b4[1536], b5[1536];
    uint8_t full[1536];
    memset(full, 0, 8u);
    full[7] = 1u; /* entry_count = 1 */
    memcpy(full + 8, stsd_payload, stsd_len);
    size_t s_stsd = build_box(b1, "stsd", full, 8u + stsd_len);
    size_t s_stbl = build_box(b2, "stbl", b1, s_stsd);
    size_t s_minf = build_box(b3, "minf", b2, s_stbl);
    size_t s_mdia = build_box(b4, "mdia", b3, s_minf);
    size_t s_trak = build_box(b5, "trak", b4, s_mdia);
    size_t pos = 0;
    pos += build_box(out + pos, "ftyp", (const uint8_t *)"XAVC", 4u);
    pos += build_box(out + pos, "mdat", (const uint8_t *)"DATA", 4u);
    pos += build_box(out + pos, "moov", b5, s_trak);
    return pos;
}

int main(void) {
    /* 1. DMM div#67 14.50 MB pool size & parent bank math (3840x2560 YC = 14.0625 MB) */
    uint32_t parent_sz = (uint32_t)dmmyc_parents[0].file[12] |
                         ((uint32_t)dmmyc_parents[0].file[13] << 8) |
                         ((uint32_t)dmmyc_parents[0].file[14] << 16) |
                         ((uint32_t)dmmyc_parents[0].file[15] << 24);
    assert(parent_sz == 0x06600000u);
    assert((uint64_t)DMMYC_UNIT_COUNT * DMMYC_UNIT_SIZE <= parent_sz);
    assert(DMMYC_UNIT_SIZE >= 3840u * 2560u * 6u / 4u);
    assert(memcmp(dmmyc_term_changed + 8, "\xff\xff\xff\xff\xff\xff\xff\xff", 8u) == 0);

    /* 2. Synthetic Baseline SPS NAL (profile 66): check decoded width (pic_width_in_mbs) */
    /* sps_id=0 (1), log2_max_frame_num=0 (1), poc_type=0 (1), poc_lsb=0 (1),
     * num_ref=1 (010), gaps=0 (0), pic_width_in_mbs_minus1 = 359 (00000000 101101000) -> 360*16 = 5760
     * Bitstream after rbsp[0..3]:
     * 1 1 1 1 0 1 0 0 | 0 0 0 0 0 0 0 0 | 1 0 1 1 0 1 0 0 | 0 ...
     *  0xF4              0x00              0xB4              0x00
     */
    const uint8_t sps_5760[] = {0x67, 0x42, 0x00, 0x33, 0xF4, 0x00, 0xB4, 0x00};
    assert(vmod_parse_h264_sps_width(sps_5760, sizeof(sps_5760)) == 5760u);
    assert(vmod_parse_h264_sps_width(sps_5760, 3u) == 0u);
    uint8_t non_sps[8] = {0x68, 0x42, 0x00, 0x33, 0xF4, 0x00, 0xB4, 0x00};
    assert(vmod_parse_h264_sps_width(non_sps, sizeof(non_sps)) == 0u);

    /* 3. MP4 box walker: 4K OG HEVC 3840x2560 allowed (<= 4096) */
    uint8_t sample[128] = {0};
    append_be32(sample, 86u);
    memcpy(sample + 4, "hvc1", 4u);
    sample[32] = (3840u >> 8);
    sample[33] = (3840u & 0xFFu);
    sample[34] = (2560u >> 8);
    sample[35] = (2560u & 0xFFu);

    uint8_t mp4[2048];
    size_t mp4_len = wrap_moov_stsd(mp4, sample, 86u);
    struct mem_reader mr = {mp4, mp4_len};
    struct vmod_mp4_dims dims = {0};
    vmod_mp4_walk_boxes(mem_read_cb, &mr, 0ULL, mp4_len, 0, &dims);
    assert(dims.codec_fcc == 0x68766331u);
    assert(dims.box_w == 3840u && dims.box_h == 2560u && dims.sps_w == 0u);

    /* 4. MP4 box claiming 3840w but avcC SPS claiming 5760w -> sps_w catches 5760 > 4096 */
    uint8_t avcc[32] = {0};
    uint8_t sample_avc[160] = {0};
    memcpy(avcc + 8, "\x01\x42\x00\x33\xff\xe1", 6u);
    avcc[14] = 0u;
    avcc[15] = (uint8_t)sizeof(sps_5760);
    memcpy(avcc + 16, sps_5760, sizeof(sps_5760));
    append_be32(avcc, 16u + (uint32_t)sizeof(sps_5760));
    memcpy(avcc + 4, "avcC", 4u);

    append_be32(sample_avc, 86u + 16u + (uint32_t)sizeof(sps_5760));
    memcpy(sample_avc + 4, "avc1", 4u);
    sample_avc[32] = (3840u >> 8);
    sample_avc[33] = (3840u & 0xFFu);
    sample_avc[34] = (2560u >> 8);
    sample_avc[35] = (2560u & 0xFFu);
    memcpy(sample_avc + 86u, avcc, 16u + sizeof(sps_5760));

    mp4_len = wrap_moov_stsd(mp4, sample_avc, 86u + 16u + sizeof(sps_5760));
    mr.len = mp4_len;
    memset(&dims, 0, sizeof(dims));
    vmod_mp4_walk_boxes(mem_read_cb, &mr, 0ULL, mp4_len, 0, &dims);
    assert(dims.codec_fcc == 0x61766331u);
    assert(dims.box_w == 3840u && dims.sps_w == 5760u && dims.avc_profile == 0x42u);

    /* 5. 10-bit H.264 High422 (profile 122 = 0x7A) 5760x3840 avcC profile parsed */
    avcc[9] = 0x7Au;
    sample_avc[32] = (5760u >> 8);
    sample_avc[33] = (5760u & 0xFFu);
    sample_avc[34] = (3840u >> 8);
    sample_avc[35] = (3840u & 0xFFu);
    memcpy(sample_avc + 86u, avcc, 16u + sizeof(sps_5760));
    mp4_len = wrap_moov_stsd(mp4, sample_avc, 86u + 16u + sizeof(sps_5760));
    mr.len = mp4_len;
    memset(&dims, 0, sizeof(dims));
    vmod_mp4_walk_boxes(mem_read_cb, &mr, 0ULL, mp4_len, 0, &dims);
    assert(dims.codec_fcc == 0x61766331u);
    assert(dims.box_w == 5760u && dims.box_h == 3840u && dims.avc_profile == 122u);

    printf("test_og_playback OK\n");
    return 0;
}
