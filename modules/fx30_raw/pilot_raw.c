/* SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot | Research: https://github.com/Himpq/FireHydrant */
/* Device builds keep Sony callbacks. Legacy interception below is fixture-only.
 * pilot_raw — FX30 RAW File Type native-menu exposure + ADC14 event bridge.
 *
 * The menu exposure part is the runtime equivalent of the QEMU-verified
 * three-slot static patch. Only 387 has a verified ADC14 bridge. The other
 * two settings have separate BKIDs and their command callbacks are blocked.
 *
 * Reverse-engineered authoritative menu path (FX30 6.01, stock appFw
 * sha256 72d9136f…):
 *   row confirm -> parent command 0x1e4fb88(row_id)
 *   -> row-id/value mapper 0x1dcab1c
 *   -> dispatcher 0x27c1330
 *   -> writer 0x27c12b4
 *   -> current cell 0x831da10, backup cell 0x831da14, param 0x387
 *
 * The parent setter 0x1e48e90 is the public settings ABI used by RAMFX, but
 * the native menu command path does not call it; it duplicates the same write
 * transaction in 0x27c12b4. Therefore hooking only the setter would miss the
 * original menu. The command-table hook below wraps the exact menu entry and
 * uses the official getter 0x1e312a0 for post-write readback.
 *
 * Safety policy: the bridge is fail-closed. Unknown rows, unknown file
 * formats, mixed/unknown ADC14 state, unavailable backend, non-still mode,
 * inactive main slot, active/unknown Drive for A000, or unstable readback
 * all refuse before the original menu write. No Burst/Drive state is changed.
 */

#define _GNU_SOURCE
#include "pilot.h"
#include "../fx30_common/fx30_abi.h"
#include "../fx30_common/app_base.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#if defined(__aarch64__) && defined(__GLIBC__)
__asm__(".symver dlsym,dlsym@GLIBC_2.17");
#endif

PILOT_DECLARE_MODULE_MODEL();

/* 1: native only; 2: native + read-only monitor;
 * 3: native + write-enabled monitor. 0: host legacy fixtures. */
#ifndef PILOT_RAW_NATIVE_ONLY
#define PILOT_RAW_NATIVE_ONLY 2
#endif

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* FX30 6.01 runtime VAs, not file offsets. */
struct gate {
    uintptr_t address;
    const char *name;
};

static const struct gate kGatesRaw[] = {
    { 0x37E0894u, "raw387_param_support" },
    { 0x440687Au, "raw387_parent_visibility" },
    { 0x43EB05Au, "raw387_leaf_uncompressed" },
    { 0x43EB0F2u, "raw387_leaf_lossless" },
    { 0x43EB352u, "raw387_leaf_compressed" },
    {0x37e089c,"38d support"},{0x44072d2,"38d parent"},{0x43f442a,"38d U"},{0x43f44c2,"38d L"},{0x43f4722,"38d C"},
    {0x37e08a4,"393 support"},{0x4407372,"393 parent"},{0x43f4852,"393 U"},{0x43f48ea,"393 L"},{0x43f4b4a,"393 C"},
};

/* compact RAW parent record layout at 0x4406848:
 * +0x50 display, +0x58 getter, +0x60 public setter, +0x68 menu command. */
#define FX_RAW_PARENT_387      0x4406848u
#define FX_RAW_PARENT_CMD_OFF  0x68u
#define FX_RAW_CMD_387         0x1e4fb88u
#define FX_RAW_ROW_VALUE_MAP   0x1dcab1cu
#define FX_RAW_MENU_WRITER     0x27c12b4u

typedef uint32_t (*fx_get_fn)(void);
typedef void (*fx_set_fn)(uint32_t);
typedef const volatile uint32_t *(*fx_cell_fn)(void);
typedef uintptr_t (*fx_cmd8_fn)(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                uintptr_t, uintptr_t, uintptr_t, uintptr_t);
PilotStatus raw_adc_init(const PilotApi *api);
int raw_adc_live(void);
int raw_adc_change_report(unsigned mode,const char **stage,int *site,int *status);


static const PilotApi *g_api;
static uintptr_t g_appfw;
static fx_cmd8_fn g_orig_cmd387;

