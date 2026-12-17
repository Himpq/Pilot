/* Host replay. Pass the directory of address-named CP snapshots. */
#define _GNU_SOURCE
#include "../og_ddx.h"
#include "../video_mode_patches.h"
#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *mem;
static unsigned fail_at, publishes;

static PilotStatus rd(uint64_t a, void *dst, size_t n) {
    assert(a+n<=0xa000000 && n<=4096);
    memcpy(dst,mem+a,n);
    return PILOT_STATUS_OK;
}
static PilotStatus wr(uint64_t a, const void *src, size_t n) {
    assert(a>=0x1ac1000 && a+n<=0x1acd700 && n<=4096);
    memcpy(mem+a,src,n);
    return PILOT_STATUS_OK;
}
static PilotStatus patch(uint64_t a,const void *old,const void *src,size_t n) {
    if (old && memcmp(mem+a,old,n)) return PILOT_STATUS_CONFLICT;
    if (a>=0x1ac1000) return wr(a,src,n);
    assert(a>=0x17bdca4 && a+n<=0x17c2000);
    if (++publishes==fail_at) return PILOT_STATUS_CONFLICT;
    memcpy(mem+a,src,n);
    return PILOT_STATUS_OK;
}
static PilotStatus log_line(const char *s) { puts(s); return PILOT_STATUS_OK; }
static uint32_t word(unsigned a) { uint32_t v; rd(a,&v,4); return v; }

/* Independent absolute-pixel comparison, including the overlap of both lanes. */
static void check_pixels(unsigned b, unsigned lane, unsigned addr, unsigned bytes) {
    const unsigned x0=lane ? 2782 : 134, width=lane ? 3328 : 3304;
    static unsigned char pixels[3884][3328];
    memset(pixels,0,sizeof(pixels));
    for (unsigned id=18;id<=20;id+=2) {
        unsigned desc=b+0x978+8*id, start=word(b+8)+word(desc);
        for (unsigned j=0;j<word(desc+4);j+=4) {
            unsigned v=word(start+j);
            if (v==0x3ffeffe0) break;
            unsigned y=(v>>16)-214;
            for (unsigned k=0;k<4;++k) {
                unsigned x=(id==18 ? 0 : 3128)+((v>>4)&4095)*4+k-x0;
                if (x<width && y<3884 && (v&(1u<<k))) pixels[y][x]=1;
            }
        }
    }
    for (unsigned j=0;j<bytes;j+=4) {
        unsigned v=word(addr+j);
        if (v==0x3ffeffe0) break;
        for (unsigned k=0;k<4;++k) if (v&(1u<<k)) {
            unsigned x=((v>>4)&4095)*4+k, y=v>>16;
            assert(x<width && y<3884 && pixels[y][x]);
            pixels[y][x]=0;
        }
    }
    for (unsigned y=0;y<3884;++y)
        for (unsigned x=0;x<width;++x) assert(!pixels[y][x]);
}

int main(int argc,char **argv) {
    assert(argc==2);
    mem=calloc(1,0xa000000);
    assert(mem);
    DIR *d=opendir(argv[1]);
    assert(d);
    struct dirent *e;
    while ((e=readdir(d))) {
        unsigned a;
        if (strlen(e->d_name)!=12 || strcmp(e->d_name+8,".bin") ||
            sscanf(e->d_name,"%8x",&a)!=1) continue;
        char path[1024];
        snprintf(path,sizeof(path),"%s/%s",argv[1],e->d_name);
        FILE *f=fopen(path,"rb");
        assert(f && a<0xa000000-4096);
        assert(fread(mem+a,1,4096,f)>0);
        fclose(f);
    }
    closedir(d);
    const unsigned banks[]={0x17bdca4,0x17bfd94};
    for (unsigned i=0;i<2;++i) mem[banks[i]+16]=25;
    PilotCpMemApi cp={.read=rd,.write=wr,.patch=patch};
    PilotLogApi log={.print=log_line};
    PilotApi api={.cp_mem=&cp,.log=&log};
    unsigned char original[0x4000];
    memcpy(original,mem+banks[0],sizeof(original));
    for (unsigned attempt=1;attempt<=9;++attempt) {
        publishes=0;
        fail_at=attempt;
        vmod_patch_begin(&api);
        if (attempt<=8) {
            assert(!vmod_ddx_apply(&api,1));
            assert(vmod_patch_rollback(0));
        } else {
            assert(vmod_ddx_apply(&api,1));
            vmod_patch_end();
            vmod_patch_begin(&api);
            fail_at=0;
            assert(vmod_ddx_apply(&api,1));
            assert(!vmod_patch_checkpoint());
            unsigned expected[]={974,993,161,213};
            for (unsigned i=0;i<4;++i) {
                unsigned b=banks[i/2], idx=5+i%2, a=b+0x978+idx*8;
                unsigned addr=word(b+8)+word(a), n=word(a+4), count=0;
                assert(addr>=0x1ac1000 && addr+n<=0x1acd700);
                assert((word(b+0x12d8+12*idx+4)&65535)==214);
                assert((word(b+0x12d8+12*idx+8)&65535)==3884);
                for (unsigned j=0;j<n;j+=4) {
                    unsigned v=word(addr+j);
                    if (v==0x3ffeffe0) break;
                    assert((v>>16)<3884);
                    count+=__builtin_popcount(v&15);
                }
                assert(count==expected[i]);
                check_pixels(b,i%2,addr,n);
            }
            assert(vmod_ddx_apply(&api,0));
            assert(vmod_patch_rollback(0));
            assert(vmod_ddx_apply(&api,0));
        }
        vmod_patch_end();
        assert(!memcmp(original,mem+banks[0],sizeof(original)));
    }
    mem[word(banks[0]+8)+word(banks[0]+0x978+40)]^=1;
    vmod_patch_begin(&api);
    assert(!vmod_ddx_apply(&api,1) && !vmod_patch_checkpoint());
    vmod_patch_end();
    free(mem);
    puts("DDX replay passed");
}
