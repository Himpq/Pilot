/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 *
 * 5.76K in-camera playback (routing 5760-wide 10-bit clips via the native 8K
 * stream-property path) references upstream research by Athiril (FX3 3:2
 * playback cause), Seibeltron (working FX3 fix), @yanispap
 * (ArcaneLantern/fx2-open-gate-test#37), Maximapple
 * (ArcaneLantern/zve10ii-open-gate-test#19), and giovaaaaar
 * (giovaaaaar/zve10ii-opengate-windows-notes). See NOTICE.md.
 */
/* A6700 In-Camera OpenGate Playback Support (2K/3K/4K/5.76K + 50p/60p DMM/Pool Fix)
 *
 * Combines:
 *   1. libmpr.so permanent CompareResolution (0x15E4E0/F4) allowing 2K/3K/4K/5.76K/6K.
 *   2. libmpr.so .got.plt hook on MoviePlayer::PbStart (0x2ABA18), ChangeContents (0x2AA4C8),
 *      and ConvertLibSizeAndFrameRateToMprStreamProperty (0x2AA2E0):
 *      - Inspects MP4 stsd + avcC SPS width/profile via Fsys_Open/Read/Seek/Close (<2 KB I/O).
 *      - Allows 10-bit 5760x3840 / 5760x3240 (routed via native 8K stream type 0x3c/0x3b for
 *        23.976/25/29.97p; 50p/60p stay type 0) and rejects 8-bit/unsupported >4096px clips.
 *      - Self-heals av-cam.bin & CP DMM 0x369 right before playback (standby/wake safe).
 *   3. av-cam.bin 6-page + data-page patcher (with 2 MB VA alias & AArch64 I-cache sync):
 *      - Unlocks 3840x2560 / 3072x2048 / 1920x1280 decode & aspect ratio.
 *      - Bumps 4 YC pool cutoffs (8,847,361 -> 9,945,089 px) so 3840x2560 routes to
 *        the 15-buffer 0x369 pool instead of the 8-buffer 8K 0x498 pool (which starved at 50p/60p).
 *      - Raises sfmc_dec_output_video underflow tolerance (0 -> 3 VSYNCs).
 *   4. CP DMM div#67 (mem_id 0x369, key 0x04AB) atomic resize (gated on working CP UIPC write):
 *      - Shrinks 8 -> 7 units per bank FIRST, then expands each unit 12.66 MB -> 14.50 MB
 *        (7 x 14.50 = 101.50 MB <= 102 MB bank, 21 physical buffers for 14.0625 MB 4K OG YC).
 */
#define _GNU_SOURCE
#include "og_playback.h"
#include "og_playback_mp4.h"
#include "a6700_avdec8k_sites.h"
#include "a6700_dmmyc_sites.h"
#include "video_mode_patches.h"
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
#include <time.h>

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
#define MPR_GOT_CONVPROP_OFF       0x2AA2E0ULL
#define MPR_FN_PBSTART_OFF         0x0E05F0ULL
#define MPR_FN_CHANGECONTENTS_OFF  0x0DEE40ULL
#define MPR_FN_CONVPROP_OFF        0x0EAE20ULL

typedef int (*mpr_pb_fn)(const void *in_param);
typedef u32 (*mpr_conv_prop_fn)(void *self, u32 width, u32 height, u32 fps, u32 scan);
typedef int (*fsys_open_fn)(const char *path, void **handle_out, int flags);
typedef int (*fsys_read_fn)(void *handle, void *buffer, size_t length);
typedef int (*fsys_seek_fn)(void *handle, i64 offset, int whence, i64 *pos_out);
typedef int (*fsys_close_fn)(void *handle);

static pthread_mutex_t g_pb4k_lock  = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_dmmyc_lock = PTHREAD_MUTEX_INITIALIZER;

static const PilotApi *g_pb_api               = NULL;
static mpr_pb_fn       g_orig_pb_start        = NULL;
static mpr_pb_fn       g_orig_change_contents = NULL;
static mpr_conv_prop_fn g_orig_conv_prop      = NULL;
static fsys_open_fn    g_fsys_open            = NULL;
static fsys_read_fn    g_fsys_read            = NULL;
static fsys_seek_fn    g_fsys_seek            = NULL;
static fsys_close_fn   g_fsys_close           = NULL;
static int             g_got_installed        = 0;
static int             g_conv_prop_installed  = 0;
static int             g_pb_cp_ready          = 0;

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
    u8 do_c[AD_NC] = {0};
    u8 do_d[AD_ND] = {0};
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

    int cp_lock = -1;
    if (vmod_cp_lock_acquire(&cp_lock) != 0) {
        pb_set_err(err, err_cap, "DMMYC_LOCK_FAIL");
        return -1;
    }

    int ret = -1;
    (void)vmod_cp_dcache_flush_range_locked(api, 0x0257F580u, 0x0257F680u);

    for (size_t i = 0; i < 7u; ++i) {
        const u8 *from = enable ? dmmyc_sz_sites[i].stock : dmmyc_sz_sites[i].changed;
        const u8 *to   = enable ? dmmyc_sz_sites[i].changed : dmmyc_sz_sites[i].stock;
        if (api->cp_mem->read(dmmyc_sz_sites[i].address, cur4, 4u) != PILOT_STATUS_OK) {
            pb_set_err(err, err_cap, "DMMYC_P1_RD_FAIL");
            goto out;
        }
        if (memcmp(cur4, from, 4u) != 0 && memcmp(cur4, to, 4u) != 0) {
            pb_set_err(err, err_cap, "DMMYC_SITE_UNEXPECTED");
            goto out;
        }
    }

    if (enable) {
        /* Shrink 8->7 FIRST so bank usage never exceeds 102 MB at any step. */
        if (api->cp_mem->patch(DMMYC_TERM_ADDR, dmmyc_term_stock, dmmyc_term_changed, 20u) != PILOT_STATUS_OK) {
            pb_set_err(err, err_cap, "DMMYC_TERM_WR_FAIL");
            goto out;
        }
        for (size_t i = 0; i < 7u; ++i) {
            if (api->cp_mem->patch(dmmyc_sz_sites[i].address,
                                   dmmyc_sz_sites[i].stock, dmmyc_sz_sites[i].changed, 4u) != PILOT_STATUS_OK) {
                for (size_t r = 0; r < i; ++r) {
                    (void)api->cp_mem->patch(dmmyc_sz_sites[r].address,
                                             dmmyc_sz_sites[r].changed, dmmyc_sz_sites[r].stock, 4u);
                }
                (void)api->cp_mem->patch(DMMYC_TERM_ADDR, dmmyc_term_changed, dmmyc_term_stock, 20u);
                (void)vmod_cp_dcache_flush_range_locked(api, 0x0257F580u, 0x0257F680u);
                pb_set_err(err, err_cap, "DMMYC_WR_ROLLED_BACK");
                goto out;
            }
        }
    } else {
        for (size_t i = 0; i < 7u; ++i) {
            if (api->cp_mem->patch(dmmyc_sz_sites[i].address,
                                   dmmyc_sz_sites[i].changed, dmmyc_sz_sites[i].stock, 4u) != PILOT_STATUS_OK) {
                (void)vmod_cp_dcache_flush_range_locked(api, 0x0257F580u, 0x0257F680u);
                pb_set_err(err, err_cap, "DMMYC_UN_SZ_FAIL");
                goto out;
            }
        }
        if (api->cp_mem->patch(DMMYC_TERM_ADDR, dmmyc_term_changed, dmmyc_term_stock, 20u) != PILOT_STATUS_OK) {
            (void)vmod_cp_dcache_flush_range_locked(api, 0x0257F580u, 0x0257F680u);
            pb_set_err(err, err_cap, "DMMYC_UN_TERM_FAIL");
            goto out;
        }
    }
    (void)vmod_cp_dcache_flush_range_locked(api, 0x0257F580u, 0x0257F680u);
    ret = 0;
out:
    vmod_cp_lock_release(cp_lock);
    return ret;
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

static u64 pb_trace_start;
static u64 pb_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000u + ts.tv_nsec / 1000000u;
}

static void dump_cp_kprint(const PilotApi *api, const char *fn, int ret, const char *file) {
    if (!api || !api->cp_mem || !api->cp_mem->read)
        return;
    u32 fatal_cnt = 0xFFFFFFFFu;
    PilotStatus rc = api->cp_mem->read(0x016E6C2CULL, &fatal_cnt, sizeof(fatal_cnt));
    char line[160];
    snprintf(line, sizeof(line), "VMOD_CP_FATAL_CNT fn=%s tag=%s ret=%d rc=%d cnt=%u ms=%llu",
             fn, file ? file : "", ret, (int)rc, fatal_cnt, (unsigned long long)pb_ms());
    pm_emit_log(api, line);
}

/* Only the mode worker advances the delayed capture sequence. */
void vmod_pb_trace_tick(const PilotApi *api) {
    static u64 seen;
    static unsigned stage;
    static const unsigned delays[] = {250, 1250, 3200};
    static const char *const files[] = {"pb250.bin", "pb1250.bin", "pb3200.bin"};
    u64 start = __atomic_load_n(&pb_trace_start, __ATOMIC_ACQUIRE);
    if (!start) return;
    if (start != seen) { seen = start; stage = 0; }
    if (stage >= 3) return;
    u64 elapsed = pb_ms() - start;
    if (elapsed > 5000) { stage = 3; return; }
    if (elapsed >= delays[stage])
        dump_cp_kprint(api, "tick", 0, files[stage++]);
}

static int pb_is_5760_10bit_supported(const struct vmod_mp4_dims *dims) {
    if (!dims)
        return 0;
    u32 max_w = (dims->sps_w > dims->box_w) ? dims->sps_w : dims->box_w;
    if (max_w != 5760u)
        return 0;
    if (dims->box_h != 3840u && dims->box_h != 3240u)
        return 0;
    /* HEVC (XAVC HS 4K) is always 10-bit on A6700; H.264 requires High10/High422/High444. */
    if (dims->codec_fcc == 0x68766331u || dims->codec_fcc == 0x68657631u) /* hvc1 / hev1 */
        return 1;
    if (dims->codec_fcc == 0x61766331u || dims->codec_fcc == 0x61766333u) { /* avc1 / avc3 */
        return dims->avc_profile == 110u || dims->avc_profile == 122u || dims->avc_profile == 244u;
    }
    return 0;
}

static int vmod_pb_dispatch(const char *fn, mpr_pb_fn orig, const void *in_param) {
    __atomic_store_n(&pb_trace_start, 0, __ATOMIC_RELEASE);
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
    if (max_w > 4096u && !pb_is_5760_10bit_supported(&dims)) {
        if (g_pb_api) {
            char line[224];
            snprintf(line, sizeof(line), "VMOD_PB_REJECT fn=%s w=%u(box=%u,sps=%u) h=%u prof=%u path=%.96s",
                     fn, max_w, dims.box_w, dims.sps_w, dims.box_h, (unsigned)dims.avc_profile, path ? path : "");
            pm_emit_log(g_pb_api, line);
        }
        const char *msg = "5.76K/6K: Only 10-bit 24/25/30p plays in-camera";
        if (pilot_ui_show_text(msg, 4000u) != PILOT_STATUS_OK)
            pm_toast_show("vmod", 0, 36, 480, 32, msg, 4000u);
        return 2;
    }

    int pb4k_rc = 0, dmm_rc = 0;
    char pb4k_err[32] = {0}, dmm_err[32] = {0};
    if (g_pb_api && __atomic_load_n(&g_pb_cp_ready, __ATOMIC_ACQUIRE)) {
        pb4k_rc = vmod_pb_apply_avcam(g_pb_api, 1, pb4k_err, sizeof(pb4k_err));
        dmm_rc  = vmod_pb_apply_dmmyc(g_pb_api, 1, dmm_err, sizeof(dmm_err));
    }

    int trace = g_pb_api && dims.box_w == 3072u && dims.box_h == 2048u;
    if (trace) {
        dump_cp_kprint(g_pb_api, fn, 0, "pb_before.bin");
        __atomic_store_n(&pb_trace_start, pb_ms(), __ATOMIC_RELEASE);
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
        if (trace || ret != 0)
            dump_cp_kprint(g_pb_api, fn, ret, trace ? "pb_return.bin" : "cp_kprint.txt");
    }
    return ret;
}

static u32 hook_conv_prop(void *self, u32 width, u32 height, u32 fps, u32 scan) {
    u32 eff_w = width;
    if (width == 3072u && height == 2048u)
        eff_w = 3840u;
    else if (width == 5760u && (height == 3840u || height == 3240u))
        eff_w = 7680u; /* Native 8K branch: 0x3c (23.976p) / 0x3b (25p, 29.97p); 50p/60p stay 0. */
    return g_orig_conv_prop ? g_orig_conv_prop(self, eff_w, height, fps, scan) : 0u;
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

/* CompareResolution class 1 has already unpacked height in w1 and width in w3. */
static u32 pb_uhd_dimensions(u32 unused, u32 height, u32 cls, u32 width) {
    (void)unused;
    (void)cls;
    return (width == 3840u && height >= 2160u) ||
           (width == 3072u && height == 2048u) ||
           (width == 5760u && (height == 3840u || height == 3240u));
}

static int install_mpr_pb_patches(u64 base, int *got_ok) {
    static const struct { u64 off; u8 len; u8 exp[24]; u8 rep[24]; } mpr_pb[] = {
        /* 2K CompareResolution: h >= 1080 (eq -> hs) */
        {0x15e4f4ULL, 4u, {0xe0,0x17,0x9f,0x1a}, {0xe0,0x37,0x9f,0x1a}},
    };

    /* Tail branch to the resident playback module, keeping the caller's LR. */
    static const u8 expected[16] = {
        0x3f,0xc0,0x21,0x71,0xe0,0x17,0x9f,0x1a,0x7f,0x00,0x3c,0x71,0xfa,0xff,0xff,0x17
    };
    u8 thunk[16] = {0x50,0,0,0x58,0,0x02,0x1f,0xd6};
    uintptr_t target = (uintptr_t)pb_uhd_dimensions;
    memcpy(thunk + 8, &target, sizeof(target));
    int mpr_ok = pb_ap_write(base, 0x15e4e0, expected, thunk, sizeof(thunk), 1);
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
    if (!g_orig_conv_prop)
        g_orig_conv_prop = (mpr_conv_prop_fn)(uintptr_t)(base + MPR_FN_CONVPROP_OFF);

    if (!g_got_installed &&
        patch_got_slot(base + MPR_GOT_PBSTART_OFF, (void *)(uintptr_t)hook_pb_start) == 0 &&
        patch_got_slot(base + MPR_GOT_CHANGECONTENTS_OFF, (void *)(uintptr_t)hook_change_contents) == 0) {
        g_got_installed = 1;
    }
    if (!g_conv_prop_installed &&
        patch_got_slot(base + MPR_GOT_CONVPROP_OFF, (void *)(uintptr_t)hook_conv_prop) == 0) {
        g_conv_prop_installed = 1;
    }
    *got_ok = g_got_installed;
    return mpr_ok;
}

/* N3VEF18PathProcessPbIndexE: add 3072 (0xc00) -> 2 (UHD) alongside 3840 (0xf00)
 * at all 3 width switches (0x2097fe r4, 0x209854 r3, 0x20989a r0). */
static int pb_apply_cp_3k_index(const PilotApi *api) {
    if (!api || !api->cp_mem || !api->cp_mem->read || !api->cp_mem->patch)
        return 0;
    /* Include the incoming CBZ in each guarded rewrite. Disabled slots used
     * to land on the +34 default label; after adding 3072 that offset lies
     * inside CMP.W. Route them directly to the new +38 invalid-slot case.
     * Site 3 also spans the enabled-only width load; keep that verbatim. */
    static const struct { u32 va; u8 len; u8 old_b[48]; u8 new_b[48]; } sites[3] = {
        { 0x2097fcu, 46u,
          { 0x80, 0xb1, 0xb4, 0xf5, 0x70, 0x6f, 0x07, 0xda, 0xb4, 0xf5, 0xf0, 0x6f, 0x0c, 0xd0,
            0xb4, 0xf5, 0x00, 0x6f, 0x07, 0xd1, 0x04, 0x20, 0x0a, 0xe0, 0x08, 0xd0,
            0xb4, 0xf5, 0x80, 0x5f, 0x01, 0xd1, 0x05, 0x20, 0x04, 0xe0, 0xff, 0x20,
            0x02, 0xe0, 0x03, 0x20, 0x00, 0xe0, 0x02, 0x20 },
          { 0x90, 0xb1, 0x02, 0x20, 0xb4, 0xf5, 0x40, 0x6f, 0x11, 0xd0, 0xb4, 0xf5, 0x70, 0x6f,
            0x0e, 0xd0, 0x03, 0x20, 0xb4, 0xf5, 0xf0, 0x6f, 0x0a, 0xd0, 0x04, 0x20,
            0xb4, 0xf5, 0x00, 0x6f, 0x06, 0xd0, 0x05, 0x20, 0xb4, 0xf5, 0x80, 0x5f,
            0x02, 0xd0, 0xff, 0x20, 0x00, 0xbf, 0x00, 0xbf } },
        { 0x209852u, 46u,
          { 0x80, 0xb1, 0xb3, 0xf5, 0x70, 0x6f, 0x07, 0xda, 0xb3, 0xf5, 0xf0, 0x6f, 0x0c, 0xd0,
            0xb3, 0xf5, 0x00, 0x6f, 0x07, 0xd1, 0x04, 0x20, 0x0a, 0xe0, 0x08, 0xd0,
            0xb3, 0xf5, 0x80, 0x5f, 0x01, 0xd1, 0x05, 0x20, 0x04, 0xe0, 0xff, 0x20,
            0x02, 0xe0, 0x03, 0x20, 0x00, 0xe0, 0x02, 0x20 },
          { 0x90, 0xb1, 0x02, 0x20, 0xb3, 0xf5, 0x40, 0x6f, 0x11, 0xd0, 0xb3, 0xf5, 0x70, 0x6f,
            0x0e, 0xd0, 0x03, 0x20, 0xb3, 0xf5, 0xf0, 0x6f, 0x0a, 0xd0, 0x04, 0x20,
            0xb3, 0xf5, 0x00, 0x6f, 0x06, 0xd0, 0x05, 0x20, 0xb3, 0xf5, 0x80, 0x5f,
            0x02, 0xd0, 0xff, 0x20, 0x00, 0xbf, 0x00, 0xbf } },
        { 0x209896u, 48u,
          { 0x89, 0xb1, 0xc0, 0x68, 0xb0, 0xf5, 0x70, 0x6f, 0x07, 0xda, 0xb0, 0xf5, 0xf0, 0x6f, 0x0c, 0xd0,
            0xb0, 0xf5, 0x00, 0x6f, 0x07, 0xd1, 0x04, 0x20, 0x0a, 0xe0, 0x08, 0xd0,
            0xb0, 0xf5, 0x80, 0x5f, 0x01, 0xd1, 0x05, 0x20, 0x04, 0xe0, 0xff, 0x20,
            0x02, 0xe0, 0x03, 0x20, 0x00, 0xe0, 0x02, 0x20 },
          { 0x99, 0xb1, 0xc0, 0x68, 0x02, 0x21, 0xb0, 0xf5, 0x40, 0x6f, 0x10, 0xd0, 0xb0, 0xf5, 0x70, 0x6f,
            0x0d, 0xd0, 0x03, 0x21, 0xb0, 0xf5, 0xf0, 0x6f, 0x09, 0xd0, 0x04, 0x21,
            0xb0, 0xf5, 0x00, 0x6f, 0x05, 0xd0, 0x05, 0x21, 0xb0, 0xf5, 0x80, 0x5f,
            0x01, 0xd0, 0xff, 0x21, 0x00, 0xbf, 0x08, 0x46 } },
    };
    int cp_lock = -1;
    if (vmod_cp_lock_acquire(&cp_lock) != 0)
        return 0;
    int ok = 1;
    int patched_idx = 0;
    int patched_vef = 0;
    for (size_t i = 0; i < 3u; ++i) {
        u8 cur[48];
        const size_t len = sites[i].len;
        if (api->cp_mem->read(sites[i].va, cur, len) != PILOT_STATUS_OK) {
            ok = 0;
            continue;
        }
        if (memcmp(cur, sites[i].new_b, len) == 0)
            continue;
        if (memcmp(cur, sites[i].old_b, len) != 0 ||
            api->cp_mem->patch(sites[i].va, sites[i].old_b, sites[i].new_b, len) != PILOT_STATUS_OK)
            ok = 0;
        else
            patched_idx = 1;
    }
    /* VefPathCmdSetPath::Execute (0x20f67e): map 3072 (0xc00) -> 2 (UHD) alongside 3840 (0xf00). */
    static const u8 vef_old[18] = {
        0xb2, 0xf5, 0x70, 0x6f, 0x22, 0xd1, 0x02, 0x22, 0xb1,
        0xf5, 0xfd, 0x6f, 0x08, 0xbf, 0x03, 0x22, 0x18, 0xe0
    };
    static const u8 vef_new[18] = {
        0xb2, 0xf5, 0x70, 0x6f, 0x03, 0xd0, 0xb2, 0xf5, 0x40,
        0x6f, 0x1f, 0xd1, 0x00, 0xbf, 0x02, 0x22, 0x18, 0xe0
    };
    u8 vef_cur[18];
    if (api->cp_mem->read(0x20f67eu, vef_cur, sizeof(vef_cur)) != PILOT_STATUS_OK) {
        ok = 0;
    } else if (memcmp(vef_cur, vef_new, sizeof(vef_cur)) != 0) {
        if (memcmp(vef_cur, vef_old, sizeof(vef_cur)) != 0 ||
            api->cp_mem->patch(0x20f67eu, vef_old, vef_new, sizeof(vef_cur)) != PILOT_STATUS_OK)
            ok = 0;
        else
            patched_vef = 1;
    }
    if (patched_idx) {
        if (!vmod_cp_dcache_flush_range_locked(api, 0x2097fcu, 0x2098c6u))
            ok = 0;
    }
    if (patched_vef) {
        if (!vmod_cp_dcache_flush_range_locked(api, 0x20f67eu, 0x20f690u))
            ok = 0;
    }
    if (patched_idx || patched_vef) {
        if (!vmod_cp_flush_icache_locked(api))
            ok = 0;
    }
    vmod_cp_lock_release(cp_lock);
    return ok;
}

void vmod_pb_init(const PilotApi *api) {
    if (!api)
        return;
    g_pb_api = api;

    /* Probe/apply CP DMM 0x369 FIRST. On cameras without working UIPC V4 CP writes,
     * patching av-cam.bin or invoking UIPC synchronously inside PbStart leaves a
     * half-patched playback pipeline and can reboot on normal video playback (issue #105). */
    char av_err[48] = {0}, yc_err[48] = {0};
    int yc_rc = vmod_pb_apply_dmmyc(api, 1, yc_err, sizeof(yc_err));
    if (yc_rc != 0) {
        __atomic_store_n(&g_pb_cp_ready, 0, __ATOMIC_RELEASE);
        char line[160];
        snprintf(line, sizeof(line), "VMOD_PB_SKIP reason=NO_CP_WRITE dmmyc=%s", yc_err);
        pm_emit_log(api, line);
        return;
    }
    __atomic_store_n(&g_pb_cp_ready, 1, __ATOMIC_RELEASE);

    int mpr_ok = 0, got_ok = 0;
    u64 mpr = pm_find_so_base("libmpr.so");
    if (mpr)
        mpr_ok = install_mpr_pb_patches(mpr, &got_ok);

    int av_rc = vmod_pb_apply_avcam(api, 1, av_err, sizeof(av_err));
    int cp3k_ok = pb_apply_cp_3k_index(api);

    char line[224];
    snprintf(line, sizeof(line),
             "VMOD_PB_ALWAYS_ON mpr=%d got=%d prop=%d fsys=%d av=%d(%s) dmmyc=%d(%s) cp3k=%d",
             mpr_ok, got_ok, g_conv_prop_installed,
             (g_fsys_open && g_fsys_read && g_fsys_seek && g_fsys_close) ? 1 : 0,
             av_rc == 0 ? 1 : 0, av_rc == 0 ? "OK" : av_err,
             yc_rc == 0 ? 1 : 0, yc_rc == 0 ? "OK" : yc_err, cp3k_ok);
    pm_emit_log(api, line);
}

void vmod_pb_reapply(const PilotApi *api, const char *tag) {
    if (!api || !__atomic_load_n(&g_pb_cp_ready, __ATOMIC_ACQUIRE))
        return;
    const char *t = tag ? tag : "wake";
    char av_err[48] = {0}, yc_err[48] = {0};
    char line[192];
    snprintf(line, sizeof(line), "VMOD_PB_STEP tag=%s s=avcam_start", t);
    pm_emit_log(api, line);
    int av_rc = vmod_pb_apply_avcam(api, 1, av_err, sizeof(av_err));
    snprintf(line, sizeof(line), "VMOD_PB_STEP tag=%s s=dmmyc_start av=%d", t, av_rc == 0 ? 1 : 0);
    pm_emit_log(api, line);
    int yc_rc = vmod_pb_apply_dmmyc(api, 1, yc_err, sizeof(yc_err));
    snprintf(line, sizeof(line), "VMOD_PB_STEP tag=%s s=cp3k_start dmmyc=%d", t, yc_rc == 0 ? 1 : 0);
    pm_emit_log(api, line);
    int cp3k_ok = pb_apply_cp_3k_index(api);
    snprintf(line, sizeof(line), "VMOD_PB_REAPPLY tag=%s av=%d(%s) dmmyc=%d(%s) cp3k=%d",
             t,
             av_rc == 0 ? 1 : 0, av_rc == 0 ? "OK" : av_err,
             yc_rc == 0 ? 1 : 0, yc_rc == 0 ? "OK" : yc_err, cp3k_ok);
    pm_emit_log(api, line);
}