static int g_hook_active, recovery_required;
/* Protected by g_bridge_lock. Never persist or auto-retry a failed A000 request. */
static int a000_io_blocked;
static pthread_mutex_t g_bridge_lock = PTHREAD_MUTEX_INITIALIZER;

static struct {
    fx_cell_fn mode;
    fx_get_fn main_slot_visible;
    fx_get_fn raw;
    fx_set_fn set_raw;
    fx_get_fn drive;
    fx_get_fn format;
} fx;

static void log_line(const char *text)
{
    if (!text) return;
    if (g_api && g_api->mlog && g_api->mlog->print)
        (void)g_api->mlog->print(g_api->mlog, text);
    else if (g_api && g_api->log && g_api->log->print)
        (void)g_api->log->print(text);
}

static void logf_line(const char *fmt, unsigned a, int b)
{
    char line[160];
    int n = snprintf(line, sizeof(line), fmt, a, b);
    if (n > 0) log_line(line);
}

/* Fingerprints are FNV-1a over the first 96 RX bytes. They are compatibility
 * checks, not authentication. The list covers the complete menu-write chain:
 * mode/display/getter/public setter/drive/format, exact command entry, row
 * mapper, menu writer, and the current/backup leaf accessors. */
static int bind_camera(void)
{
    static const struct fx_anchor anchors[] = {
        {0x293c9e4, 0xd3084db6}, /* still-mode cell accessor */
        {0x1de42d0, 0x4e7c6259}, /* RAW 0x387 visibility: state != 3 */
        {0x1e312a0, 0x7fb1b2f4}, /* RAW 0x387 getter */
        {0x1e48e90, 0x361c374b}, /* RAW 0x387 public setter ABI */
        {0x1e231fc, 0x87027efd}, /* Drive getter */
        {0x1e31428, 0x19c61df2}, /* still File Format getter */
        {0x1e4fb88, 0x80a3bb92}, /* exact RAW menu command entry */
        {0x1dcab1c, 0x46d20915}, /* row id -> row value mapper */
        {0x27c12b4, 0x50155eda}, /* native menu write transaction */
        {0x2934658, 0xd9531998}, /* current cell leaf: base+0x831da10 */
        {0x293466c, 0xfc828468}, /* backup cell leaf:  base+0x831da14 */
    };
    if (!fx_check_anchors(g_api, g_appfw, anchors, COUNT(anchors))) return 0;
    fx.mode = (fx_cell_fn)(g_appfw + anchors[0].off);
    fx.main_slot_visible = (fx_get_fn)(g_appfw + anchors[1].off);
    fx.raw = (fx_get_fn)(g_appfw + anchors[2].off);
    fx.set_raw = (fx_set_fn)(g_appfw + anchors[3].off);
    fx.drive = (fx_get_fn)(g_appfw + anchors[4].off);
    fx.format = (fx_get_fn)(g_appfw + anchors[5].off);
    return 1;
}

/* RELRO menu tables are read-only in the process image. Use the same
 * /proc/self/mem write+verify mechanism as the existing Open Gate enforcement
 * code; never memcpy into RELRO directly. */
static int write_ptr(uintptr_t where, uintptr_t value)
{
    int fd = open("/proc/self/mem", O_RDWR);
    if (fd < 0) return -81;
    ssize_t wr = pwrite(fd, &value, sizeof(value), (off_t)where);
    close(fd);
    if (wr != (ssize_t)sizeof(value)) return -82;
    __sync_synchronize();
    uintptr_t verify = 0;
    memcpy(&verify, (const void *)where, sizeof(verify));
    return verify == value ? 0 : -83;
}

static uintptr_t raw_cmd387_hook(uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                     uintptr_t, uintptr_t, uintptr_t, uintptr_t);

