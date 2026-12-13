/* A6700 In-Camera OpenGate Playback Support (4K/2K Always-On + 50p/60p DMM/Pool Fix)
 *
 * Combines:
 *   1. libmpr.so permanent CompareResolution (0x15E4E4/F4) + XavcsMovieReader >4096px guard.
 *   2. libmpr.so .got.plt hook on MoviePlayer::PbStart (0x2ABA18) & ChangeContents (0x2AA4C8):
 *      - Inspects MP4 stsd + avcC SPS width via Fsys_Open/Read/Seek/Close (<2 KB I/O).
 *      - Rejects >4096px (5.76K/6K) cleanly before Codec::DecOpen (avoids CP lockup).
 *      - Self-heals av-cam.bin & CP DMM 0x369 right before <=4096px playback (standby/wake safe).
 *   3. av-cam.bin 6-page + data-page patcher (with 2 MB VA alias & AArch64 I-cache sync):
 *      - Unlocks 3840x2560 / 1920x1280 decode & aspect ratio.
 *      - Bumps 4 YC pool cutoffs (8,847,361 -> 9,945,089 px) so 3840x2560 routes to
 *        the 15-buffer 0x369 pool instead of the 8-buffer 8K 0x498 pool (which starved at 50p/60p).
 *      - Raises sfmc_dec_output_video underflow tolerance (0 -> 3 VSYNCs).
 *   4. CP DMM div#67 (mem_id 0x369, key 0x04AB) atomic resize:
 *      - Shrinks 8 -> 7 units per bank FIRST, then expands each unit 12.66 MB -> 14.50 MB
 *        (7 x 14.50 = 101.50 MB <= 102 MB bank, 21 physical buffers for 14.0625 MB 4K OG YC).
 */
#define _GNU_SOURCE
#include "og_playback.h"
#include "og_playback_mp4.h"
#include "a6700_avdec8k_sites.h"
#include "a6700_dmmyc_sites.h"
#include "pilot_ui.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t  i64;

#define AVCAM_BASE_PHYS            0x401000000ULL
#define CP_KPRINT_VA               0x000E0000ULL
#define CP_KPRINT_LEN              0x00020000u
#define AD_PAGE                    0x1000UL
#define AD_NC                      (sizeof(ad_code) / sizeof(ad_code[0]))
#define AD_ND                      (sizeof(ad_data) / sizeof(ad_data[0]))

#define MPR_GOT_PBSTART_OFF        0x2ABA18ULL
#define MPR_GOT_CHANGECONTENTS_OFF 0x2AA4C8ULL
#define MPR_FN_PBSTART_OFF         0x0E05F0ULL
#define MPR_FN_CHANGECONTENTS_OFF  0x0DEE40ULL

typedef int (*mpr_pb_fn)(const void *in_param);
typedef int (*fsys_open_fn)(const char *path, void **handle_out, int flags);
typedef int (*fsys_read_fn)(void *handle, void *buffer, size_t length);
typedef int (*fsys_seek_fn)(void *handle, i64 offset, int whence, i64 *pos_out);
typedef int (*fsys_close_fn)(void *handle);

static pthread_mutex_t g_pb4k_lock  = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_dmmyc_lock = PTHREAD_MUTEX_INITIALIZER;

static const PilotApi *g_pb_api               = NULL;
static mpr_pb_fn       g_orig_pb_start        = NULL;
static mpr_pb_fn       g_orig_change_contents = NULL;
static fsys_open_fn    g_fsys_open            = NULL;
static fsys_read_fn    g_fsys_read            = NULL;
static fsys_seek_fn    g_fsys_seek            = NULL;
static fsys_close_fn   g_fsys_close           = NULL;
static int             g_got_installed        = 0;

