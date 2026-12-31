/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
/* FX30 6.01 copies product support into a map before SD modules run.
 * As in Burst, remove only the product contribution, then balance it.
 * No edits to generic inhibition flags or secondary RAW settings. */
typedef unsigned (*raw_query_fn)(unsigned,unsigned,unsigned);
typedef void (*raw_adapt_fn)(void *,unsigned,unsigned);
static int refresh_slots(uint8_t **values,const unsigned *keys,unsigned n,void *manager,
                         unsigned product,raw_query_fn query,raw_adapt_fn adapt)
{
    unsigned changed=0,needed=0;
    for (unsigned i=0;i<n;i++) {
        unsigned before=query(keys[i],product,0);
        if (before>1 || (!values[i] && !before) || (values[i] && *values[i]!=before)) return -1;
        if (!before) needed|=1u<<i;
    }
    if (!needed) return 0;
    adapt(manager,product,0);
    for (unsigned i=0;i<n;i++) if (needed&(1u<<i)) {
        uint8_t expected=0;
        if (!__atomic_compare_exchange_n(values[i],&expected,1,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)) break;
        changed|=1u<<i;
    }
    int ok=changed==needed;
    for (unsigned pass=0;pass<2;pass++) {
        if (pass) adapt(manager,product,1);
        for (unsigned i=0;i<n;i++) if (query(keys[i],product,0)!=1) ok=0;
        if (!ok) {
            if (pass) adapt(manager,product,0);
            int restored=1;
            for (unsigned i=n;i--;) if (changed&(1u<<i)) {
                uint8_t expected=1;
                if (!__atomic_compare_exchange_n(values[i],&expected,0,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)) restored=0;
            }
            adapt(manager,product,1);
            for (unsigned i=0;i<n;i++) if (query(keys[i],product,0)!=!(needed&(1u<<i))) restored=0;
            if (!restored) log_line("raw_bridge: cache rollback conflict");
            return restored ? -1 : -6;
        }
    }
    return (int)changed;
}
static int cache_slots(void)
{
    static const struct fx_anchor a[]={{0x16f0728,0xfb77255b},{0x27022a0,0xe05fb206},{0x295f20c,0xca2d7fdf}};
    if (!fx_check_anchors(g_api,g_appfw,a,COUNT(a))) return -1;
    unsigned product=((fx_get_fn)(g_appfw+a[0].off))();
    uintptr_t map[3],manager=0;
    if (product!=1) return -2;
    int fd=open("/proc/self/mem",O_RDONLY|O_CLOEXEC);
    if (fd<0) return -3;
    /* The SDK's file-backed range need not include the anonymous BSS. */
    if (pread(fd,map,sizeof map,g_appfw+0x8e2bec8)!=sizeof map || !map[0] || !map[1] ||
        pread(fd,&manager,sizeof manager,g_appfw+0x821fbe0)!=sizeof manager || !manager) {
        close(fd);
        return -2;
    }
    raw_query_fn query=(raw_query_fn)(g_appfw+a[2].off);
    /* Stock returns supported for parameters without an override node. */
    static const unsigned keys[]={0x387,0x38d,0x393};
    uint8_t *values[3]={0};
    struct { uint32_t initialized,product; } m;
    struct { uintptr_t next; uint32_t key; uint8_t value; } node;
    uintptr_t ptr=map[2]; int result=-4;
    if (pread(fd,&m,sizeof m,manager+0x78)!=sizeof m || (m.initialized&255)!=1 || m.product!=product) goto done;
    for (unsigned depth=0;ptr && depth<4096;++depth) {
        if ((ptr&7) || pread(fd,&node,sizeof node,ptr)!=sizeof node) break;
        for (unsigned i=0;i<COUNT(keys);++i) if (node.key==keys[i]) {
            if (node.value>1 || values[i]) goto done;
            values[i]=(uint8_t *)(ptr+12);
        }
        ptr=node.next;
    }
    if (!ptr) result=refresh_slots(values,keys,COUNT(keys),(void *)manager,product,query,
                                  (raw_adapt_fn)(g_appfw+a[1].off));
done:
    close(fd);
    return result;
}