static uintptr_t secondary_read_only(uintptr_t a,uintptr_t b,uintptr_t c,uintptr_t d,
                                     uintptr_t e,uintptr_t f,uintptr_t g,uintptr_t h)
{
    (void)a;(void)b;(void)c;(void)d;(void)e;(void)f;(void)g;(void)h;
    log_line("raw_bridge: secondary slot read-only");
    return 0;
}
static uintptr_t callback(unsigned i) { return (uintptr_t)(i ? secondary_read_only : raw_cmd387_hook); }
static const uintptr_t parents[]={FX_RAW_PARENT_387,0x44072a0,0x4407340};
static const uintptr_t commands[]={FX_RAW_CMD_387,0x1e5336c,0x1e53818};
static int restore_command_hook(void)
{
    for (unsigned i=COUNT(parents);i--;) if (g_hook_active&(1<<i)) {
        uintptr_t slot=g_appfw+parents[i]+FX_RAW_PARENT_CMD_OFF;
        if (*(volatile uintptr_t *)slot==callback(i) && !write_ptr(slot,g_appfw+commands[i]))
            g_hook_active &= ~(1<<i);
    }
    return g_hook_active;
}
static int install_command_hook(void)
{
    for (unsigned i=0;i<COUNT(parents);i++) {
        uintptr_t current=0;
        if (g_api->memory_read(g_appfw+parents[i]+FX_RAW_PARENT_CMD_OFF,&current,8)!=PILOT_STATUS_OK ||
            current!=g_appfw+commands[i]) return -91;
    }
    g_orig_cmd387=(fx_cmd8_fn)(g_appfw+commands[0]);
    for (unsigned i=0;i<COUNT(parents);i++) {
        uintptr_t slot=g_appfw+parents[i]+FX_RAW_PARENT_CMD_OFF;
        if (write_ptr(slot,callback(i))) {
            if (*(volatile uintptr_t *)slot==callback(i)) g_hook_active|=1<<i;
            restore_command_hook(); return -82;
        }
        g_hook_active|=1<<i;
    }
    return 0;
}

static int still_mode(void)
{
    const volatile uint32_t *mode = fx.mode ? fx.mode() : NULL;
    return mode && *mode == 0;
}

static int raw_known_value(uint32_t value)
{
    return value == 0 || value == 1 || value == 5;
}

/* w0 is the row id consumed by 0x1dcab1c. Rows 0xc..0xe are the
 * hidden Lossless L/M/S variants; they are intentionally unconfirmed in this
 * profile. Row 0x10 is Sony's duplicate compressed row and maps to value 5. */
static int raw_value_for_row(uint32_t row, uint32_t *value)
{
    switch (row) {
    case 0x0a: *value = 0; return 1;  /* Uncompressed */
    case 0x0b: *value = 1; return 1;  /* Lossless */
    case 0x0f:
    case 0x10: *value = 5; return 1;  /* Compressed */
    default: return 0;
    }
}

static int read_raw_stable(uint32_t *value)
{
    uint32_t first = fx.raw();
    uint32_t second = fx.raw();
    if (first != second || !raw_known_value(first)) return 0;
    *value = first;
    return 1;
}

/* Only documented RAW values and native format IDs are eligible. */
struct raw_snapshot { uint32_t raw,format,drive; };
static int sample(struct raw_snapshot *s)
{
    if (!still_mode() || fx.main_slot_visible()!=1 || !read_raw_stable(&s->raw)) return 0;
    s->format=fx.format(); s->drive=fx.drive();
    return s->format<=4 && s->format==fx.format() && s->drive==fx.drive() &&
           s->raw==fx.raw() && still_mode() && fx.main_slot_visible()==1;
}
static unsigned desired(const struct raw_snapshot *s)
{
    if (!raw_known_value(s->raw) || s->format>4) return 0;
    if (s->format>2 || s->raw==5) return 3;
    return s->drive==0 ? 4 : 0;
}
static int same_context(const struct raw_snapshot *s,uint32_t value)
{
    struct raw_snapshot now;
    return sample(&now) && now.raw==value && now.format==s->format && now.drive==s->drive;
}
/* Observe only. No background CP writes while capture-idle is unproven.
 * Cached status avoids doing CP transfers from the diagnostics UI thread. */
static int observed;
static __attribute__((unused)) int observe(void)
{
    struct raw_snapshot s;
    if (recovery_required) return -4;
    if (!sample(&s)) return 0;
    unsigned target=desired(&s);
    int live=raw_adc_live();
    if (!same_context(&s,s.raw)) return 0;
    if (live<0) return live;
    if (s.drive==1) return 10+live; /* Continuous, including compressed RAW. */
    if (s.drive!=0) return 20+live; /* Timer or other drive, not necessarily Burst. */
    if (a000_io_blocked && live==3) return -5;
    return (int)target*10+live;
}
__attribute__((visibility("default")))
int pilot_raw_status_v1(void) { return __atomic_load_n(&observed,__ATOMIC_ACQUIRE); }
/* A single worker owns the snapshot. Never infer capture-idle from stable
 * settings. Device builds have no verified FX30 still-capture interlock yet. */
