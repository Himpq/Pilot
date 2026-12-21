/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uintptr_t u64;
enum { VMODE_STOCK, VMODE_OG2K, VMODE_6K, VMODE_1080OS, VMODE_OG4K, VMODE_OG57K };
#include "../video_mode_menu.h"
static u32 pm_rd_u32(u8 *p, int off) {
    u32 v;
    memcpy(&v,p+off,4);
    return v;
}
static void pm_wr_u32(u8 *p, int off, u32 v) { memcpy(p+off,&v,4); }
static const char *apply_libmpr_item(u64 addr, u64 off, const u8 *old,
                                     const u8 *next, size_t n, u32 *skip) {
    (void)off;
    (void)skip;
    assert(!memcmp((void *)addr,old,n));
    memcpy((void *)addr,next,n);
    return "APPLY_OK";
}
#include "../hs50_bitrate.h"
static u8 image[0x300000], stock[sizeof(image)];
int main(int argc, char **argv) {
    assert(argc == 3);
    FILE *file = fopen(argv[1],"rb");
    assert(file && fread(image,1,sizeof(image),file)==sizeof(image));
    fclose(file);
    memcpy(stock,image,sizeof(image));
    assert(!strcmp(apply_hs50_bitrate((u64)image,1),"APPLY_OK"));
    const u32 settings[] = {12,21,26}, vq[] = {13,35,44}, mbps[] = {150,250,300};
    for (int i=0;i<3;++i) {
        assert(movie_target_6k_quality(VMOD_RATE_50P,settings[i])==settings[i]);
        assert(pm_rd_u32(image,0x2908b0+4*vq[i])==mbps[i]*1000);
        assert(pm_rd_u32(image,0x285090+4*vq[i])==mbps[i]*1000);
        assert(pm_rd_u32(image,0x280b70+4*vq[i])==mbps[i]*1000000);
        u8 pic=image[0x27ef58+vq[i]];
        assert((pm_rd_u32(image,0x281fa0+2*(pic-16))&65535)==mbps[i]);
    }
    assert(movie_target_6k_quality(VMOD_RATE_50P,8)==12);
    assert(movie_target_6k_quality(VMOD_RATE_24P,26)==24);
    const u32 src_cc[] = {0x3a2a78,0x3a7938,0x3a43c8};
    const u32 src_es[] = {0x3c6c78,0x3cf878,0x3c9978};
    const u32 donor[] = {0x3c6c78,0x3c8378,0x3c8c78};
    const u32 rates[] = {23,18,15};
    file = fopen(argv[2],"rb");
    assert(file);
    for (int i=0;i<3;i++) {
        u8 cc[144], es[256], expected[256];
        assert(!fseek(file,src_cc[i],SEEK_SET) && fread(cc,1,144,file)==144);
        assert(!fseek(file,src_es[i],SEEK_SET) && fread(es,1,256,file)==256);
        memcpy(expected,es,256);
        if (i) {
            es[0xb0]^=1;
            assert(!set_hs50_rows(src_cc[i],cc,es));
            es[0xb0]^=1;
            pm_wr_u32(expected,0x14,rates[i]);
            assert(!fseek(file,donor[i]+0xac,SEEK_SET) && fread(expected+0xac,1,24,file)==24);
            if (i==1) {
                pm_wr_u32(expected,0xac,1);
                pm_wr_u32(expected,0xb0,250000000/128-1);
            }
        }
        assert(set_hs50_rows(src_cc[i],cc,es));
        assert(!memcmp(es,expected,256) && pm_rd_u32(cc,16)==rates[i]);
        assert(((pm_rd_u32(es,0xb0)+1) << (6+pm_rd_u32(es,0xac)))==mbps[i]*1000000);
    }
    fclose(file);
    assert(!strcmp(apply_hs50_bitrate((u64)image,0),"APPLY_OK"));
    assert(!memcmp(stock,image,sizeof(image)));
    puts("HS50 settings, rates, profiles and restore passed");
}