static void pb_set_err(char *err, size_t cap, const char *fmt, ...) {
    if (!err || cap == 0u)
        return;
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

static int pb_cmdline_has_avcam(void) {
    char buf[2048];
    int fd = open("/proc/cmdline", O_RDONLY);
    if (fd < 0)
        return 0;
    ssize_t n = read(fd, buf, sizeof(buf) - 1u);
    close(fd);
    if (n <= 0)
        return 0;
    buf[n] = '\0';
    return strstr(buf, "0x01000000@0x401000000") != NULL;
}

static int pb_ap_write(u64 base, u64 off, const u8 *exp, const u8 *rep, size_t len, int is_exec) {
    if (!base || !rep || len == 0u)
        return 0;
    u8 *dst = (u8 *)(uintptr_t)(base + off);
    if (memcmp(dst, rep, len) == 0)
        return 1;
    if (exp && memcmp(dst, exp, len) != 0)
        return 0;

    u64 addr = base + off;
    u64 page = addr & ~(PM_PAGE_SIZE - 1ULL);
    size_t span = (size_t)(((addr - page) + len + PM_PAGE_SIZE - 1ULL) & ~(PM_PAGE_SIZE - 1ULL));
    int rw_prot = is_exec ? (PROT_READ | PROT_WRITE | PROT_EXEC) : (PROT_READ | PROT_WRITE);
    int ro_prot = is_exec ? (PROT_READ | PROT_EXEC) : PROT_READ;

    if (mprotect((void *)(uintptr_t)page, span, rw_prot) != 0)
        return 0;
    memcpy(dst, rep, len);
    if (is_exec)
        __builtin___clear_cache((char *)dst, (char *)(dst + len));
    int restored = mprotect((void *)(uintptr_t)page, span, ro_prot) == 0;
    return restored && memcmp(dst, rep, len) == 0;
}

/* =========================================================================
 *  av-cam.bin 6-Page + Data-Page Cache-Coherent Patcher
 * ========================================================================= */
static int ad_eq(const u8 *a, const volatile u8 *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i])
            return 0;
    }
    return 1;
}

static u64 ad_ctr(void) {
#if defined(__aarch64__)
    u64 v;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(v));
    return v;
#else
    return (3ULL << 14);
#endif
}

static void ad_sync_all(volatile u8 *const codes[AD_NC_PAGES]) {
#if defined(__aarch64__)
    for (size_t i = 0; i < AD_NC; ++i) {
        u8 pi = ad_code[i].page_idx;
        __asm__ volatile("dc cvau, %0" : : "r"(codes[pi] + (ad_code[i].off - ad_code_pages[pi])) : "memory");
    }
    __asm__ volatile("dsb ish" : : : "memory");
    for (size_t i = 0; i < AD_NC; ++i) {
        u8 pi = ad_code[i].page_idx;
        __asm__ volatile("ic ivau, %0" : : "r"(codes[pi] + (ad_code[i].off - ad_code_pages[pi])) : "memory");
    }
    __asm__ volatile("dsb ish" : : : "memory");
    __asm__ volatile("isb" : : : "memory");
#else
    (void)codes;
#endif
}

static int ad_is(const volatile u8 *mem, u64 page, int fd, const struct ad_site *e, const u8 *want) {
    u8 kv[4];
    return ad_eq(want, mem + (e->off - page), 4u) &&
           pread(fd, kv, 4u, (off_t)(AVCAM_BASE_PHYS + e->off)) == 4 &&
           memcmp(want, kv, 4u) == 0;
}

static int ad_fast_all_target(int fd, int enable) {
    u8 kv[4];
    for (size_t i = 0; i < AD_NC; ++i) {
        const struct ad_site *e = &ad_code[i];
        const u8 *want = enable ? e->changed : e->stock;
        if (pread(fd, kv, 4u, (off_t)(AVCAM_BASE_PHYS + e->off)) != 4 ||
            memcmp(kv, want, 4u) != 0)
            return 0;
    }
    for (size_t i = 0; i < AD_ND; ++i) {
        const struct ad_site *e = &ad_data[i];
        if (!e->kind)
            continue;
        const u8 *want = enable ? e->changed : e->stock;
        if (pread(fd, kv, 4u, (off_t)(AVCAM_BASE_PHYS + e->off)) != 4 ||
            memcmp(kv, want, 4u) != 0)
            return 0;
    }
    return 1;
}