struct sync_state { struct raw_snapshot last; int valid, halted; };
#if PILOT_RAW_NATIVE_ONLY == 2
#include "adc14_read.h"
static int sync_live(void) {
    if (!g_api || !(g_api->feature_flags & PILOT_FEATURE_CP_MEMORY) || !g_api->cp_mem ||
        g_api->cp_mem->struct_size < offsetof(PilotCpMemApi,write)) return -1;
    return adc_selector_snapshot(g_api->cp_mem);
}
#else
#define sync_live raw_adc_live
#endif

#if PILOT_RAW_NATIVE_ONLY == 3
/* RAMFX parity gate.  This is not a shutter/capture interlock: it re-reads
 * the live still-mode context immediately before the paired selector write.
 * Target selection inside sync_tick remains authoritative: uncompressed and
 * lossless RAW request A000 in single or continuous drive; compressed and
 * non-RAW formats request Stock. */
static int sync_write_gate(void)
{
    struct raw_snapshot s;
    return sample(&s);
}

static int sync_write_apply(unsigned mode)
{
    const char *stage = NULL;
    int site = -1, status = 0;
    int rc = raw_adc_change_report(mode, &stage, &site, &status);
    if (rc != 1) {
        char detail[160];
        snprintf(detail, sizeof detail,
                 "raw_sync: write failed target=%u stage=%s site=%d status=%d rc=%d",
                 mode, stage ? stage : "?", site, status, rc);
        log_line(detail);
    }
    return rc;
}
#endif

static __attribute__((unused)) int sync_tick(struct sync_state *w,int (*idle)(void),int (*apply)(unsigned))
{
    struct raw_snapshot s;
    if (w->halted) return -4;
    if (!sample(&s) || s.drive>1) { w->valid=0; return 0; }
    if (!w->valid || w->last.raw!=s.raw || w->last.format!=s.format || w->last.drive!=s.drive) {
        w->last=s; w->valid=1; return 0;
    }
    /* Single and continuous drive share the RAW target. Drive selection
     * is not evidence that a burst has finished; idle remains mandatory. */
    unsigned want=(s.format<=2 && (s.raw==0 || s.raw==1)) ? 4u : 3u;
    int live=sync_live();
    if (live!=3 && live!=4) { w->valid=0; return live==-2 ? -2 : -1; }
    if (!same_context(&s,s.raw)) { w->valid=0; return 0; }
    if (want && want!=(unsigned)live && idle && apply && idle()==1) {
        if (!same_context(&s,s.raw) || idle()!=1) { w->valid=0; return 0; }
        if (apply(want)!=1 || sync_live()!=(int)want || !same_context(&s,s.raw)) {
            w->halted=1; return -4;
        }
        live=(int)want;
    }
    return (int)want*10+live;
}
static void *monitor(void *unused)
{
    (void)unused;
    struct sync_state w={0};
    unsigned delay=2;
    int previous=-99;
    struct raw_snapshot prev={0};
    for (;;) {
        sleep(delay);
        if (pthread_mutex_trylock(&g_bridge_lock)) continue;
#if PILOT_RAW_NATIVE_ONLY == 3
        int state=sync_tick(&w,sync_write_gate,sync_write_apply);
#elif PILOT_RAW_NATIVE_ONLY == 2
        int state=sync_tick(&w,NULL,NULL);
#else
        int state=observe();
#endif
        __atomic_store_n(&observed,state,__ATOMIC_RELEASE);
        pthread_mutex_unlock(&g_bridge_lock);
        if ((PILOT_RAW_NATIVE_ONLY==2 || PILOT_RAW_NATIVE_ONLY==3) &&
            (state!=previous || (w.valid && state &&
            (prev.raw!=w.last.raw || prev.drive!=w.last.drive || prev.format!=w.last.format)))) {
            const char *tag=PILOT_RAW_NATIVE_ONLY==3 ? "ADC14_RW" : "ADC14_RO";
            char line[120];
            if (w.valid) snprintf(line,sizeof line,"%s raw=%u format=%u drive=%u state=%d",tag,w.last.raw,w.last.format,w.last.drive,state);
            else snprintf(line,sizeof line,"%s state=%d",tag,state);
            log_line(line); previous=state; prev=w.last;
        }
        delay=state<0 ? (delay<16 ? delay*2 : 16) : 1;
    }
    return NULL;
}

static uintptr_t raw_cmd387_hook(uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3,
                                 uintptr_t a4, uintptr_t a5, uintptr_t a6, uintptr_t a7)
{
    /* 0x1dcab38: mov w1,w0 before the row lookup. Incoming x1 is scratch. */
    uint32_t row = (uint32_t)a0;
    struct raw_snapshot before,next;
    const char *reason;
    uintptr_t ret=0;
    /* Sony may call back synchronously while the setter owns this lock. */
    if (pthread_mutex_trylock(&g_bridge_lock)) return 0;
    if (recovery_required) reason="recovery-required";
    else if (!raw_value_for_row(row,&next.raw)) reason="unknown-row";
    else if (!g_orig_cmd387 || !sample(&before)) reason="native-state";
    else {
        next.drive=before.drive;
        next.format=before.format;
        if (!desired(&next)) reason="drive-not-single";
        else if (desired(&next)==4 && a000_io_blocked) reason="a000-io-blocked";
        else {
            int previous=raw_adc_live();
            if (previous!=3 && previous!=4) reason="adc14-unavailable";
            else if (!same_context(&before,before.raw)) reason="native-changed";
            else {
                /* Commit the CP selector before entering the native RAW setter.
                 * The old order called the native writer first and then attempted
                 * the ADC14 patch. A failed CP transfer could leave the native
                 * transaction half-open and reboot the camera. */
                const unsigned target_mode = desired(&next);
                const char *stage = NULL;
                int site = -1, status = 0;
                int bridge_rc = raw_adc_change_report(target_mode, &stage, &site, &status);
                if (bridge_rc < 0) {
                    char detail[160];
                    snprintf(detail, sizeof detail,
                             "raw_bridge: deny before native row=%x target=%u stage=%s site=%d status=%d rc=%d",
                             row, target_mode, stage ? stage : "?", site, status, bridge_rc);
                    log_line(detail);
                    if (bridge_rc == -7) {
                        a000_io_blocked = 1;
                        log_line("raw_bridge: CP preflight failed; native RAW setter not called");
                    } else if (bridge_rc == -8) {
                        recovery_required = 1;
                        log_line("raw_bridge: CP preflight uncertain; manual recovery required");
                    }
                    pthread_mutex_unlock(&g_bridge_lock);
                    return 0;
                }
                __atomic_store_n(&observed,0,__ATOMIC_RELEASE);
                ret=g_orig_cmd387(a0,a1,a2,a3,a4,a5,a6,a7);
                if (!same_context(&before,next.raw)) {
                    int rollback=raw_adc_change_report(previous, &stage, &site, &status);
                    if (rollback<0 || raw_adc_live()!=previous || !same_context(&before,before.raw)) {
                        recovery_required=1;
                        log_line("raw_bridge: rollback unverified; manual recovery required");
                    } else log_line("raw_bridge: native setter failed; rollback verified");
                    ret=0;
                } else {
                    logf_line("raw_bridge: linked raw=%u adc_mode=%d", next.raw, (int)target_mode);
                }
                pthread_mutex_unlock(&g_bridge_lock);
                return ret;
            }
        }
    }
    char deny[160];
    int dn = snprintf(deny, sizeof(deny), "raw_bridge: deny row=%x reason=%s", row, reason);
    if (dn > 0) log_line(deny);
    pthread_mutex_unlock(&g_bridge_lock);
    return 0;
}

#include "support387.inc"

static void rollback_gates(uint32_t patched_mask)
{
    static const uint8_t one = 0x01u;
    static const uint8_t zero = 0x00u;
    for (size_t i = 0; i < COUNT(kGatesRaw); ++i) {
        if (!(patched_mask & (1u << i))) continue;
        (void)g_api->memory_patch(g_appfw + kGatesRaw[i].address, &one, &zero, 1);
    }
}