static int pb_apply_avcam_locked(const PilotApi *api, int enable, char *err, size_t err_cap) {
    if (!pb_cmdline_has_avcam()) {
        pb_set_err(err, err_cap, "PB4K_CMDLINE_FAIL");
        return -1;
    }
    u32 l1ip = (u32)(ad_ctr() >> 14) & 3u;
    if (l1ip < 2u) {
        pb_set_err(err, err_cap, "PB4K_ICACHE_UNSUP");
        return -1;
    }

    int fd = open("/dev/mem", O_RDWR);
    if (fd < 0) {
        pb_set_err(err, err_cap, "PB4K_DEVMEM_FAIL");
        return -1;
    }

    if (ad_fast_all_target(fd, enable)) {
        close(fd);
        return 0;
    }

    void *res[AD_NC_PAGES];
    volatile u8 *codes[AD_NC_PAGES];
    for (u32 pi = 0; pi < AD_NC_PAGES; ++pi) {
        res[pi] = MAP_FAILED;
        codes[pi] = NULL;
    }
    void *dmap = MAP_FAILED;

    for (u32 pi = 0; pi < AD_NC_PAGES; ++pi) {
        void *r = mmap(NULL, AD_ALIGN + AD_PAGE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (r == MAP_FAILED) {
            pb_set_err(err, err_cap, "PB4K_RESERVE_FAIL");
            goto fail_clean;
        }
        res[pi] = r;
        u64 want = (AD_KVA + ad_code_pages[pi]) & (AD_ALIGN - 1UL);
        u64 va = (u64)(uintptr_t)r + ((want - (u64)(uintptr_t)r) & (AD_ALIGN - 1UL));
        void *c = mmap((void *)(uintptr_t)va, AD_PAGE, PROT_READ | PROT_WRITE,
                       MAP_SHARED | MAP_FIXED, fd, (off_t)(AVCAM_BASE_PHYS + ad_code_pages[pi]));
        if (c == MAP_FAILED || (u64)(uintptr_t)c != va) {
            pb_set_err(err, err_cap, "PB4K_ALIAS_MMAP_FAIL");
            goto fail_clean;
        }
        codes[pi] = (volatile u8 *)c;
    }

    dmap = mmap(NULL, AD_PAGE, PROT_READ | PROT_WRITE, MAP_SHARED,
                fd, (off_t)(AVCAM_BASE_PHYS + AD_DATA_PAGE));
    if (dmap == MAP_FAILED) {
        pb_set_err(err, err_cap, "PB4K_DATA_MMAP_FAIL");
        goto fail_clean;
    }
    volatile u8 *data = (volatile u8 *)dmap;

    static u8 kpage[AD_PAGE];
    u8 do_c[32] = {0};
    u8 do_d[16] = {0};
    u32 todo = 0;

    for (u32 pi = 0; pi < AD_NC_PAGES; ++pi) {
        u64 page = ad_code_pages[pi];
        const volatile u8 *mem = codes[pi];
        const u8 *file_pg = ad_code_files[pi];
        if (pread(fd, kpage, AD_PAGE, (off_t)(AVCAM_BASE_PHYS + page)) != (ssize_t)AD_PAGE) {
            pb_set_err(err, err_cap, "PB4K_CODE_RD_FAIL");
            goto fail_clean;
        }
        for (size_t k = 0; k < AD_PAGE; ++k) {
            if (mem[k] != kpage[k]) {
                pb_set_err(err, err_cap, "PB4K_CODE_VIEW_MISMATCH");
                goto fail_clean;
            }
            int in_site = 0;
            for (size_t i = 0; i < AD_NC; ++i) {
                if (ad_code[i].page_idx == pi &&
                    page + k >= ad_code[i].off && page + k < ad_code[i].off + ad_code[i].len) {
                    in_site = 1;
                    break;
                }
            }
            if (!in_site && kpage[k] != file_pg[k]) {
                pb_set_err(err, err_cap, "PB4K_CODE_GUARD_MISMATCH");
                goto fail_clean;
            }
        }
    }

    for (size_t i = 0; i < AD_NC; ++i) {
        const struct ad_site *e = &ad_code[i];
        const u8 *from = enable ? e->stock : e->changed;
        const u8 *to   = enable ? e->changed : e->stock;
        const volatile u8 *mem = codes[e->page_idx] + (e->off - ad_code_pages[e->page_idx]);
        if (ad_eq(from, mem, 4u)) {
            do_c[i] = 1;
            todo++;
        } else if (!ad_eq(to, mem, 4u)) {
            pb_set_err(err, err_cap, "PB4K_CODE_UNEXPECTED");
            goto fail_clean;
        }
    }

    for (size_t i = 0; i < AD_ND; ++i) {
        const struct ad_site *e = &ad_data[i];
        const volatile u8 *mem = data + (e->off - AD_DATA_PAGE);
        u8 kv[16];
        if (pread(fd, kv, e->len, (off_t)(AVCAM_BASE_PHYS + e->off)) != (ssize_t)e->len ||
            !ad_eq(kv, mem, e->len)) {
            pb_set_err(err, err_cap, "PB4K_DATA_VIEW_MISMATCH");
            goto fail_clean;
        }
        if (!e->kind) {
            if (!ad_eq(e->stock, mem, e->len)) {
                pb_set_err(err, err_cap, "PB4K_DATA_GUARD_MISMATCH");
                goto fail_clean;
            }
            continue;
        }
        const u8 *from = enable ? e->stock : e->changed;
        const u8 *to   = enable ? e->changed : e->stock;
        if (ad_eq(from, mem, 4u)) {
            do_d[i] = 1;
            todo++;
        } else if (!ad_eq(to, mem, 4u)) {
            pb_set_err(err, err_cap, "PB4K_DATA_UNEXPECTED");
            goto fail_clean;
        }
    }

    ad_sync_all(codes);
    if (todo == 0u) {
        munmap(dmap, AD_PAGE);
        for (u32 pi = 0; pi < AD_NC_PAGES; ++pi)
            munmap(res[pi], AD_ALIGN + AD_PAGE);
        close(fd);
        return 0;
    }

    int ok = 1;
    if (enable) {
        for (size_t i = 0; i < AD_NC && ok; ++i) {
            if (do_c[i] != 1) continue;
            const struct ad_site *e = &ad_code[i];
            u64 page = ad_code_pages[e->page_idx];
            do_c[i] = 2;
            *(volatile u32 *)(codes[e->page_idx] + (e->off - page)) = pm_rd_u32(e->changed, 0u);
            if (!ad_is(codes[e->page_idx], page, fd, e, e->changed)) ok = 0;
        }
        ad_sync_all(codes);
        for (size_t i = 0; i < AD_ND && ok; ++i) {
            if (do_d[i] != 1) continue;
            const struct ad_site *e = &ad_data[i];
            do_d[i] = 2;
            *(volatile u32 *)(data + (e->off - AD_DATA_PAGE)) = pm_rd_u32(e->changed, 0u);
            if (!ad_is(data, AD_DATA_PAGE, fd, e, e->changed)) ok = 0;
        }
    } else {
        for (size_t i = 0; i < AD_ND && ok; ++i) {
            if (do_d[i] != 1) continue;
            const struct ad_site *e = &ad_data[i];
            do_d[i] = 2;
            *(volatile u32 *)(data + (e->off - AD_DATA_PAGE)) = pm_rd_u32(e->stock, 0u);
            if (!ad_is(data, AD_DATA_PAGE, fd, e, e->stock)) ok = 0;
        }
        for (size_t i = 0; i < AD_NC && ok; ++i) {
            if (do_c[i] != 1) continue;
            const struct ad_site *e = &ad_code[i];
            u64 page = ad_code_pages[e->page_idx];
            do_c[i] = 2;
            *(volatile u32 *)(codes[e->page_idx] + (e->off - page)) = pm_rd_u32(e->stock, 0u);
            if (!ad_is(codes[e->page_idx], page, fd, e, e->stock)) ok = 0;
        }
        ad_sync_all(codes);
    }

    if (ok) {
        munmap(dmap, AD_PAGE);
        for (u32 pi = 0; pi < AD_NC_PAGES; ++pi)
            munmap(res[pi], AD_ALIGN + AD_PAGE);
        close(fd);
        if (api) {
            char line[64];
            snprintf(line, sizeof(line), "VMOD_PB4K_PATCHED en=%d todo=%u", enable ? 1 : 0, (unsigned)todo);
            pm_emit_log(api, line);
        }
        return 0;
    }

    for (size_t i = 0; i < AD_ND; ++i) {
        if (do_d[i] != 2) continue;
        const struct ad_site *e = &ad_data[i];
        const u8 *from = enable ? e->stock : e->changed;
        *(volatile u32 *)(data + (e->off - AD_DATA_PAGE)) = pm_rd_u32(from, 0u);
    }
    for (size_t i = 0; i < AD_NC; ++i) {
        if (do_c[i] != 2) continue;
        const struct ad_site *e = &ad_code[i];
        u64 page = ad_code_pages[e->page_idx];
        const u8 *from = enable ? e->stock : e->changed;
        *(volatile u32 *)(codes[e->page_idx] + (e->off - page)) = pm_rd_u32(from, 0u);
    }
    ad_sync_all(codes);
    pb_set_err(err, err_cap, "PB4K_WR_ROLLED_BACK");

fail_clean:
    if (dmap != MAP_FAILED)
        munmap(dmap, AD_PAGE);
    for (u32 pi = 0; pi < AD_NC_PAGES; ++pi) {
        if (res[pi] != MAP_FAILED)
            munmap(res[pi], AD_ALIGN + AD_PAGE);
    }
    close(fd);
    return -1;
}

int vmod_pb_apply_avcam(const PilotApi *api, int enable, char *err, size_t err_cap) {
    pthread_mutex_lock(&g_pb4k_lock);
    int rc = pb_apply_avcam_locked(api, enable, err, err_cap);
    pthread_mutex_unlock(&g_pb4k_lock);
    return rc;
}

/* =========================================================================
 *  CP DMM div#67 (mem_id 0x369, key 0x04AB): 8x12.66MB <-> 7x14.50MB
 * ========================================================================= */
static int dmmyc_verify_guards(const PilotApi *api, char *err, size_t err_cap) {
    u8 rec[20];
    for (size_t k = 0; k < 9u; ++k) {
        if (api->cp_mem->read(dmmyc_recs[k].address, rec, 20u) != PILOT_STATUS_OK) {
            pb_set_err(err, err_cap, "DMMYC_REC_RD_FAIL");
            return -1;
        }
        if (k < 7u) {
            for (u32 j = 0; j < 20u; ++j) {
                if (j >= 12u && j < 16u)
                    continue;
                if (rec[j] != dmmyc_recs[k].file[j]) {
                    pb_set_err(err, err_cap, "DMMYC_REC_GUARD_MISMATCH");
                    return -1;
                }
            }
        } else if (k == 7u) {
            if (memcmp(rec, dmmyc_term_stock, 20u) != 0 &&
                memcmp(rec, dmmyc_term_changed, 20u) != 0) {
                pb_set_err(err, err_cap, "DMMYC_TERM_GUARD_MISMATCH");
                return -1;
            }
        } else if (memcmp(rec, dmmyc_recs[k].file, 20u) != 0) {
            pb_set_err(err, err_cap, "DMMYC_END_GUARD_MISMATCH");
            return -1;
        }
    }

    for (size_t k = 0; k < 3u; ++k) {
        if (api->cp_mem->read(dmmyc_parents[k].address, rec, 20u) != PILOT_STATUS_OK ||
            memcmp(rec, dmmyc_parents[k].file, 20u) != 0) {
            pb_set_err(err, err_cap, "DMMYC_PARENT_GUARD_MISMATCH");
            return -1;
        }
        if ((u64)DMMYC_UNIT_COUNT * DMMYC_UNIT_SIZE > pm_rd_u32(rec, 12u)) {
            pb_set_err(err, err_cap, "DMMYC_PARENT_TOO_SMALL");
            return -1;
        }
    }
    return 0;
}

static int pb_apply_dmmyc_locked(const PilotApi *api, int enable, char *err, size_t err_cap) {
    if (!api || !api->cp_mem || !api->cp_mem->read || !api->cp_mem->patch) {
        pb_set_err(err, err_cap, "DMMYC_NO_CP_API");
        return -1;
    }

    u8 cur4[4], cur20[20];
    int all_target = 1;
    const u8 *term_to = enable ? dmmyc_term_changed : dmmyc_term_stock;
    if (api->cp_mem->read(DMMYC_TERM_ADDR, cur20, 20u) != PILOT_STATUS_OK) {
        pb_set_err(err, err_cap, "DMMYC_TERM_RD_FAIL");
        return -1;
    }
    if (memcmp(cur20, term_to, 20u) != 0)
        all_target = 0;

    for (size_t i = 0; i < 7u && all_target; ++i) {
        const u8 *to = enable ? dmmyc_sz_sites[i].changed : dmmyc_sz_sites[i].stock;
        if (api->cp_mem->read(dmmyc_sz_sites[i].address, cur4, 4u) != PILOT_STATUS_OK) {
            pb_set_err(err, err_cap, "DMMYC_SZ_RD_FAIL");
            return -1;
        }
        if (memcmp(cur4, to, 4u) != 0)
            all_target = 0;
    }
    if (all_target)
        return 0;

    if (dmmyc_verify_guards(api, err, err_cap) != 0)
        return -1;

    for (size_t i = 0; i < 7u; ++i) {
        const u8 *from = enable ? dmmyc_sz_sites[i].stock : dmmyc_sz_sites[i].changed;
        const u8 *to   = enable ? dmmyc_sz_sites[i].changed : dmmyc_sz_sites[i].stock;
        if (api->cp_mem->read(dmmyc_sz_sites[i].address, cur4, 4u) != PILOT_STATUS_OK) {
            pb_set_err(err, err_cap, "DMMYC_P1_RD_FAIL");
            return -1;
        }
        if (memcmp(cur4, from, 4u) != 0 && memcmp(cur4, to, 4u) != 0) {
            pb_set_err(err, err_cap, "DMMYC_SITE_UNEXPECTED");
            return -1;
        }
    }

    if (enable) {
        /* Shrink 8->7 FIRST so bank usage never exceeds 102 MB at any step. */
        if (api->cp_mem->patch(DMMYC_TERM_ADDR, dmmyc_term_stock, dmmyc_term_changed, 20u) != PILOT_STATUS_OK) {
            pb_set_err(err, err_cap, "DMMYC_TERM_WR_FAIL");
            return -1;
        }
        for (size_t i = 0; i < 7u; ++i) {
            if (api->cp_mem->patch(dmmyc_sz_sites[i].address,
                                   dmmyc_sz_sites[i].stock, dmmyc_sz_sites[i].changed, 4u) != PILOT_STATUS_OK) {
                for (size_t r = 0; r < i; ++r) {
                    (void)api->cp_mem->patch(dmmyc_sz_sites[r].address,
                                             dmmyc_sz_sites[r].changed, dmmyc_sz_sites[r].stock, 4u);
                }
                (void)api->cp_mem->patch(DMMYC_TERM_ADDR, dmmyc_term_changed, dmmyc_term_stock, 20u);
                pb_set_err(err, err_cap, "DMMYC_WR_ROLLED_BACK");
                return -1;
            }
        }
    } else {
        for (size_t i = 0; i < 7u; ++i) {
            if (api->cp_mem->patch(dmmyc_sz_sites[i].address,
                                   dmmyc_sz_sites[i].changed, dmmyc_sz_sites[i].stock, 4u) != PILOT_STATUS_OK) {
                pb_set_err(err, err_cap, "DMMYC_UN_SZ_FAIL");
                return -1;
            }
        }
        if (api->cp_mem->patch(DMMYC_TERM_ADDR, dmmyc_term_changed, dmmyc_term_stock, 20u) != PILOT_STATUS_OK) {
            pb_set_err(err, err_cap, "DMMYC_UN_TERM_FAIL");
            return -1;
        }
    }
    return 0;
}

int vmod_pb_apply_dmmyc(const PilotApi *api, int enable, char *err, size_t err_cap) {
    pthread_mutex_lock(&g_dmmyc_lock);
    int rc = pb_apply_dmmyc_locked(api, enable, err, err_cap);
    pthread_mutex_unlock(&g_dmmyc_lock);
    return rc;
}

/* =========================================================================
 *  MP4 File Inspection & .got.plt Guard + Self-Heal Hook
 * ========================================================================= */
static int pb_fsys_read_cb(void *ctx, u64 off, u8 *buf, size_t len) {
    void *h = ctx;
    i64 pos = 0;
    if (g_fsys_seek(h, (i64)off, 0 /* SEEK_SET */, &pos) != 0)
        return -1;
    size_t got = 0;
    while (got < len) {
        int n = g_fsys_read(h, buf + got, len - got);
        if (n <= 0)
            return -1;
        got += (size_t)n;
    }
    return 0;
}

static int inspect_mp4_dims(const char *path, struct vmod_mp4_dims *out) {
    memset(out, 0, sizeof(*out));
    if (!path || !path[0] || !g_fsys_open || !g_fsys_read || !g_fsys_seek || !g_fsys_close)
        return -1;
    void *h = NULL;
    if (g_fsys_open(path, &h, 1 /* READ */) != 0 || !h)
        return -1;
    i64 fsize = 0;
    if (g_fsys_seek(h, 0, 2 /* SEEK_END */, &fsize) != 0 || fsize <= 16) {
        (void)g_fsys_close(h);
        return -1;
    }
    vmod_mp4_walk_boxes(pb_fsys_read_cb, h, 0ULL, (u64)fsize, 0, out);
    (void)g_fsys_close(h);
    return 0;
}

static void dump_cp_kprint_on_pb_fail(const PilotApi *api, const char *fn, int ret) {
    if (!api || !api->cp_mem || !api->cp_mem->read || !api->file || !api->file->write_bytes)
        return;
    u8 *buf = (u8 *)malloc(CP_KPRINT_LEN);
    if (!buf)
        return;
    PilotStatus rc = PILOT_STATUS_OK;
    for (u32 off = 0u; off < CP_KPRINT_LEN; off += 0x1000u) {
        rc = api->cp_mem->read(CP_KPRINT_VA + off, buf + off, 0x1000u);
        if (rc != PILOT_STATUS_OK)
            break;
    }
    if (rc == PILOT_STATUS_OK)
        rc = api->file->write_bytes(api->file, "cp_kprint.txt", buf, CP_KPRINT_LEN);
    free(buf);
    char line[128];
    snprintf(line, sizeof(line), "VMOD_PB_KPRINT_DUMP fn=%s ret=%d rc=%d", fn, ret, (int)rc);
    pm_emit_log(api, line);
}

static int vmod_pb_dispatch(const char *fn, mpr_pb_fn orig, const void *in_param) {
    struct vmod_mp4_dims dims;
    memset(&dims, 0, sizeof(dims));
    const char *path = NULL;
    int inspected = 0;

    if (in_param) {
        path = *(const char *const *)in_param;
        if (path && (uintptr_t)path >= 0x10000UL)
            inspected = (inspect_mp4_dims(path, &dims) == 0);
    }

    u32 max_w = (dims.sps_w > dims.box_w) ? dims.sps_w : dims.box_w;
    if (max_w > 4096u) {
        if (g_pb_api) {
            char line[224];
            snprintf(line, sizeof(line), "VMOD_PB_REJECT fn=%s w=%u(box=%u,sps=%u) path=%.96s",
                     fn, max_w, dims.box_w, dims.sps_w, path ? path : "");
            pm_emit_log(g_pb_api, line);
        }
        const char *msg = "5.76K/6K: Cannot play in-camera (use DaVinci/PC)";
        if (pilot_ui_show_text(msg, 4000u) != PILOT_STATUS_OK)
            pm_toast_show("vmod", 0, 36, 480, 32, msg, 4000u);
        return 2;
    }

    int pb4k_rc = 0, dmm_rc = 0;
    char pb4k_err[32] = {0}, dmm_err[32] = {0};
    if (g_pb_api) {
        pb4k_rc = vmod_pb_apply_avcam(g_pb_api, 1, pb4k_err, sizeof(pb4k_err));
        dmm_rc  = vmod_pb_apply_dmmyc(g_pb_api, 1, dmm_err, sizeof(dmm_err));
    }

    int ret = orig ? orig(in_param) : 2;
    if (g_pb_api) {
        u32 fcc = dims.codec_fcc;
        char c0 = (char)((fcc >> 24) & 0xFFu);
        char c1 = (char)((fcc >> 16) & 0xFFu);
        char c2 = (char)((fcc >>  8) & 0xFFu);
        char c3 = (char)(fcc & 0xFFu);
        if (!fcc) { c0 = '-'; c1 = '-'; c2 = '-'; c3 = '-'; }
        char line[224];
        snprintf(line, sizeof(line),
                 "VMOD_PB_PLAY fn=%s insp=%d fcc=%c%c%c%c w=%u(box=%u,sps=%u) h=%u pb4k=%d(%s) dmmyc=%d(%s) ret=%d",
                 fn, inspected, c0, c1, c2, c3, max_w, dims.box_w, dims.sps_w, dims.box_h,
                 pb4k_rc, pb4k_rc == 0 ? "OK" : pb4k_err,
                 dmm_rc,  dmm_rc  == 0 ? "OK" : dmm_err, ret);
        pm_emit_log(g_pb_api, line);
        if (ret != 0)
            dump_cp_kprint_on_pb_fail(g_pb_api, fn, ret);
    }
    return ret;
}

static int hook_pb_start(const void *in_param) {
    return vmod_pb_dispatch("PbStart", g_orig_pb_start, in_param);
}

static int hook_change_contents(const void *in_param) {
    return vmod_pb_dispatch("ChangeContents", g_orig_change_contents, in_param);
}

static int patch_got_slot(u64 slot_va, void *new_fn) {
    u64 page = slot_va & ~(PM_PAGE_SIZE - 1ULL);
    if (mprotect((void *)(uintptr_t)page, (size_t)PM_PAGE_SIZE, PROT_READ | PROT_WRITE) != 0)
        return -1;
    *(void *volatile *)(uintptr_t)slot_va = new_fn;
#if defined(__aarch64__)
    __asm__ volatile("dsb ish" : : : "memory");
#endif
    return (*(void *volatile *)(uintptr_t)slot_va == new_fn) ? 0 : -1;
}

static int install_mpr_pb_patches(u64 base, int *got_ok) {
    static const struct { u64 off; u8 len; u8 exp[24]; u8 rep[24]; } mpr_pb[] = {
        /* 4K CompareResolution: h >= 2160 (eq -> hs) */
        {0x15e4e4ULL, 4u, {0xe0,0x17,0x9f,0x1a}, {0xe0,0x37,0x9f,0x1a}},
        /* 2K CompareResolution: h >= 1080 (eq -> hs) */
        {0x15e4f4ULL, 4u, {0xe0,0x17,0x9f,0x1a}, {0xe0,0x37,0x9f,0x1a}},
        /* Belt-and-suspenders guard XavcsMovieReader (0x0f1a4c -> unused 8K slot 0x0eaee0) */
        {0x0eaedcULL, 24u,
         {0x61,0xfb,0xff,0x54, 0x7f,0x40,0x46,0x71, 0x60,0x01,0x00,0x54,
          0x60,0x0a,0x9f,0x52, 0xa0,0x03,0xa0,0x72, 0x7f,0x00,0x00,0x6b},
         {0xdb,0xff,0xff,0x17, 0x29,0x38,0x40,0x79, 0x3f,0x05,0x40,0x71,
          0x09,0x3e,0x03,0x54, 0x40,0x00,0x80,0x52, 0xc0,0x03,0x5f,0xd6}},
        {0x0eaef4ULL, 16u,
         {0xe0,0x00,0x00,0x54, 0x80,0x3b,0x9f,0x52, 0xe0,0x02,0xa0,0x72, 0x7f,0x00,0x00,0x6b},
         {0xe2,0x03,0x00,0x2a, 0x42,0x96,0x03,0x35, 0xd9,0x94,0x03,0x34, 0x85,0x1c,0x00,0x14}},
        {0x0f1a4cULL, 4u, {0x17,0xff,0xff,0x97}, {0x25,0xe5,0xff,0x97}},
        {0x0f210cULL, 4u, {0xe2,0x03,0x00,0x2a}, {0x7a,0xe3,0xff,0x17}},
    };

    int mpr_ok = 1;
    for (size_t i = 0; i < sizeof(mpr_pb) / sizeof(mpr_pb[0]); ++i) {
        if (!pb_ap_write(base, mpr_pb[i].off, mpr_pb[i].exp, mpr_pb[i].rep, mpr_pb[i].len, 1))
            mpr_ok = 0;
    }

    if (!g_fsys_open) {
        g_fsys_open  = (fsys_open_fn)dlsym(RTLD_DEFAULT, "Fsys_Open");
        g_fsys_read  = (fsys_read_fn)dlsym(RTLD_DEFAULT, "Fsys_Read");
        g_fsys_seek  = (fsys_seek_fn)dlsym(RTLD_DEFAULT, "Fsys_Seek");
        g_fsys_close = (fsys_close_fn)dlsym(RTLD_DEFAULT, "Fsys_Close");
    }
    if (!g_orig_pb_start)
        g_orig_pb_start = (mpr_pb_fn)(uintptr_t)(base + MPR_FN_PBSTART_OFF);
    if (!g_orig_change_contents)
        g_orig_change_contents = (mpr_pb_fn)(uintptr_t)(base + MPR_FN_CHANGECONTENTS_OFF);

    if (!g_got_installed &&
        patch_got_slot(base + MPR_GOT_PBSTART_OFF, (void *)(uintptr_t)hook_pb_start) == 0 &&
        patch_got_slot(base + MPR_GOT_CHANGECONTENTS_OFF, (void *)(uintptr_t)hook_change_contents) == 0) {
        g_got_installed = 1;
    }
    *got_ok = g_got_installed;
    return mpr_ok;
}

void vmod_pb_init(const PilotApi *api) {
    if (!api)
        return;
    g_pb_api = api;

    int mpr_ok = 0, got_ok = 0;
    u64 mpr = pm_find_so_base("libmpr.so");
    if (mpr)
        mpr_ok = install_mpr_pb_patches(mpr, &got_ok);

    char av_err[48] = {0}, yc_err[48] = {0};
    int av_rc = vmod_pb_apply_avcam(api, 1, av_err, sizeof(av_err));
    int yc_rc = vmod_pb_apply_dmmyc(api, 1, yc_err, sizeof(yc_err));

    char line[192];
    snprintf(line, sizeof(line),
             "VMOD_PB_ALWAYS_ON mpr=%d got=%d fsys=%d av=%d(%s) dmmyc=%d(%s)",
             mpr_ok, got_ok, (g_fsys_open && g_fsys_read && g_fsys_seek && g_fsys_close) ? 1 : 0,
             av_rc == 0 ? 1 : 0, av_rc == 0 ? "OK" : av_err,
             yc_rc == 0 ? 1 : 0, yc_rc == 0 ? "OK" : yc_err);
    pm_emit_log(api, line);
}

void vmod_pb_reapply(const PilotApi *api, const char *tag) {
    if (!api)
        return;
    char av_err[48] = {0}, yc_err[48] = {0};
    int av_rc = vmod_pb_apply_avcam(api, 1, av_err, sizeof(av_err));
    int yc_rc = vmod_pb_apply_dmmyc(api, 1, yc_err, sizeof(yc_err));
    char line[160];
    snprintf(line, sizeof(line), "VMOD_PB_REAPPLY tag=%s av=%d(%s) dmmyc=%d(%s)",
             tag ? tag : "wake",
             av_rc == 0 ? 1 : 0, av_rc == 0 ? "OK" : av_err,
             yc_rc == 0 ? 1 : 0, yc_rc == 0 ? "OK" : yc_err);
    pm_emit_log(api, line);
}