__attribute__((visibility("default")))
PilotStatus pilot_module_init(const PilotApi *api)
{
    if (!api || api->abi_version < PILOT_ABI_VERSION ||
        api->struct_size < sizeof(PilotApi))
        return PILOT_STATUS_INVALID_ARGUMENT;
    if (!(api->feature_flags & PILOT_FEATURE_APPFW_MEMORY) ||
        !api->memory_patch || !api->memory_read)
        return PILOT_STATUS_UNSUPPORTED;

    g_api = api;
    PilotStatus adc = (PILOT_RAW_NATIVE_ONLY==0 || PILOT_RAW_NATIVE_ONLY==3) ?
                      raw_adc_init(api) : PILOT_STATUS_OK;
    if (adc != PILOT_STATUS_OK) {
        log_line("raw_bridge: inactive, no compatible CP backend");
        return adc == PILOT_STATUS_UNSUPPORTED ? PILOT_STATUS_OK : adc;
    }
    g_appfw = 0;
    dl_iterate_phdr(find_app, &g_appfw);
    if (!g_appfw || !bind_camera()) {
        log_line("raw_bridge: err=fx30-abi-mismatch");
        return PILOT_STATUS_UNSUPPORTED;
    }

    for (size_t i=0;i<COUNT(kGatesRaw);++i) {
        uint8_t value=0;
        if (api->memory_read(g_appfw+kGatesRaw[i].address,&value,1)!=PILOT_STATUS_OK || value!=0)
            return PILOT_STATUS_CONFLICT;
    }
    int hook_rc = PILOT_RAW_NATIVE_ONLY ? 0 : install_command_hook();
    if (hook_rc) {
        logf_line("raw_bridge: err=hook-install rc=%d", 0, hook_rc);
        return g_hook_active ? PILOT_STATUS_OK : PILOT_STATUS_SYSTEM;
    }

    static const uint8_t zero = 0x00u;
    static const uint8_t one = 0x01u;
    const size_t count = COUNT(kGatesRaw);
    uint32_t patched_mask = 0;
    unsigned conflicts = 0, hard_failures = 0;

    for (size_t i = 0; i < count; ++i) {
        PilotStatus st = api->memory_patch(g_appfw + kGatesRaw[i].address, &zero, &one, 1);
        if (st == PILOT_STATUS_OK) {
            patched_mask |= 1u << i;
        } else if (st == PILOT_STATUS_CONFLICT) {
            /* Already non-zero: compatible with a statically patched image. */
            ++conflicts;
        } else {
            ++hard_failures;
        }
    }

    for (size_t i=0;i<count;++i) {
        uint8_t v=0;
        if (api->memory_read(g_appfw+kGatesRaw[i].address,&v,1)!=PILOT_STATUS_OK || v!=1) ++hard_failures;
    }
    int cache=(hard_failures || conflicts) ? -5 : cache_slots();
    logf_line("raw_bridge: conflicts=%u cache_slots=%d",conflicts,cache);
    if (cache<0) {
        rollback_gates(patched_mask);
        if (!PILOT_RAW_NATIVE_ONLY && restore_command_hook()) return PILOT_STATUS_OK; /* Keep callback code mapped. */
        logf_line("raw_bridge: err=gate-patch failures=%d", 0, (int)hard_failures);
        return PILOT_STATUS_SYSTEM;
    }

    if (PILOT_RAW_NATIVE_ONLY==1) {
        log_line("raw_native: ready gates=15 Sony callbacks; ADC14 off");
        return PILOT_STATUS_OK;
    }
    pthread_t worker;
    if (pthread_create(&worker,NULL,monitor,NULL)) log_line("raw_bridge: monitor unavailable");
    else (void)pthread_detach(worker);
    if (PILOT_RAW_NATIVE_ONLY==2) {
        log_line("raw_native: Sony callbacks; ADC14 observe only");
        return PILOT_STATUS_OK;
    }
    if (PILOT_RAW_NATIVE_ONLY==3) {
        log_line("raw_native: Sony callbacks; ADC14 write sync");
        return PILOT_STATUS_OK;
    }
    logf_line("raw_bridge: ready gates=%d conflicts=%d",
              (unsigned)(count - hard_failures), (int)conflicts);
    return PILOT_STATUS_OK;
}
