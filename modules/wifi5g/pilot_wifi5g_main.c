/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * 5 GHz Wi-Fi unlock for the ILCE-6700 (firmware 2.00).
 *
 * Module entry point, bilingual MenuUI registration, config persistence and a
 * background worker that applies / reverts the unlock. The patch itself lives
 * in pilot_wifi5g_tool.c; the camera access in pilot_wifi5g_hal.c.
 *
 * This module ships DISABLED by default. It writes three RAM sites, two of them
 * executable code, so an opt-in switch keeps the decision with the user. Unlike
 * cine_ei it IS battery-pull safe: nothing is written to flash, the two library
 * mappings are re-created from disk on the next boot, and the .bss words are
 * re-initialised by the firmware.
 */

#define _GNU_SOURCE
#include "pilot_wifi5g.h"
#include "pilot_wifi5g_common.h"
#include "pilot_compat.h"
#include "pilot_mod_util.h"
#include "pilot_pm_hook.h"
#include "pilot_sdk.h"
#include "pilot_target_select.h"
#include "pilot_ui.h"
#include "localization.h"

#include <dlfcn.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define MODULE_SO_NAME   "pilot_wifi5g.so"
#define CONFIG_FILE_NAME "config.txt"

PILOT_MODULE_META("wifi5g", "0.1.0", "pm_hub=1")

/* Provided by pilot_wifi5g_hal.c. */
const PilotWifi5gHal *wifi5g_camera_hal(void);

struct wifi5g_config {
    int enabled;
};

static const PilotConfigInt k_wifi5g_config_fields[] = {
    PILOT_CONFIG_INT(struct wifi5g_config, enabled, 0, 0, 1),
};

static const PilotConfigSchema k_wifi5g_config_schema =
    PILOT_CONFIG_SCHEMA(struct wifi5g_config, k_wifi5g_config_fields, 64);

static const PilotApi *g_api = NULL;
static PilotSdk g_sdk_storage;
static const PilotSdk *g_sdk = NULL;

static pthread_mutex_t g_init_lock  = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_state_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_state_cond = PTHREAD_COND_INITIALIZER;

static int g_started = 0;
static int g_desired = 0;
static int g_applied = 0;
static int g_available = 0;

/* The last probe said "not ready yet" rather than "not supported".
 *
 * libWlanResource.so and libNetService.so are only mapped once Wi-Fi has been
 * switched on, which is not the case at boot. Conflating that with an
 * unsupported body is what made this module permanently write off a camera
 * that can do this perfectly well. */
static int g_transient = 0;

/* A toggle request the worker has not handled yet. An explicit flag rather
 * than "g_desired != g_applied": a refused transition rolls g_desired back to
 * match g_applied, so the derived form would leave the loop waiting forever
 * with nothing to do, and would also wake spuriously on a resume re-apply. */
static int g_pending = 0;

static PilotPmHub *g_pm_hub    = NULL;
static int         g_pm_handle = -1;

static void save_config(int enabled)
{
    if (!g_sdk || !g_sdk->config)
        return;
    struct wifi5g_config cfg = { .enabled = enabled };
    (void)g_sdk->config->save(g_sdk->config, CONFIG_FILE_NAME, &cfg, &k_wifi5g_config_schema);
}

/* Show a short status line on the camera screen.
 *
 * pm_toast_show() only reaches the canvas text slots, which need an attached
 * Live View panel; with no panel on screen the text is accepted but never
 * drawn. The MenuUI banner (pilot_ui_text_show_v1) is independent of the
 * canvas, so it is used as the primary channel here and the canvas slot is
 * only a fallback for setups that do draw a panel. */
static void wifi5g_toast(const char *text, uint32_t duration_ms)
{
    typedef PilotStatus (*wifi5g_banner_fn)(const char *, uint32_t);
    static wifi5g_banner_fn s_banner;
    static int s_banner_resolved;

    if (!s_banner_resolved) {
        s_banner = (wifi5g_banner_fn)dlsym(RTLD_DEFAULT, "pilot_ui_text_show_v1");
        s_banner_resolved = 1;
    }
    if (s_banner) {
        if (s_banner(text, duration_ms) == PILOT_STATUS_OK)
            return;
    }
    pm_toast_show("wifi5g_toast", 16, 424, 608, 36, text, duration_ms);
}

static void update_module_desc(void)
{
    const Wifi5gStrings *ui = wifi5g_ui_str();
    const char *text;

    pthread_mutex_lock(&g_state_lock);
    int applied = g_applied;
    int desired = g_desired;
    int available = g_available;
    int transient = g_transient;
    pthread_mutex_unlock(&g_state_lock);

    if (!available) {
        /* Waiting for the radio stack to come up is a different message from
         * "this body cannot do it": the first resolves itself, the second
         * never will. */
        text = (desired && transient) ? ui->desc_transient : ui->desc_unavailable;
    } else if (applied != desired) {
        text = ui->desc_err;
    } else {
        text = applied ? ui->desc_on : ui->desc_off;
    }
    (void)pilot_ui_set_module_desc(MODULE_SO_NAME, text);
}

static int run_transition(int enable, const char *trigger, int show_toast)
{
    char detail[128] = {0};
    char msg[256];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
    int ok = enable
        ? wifi5g_apply(wifi5g_camera_hal(), detail, sizeof(detail), &why)
        : wifi5g_revert(wifi5g_camera_hal(), detail, sizeof(detail), &why);

    snprintf(msg, sizeof(msg), "WIFI5G_%s trigger=%s ok=%d why=%s detail=%s",
             enable ? "APPLY" : "REVERT", trigger, ok, wifi5g_why_name(why), detail);
    pm_emit_log(g_api, msg);

    if (show_toast) {
        const Wifi5gStrings *ui = wifi5g_ui_str();
        if (!ok) {
            wifi5g_toast(ui->toast_err, 3500u);
        } else if (enable) {
            /* The region table and the validity check now accept 5 GHz, but the
             * running Wi-Fi stack was built with the old answers. Toggling
             * Wi-Fi Connect OFF -> ON rebuilds it. Say so, or the user will
             * look for a 5 GHz SSID, not find it, and conclude it failed. */
            wifi5g_toast(ui->toast_rehint, 5000u);
        } else {
            wifi5g_toast(ui->toast_off, 2500u);
        }
    }
    return ok;
}

/* Read-only report of what the body currently holds. */
static void emit_probe(const char *trigger)
{
    char detail[128] = {0};
    char msg[256];
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
    PilotWifi5gState st = wifi5g_status(wifi5g_camera_hal(), detail, sizeof(detail), &why);

    snprintf(msg, sizeof(msg), "WIFI5G_PROBE trigger=%s state=%s why=%s detail=%s",
             trigger, wifi5g_state_name(st), wifi5g_why_name(why), detail);
    pm_emit_log(g_api, msg);
}

static void on_enable_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int want = opt->value ? 1 : 0;

    pthread_mutex_lock(&g_state_lock);
    g_desired = want;
    g_pending = 1;
    pthread_cond_signal(&g_state_cond);
    pthread_mutex_unlock(&g_state_lock);
}

static PilotUiOption g_wifi5g_options[] = {
    {
        .label     = "5 GHz Wi-Fi",
        .kind      = PILOT_UI_OPT_BOOL,
        .value     = 0,
        .on_change = on_enable_change,
    },
};

static void on_pm_resume(const PilotPmResumeInfo *info, void *user_data)
{
    (void)user_data;
    if (!info)
        return;

    pthread_mutex_lock(&g_state_lock);
    int want = g_desired;
    int available = g_available;
    pthread_mutex_unlock(&g_state_lock);

    char msg[128];
    snprintf(msg, sizeof(msg), "WIFI5G_PM_RESUME ep=%u ap=%d want=%d avail=%d",
             info->epoch, info->ap_ready, want, available);
    pm_emit_log(g_api, msg);

    if (!want || !info->ap_ready)
        return;
    if (pilot_pm_is_interrupted(info->hub, info->epoch))
        return;

    /* The AP process survives a WBI suspend, so the patched mappings are still
     * there — but a re-apply is cheap and idempotent, and it also covers a boot
     * that timed out before the libraries were mapped. */
    char detail[128] = {0};
    PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
    int ok = wifi5g_apply(wifi5g_camera_hal(), detail, sizeof(detail), &why);
    char amsg[256];
    snprintf(amsg, sizeof(amsg), "WIFI5G_PM_REAPPLY ok=%d why=%s detail=%s",
             ok, wifi5g_why_name(why), detail);
    pm_emit_log(g_api, amsg);

    if (ok) {
        pthread_mutex_lock(&g_state_lock);
        g_applied = 1;
        pthread_mutex_unlock(&g_state_lock);
        update_module_desc();
    }
}

/* Own scratch for the diagnostic.
 *
 * Deliberately NOT the engine's buffer: the engine's maps table is 458 KB of
 * BSS and this function would rather keep its own, smaller one than couple the
 * diagnostic to the engine's lock. A static is still correct here because the
 * diagnostic only runs on the worker thread — never from the PM resume
 * callback — and the two call sites are both on that one thread. */
static char       g_diag_maps_buf[262144];
static Wifi5gMaps g_diag_maps;

/* Dump every file-backed mapping the body has.
 *
 * This is a diagnostic, not part of the feature. It exists because
 * `wlan_not_mapped` was reported on a body with Wi-Fi switched ON, which
 * contradicts the assumption that the library appears once the radio is up.
 * Guessing further would cost a boot cycle per guess, so the module writes
 * what it actually sees.
 *
 * EVERY file-backed mapping is written, not just the ones whose name looks
 * right. Filtering by name is the trap this diagnostic exists to avoid: if
 * the library is spelled differently, or lives under a path we did not
 * anticipate, a name filter would hide the very thing we came to find.
 *
 * The truncation warnings below are load-bearing, and were learned the hard
 * way: the first version of this dump reported "absent" for a library that was
 * simply past the end of a full buffer and a full entry table. A dump that
 * silently shows only the first N entries is worse than no dump, because it
 * reads as proof. */
static void emit_maps_diagnostic(const char *trigger)
{
    uint32_t i, hits = 0;
    char m[256];

    snprintf(m, sizeof(m), "WIFI5G_DIAG trigger=%s begin", trigger);
    pm_emit_log(g_api, m);

    {
        size_t raw = wifi5g_camera_hal()->read_maps(g_diag_maps_buf,
                                                    sizeof(g_diag_maps_buf));
        uint32_t lines = 0;
        size_t k;

        if (!raw) {
            pm_emit_log(g_api, "WIFI5G_DIAG maps_unreadable");
            return;
        }
        for (k = 0; k < raw; k++)
            if (g_diag_maps_buf[k] == '\n')
                lines++;

        /* Both truncation points are silent by design in the parser, and
         * either one can hide the library we are looking for: the read buffer
         * caps the text, and the entry table caps at WIFI5G_MAPS_MAX.
         * A dump that silently showed only the first N entries would look like
         * proof the library is absent. */
        snprintf(m, sizeof(m),
                 "WIFI5G_DIAG raw_bytes=%u raw_lines=%u buf_cap=%u",
                 (unsigned)raw, lines, (unsigned)sizeof(g_diag_maps_buf));
        pm_emit_log(g_api, m);

        if (!wifi5g_maps_parse(g_diag_maps_buf, raw, &g_diag_maps)) {
            pm_emit_log(g_api, "WIFI5G_DIAG parse_failed");
            return;
        }

        snprintf(m, sizeof(m), "WIFI5G_DIAG parsed=%u entry_cap=%u",
                 g_diag_maps.count, (unsigned)WIFI5G_MAPS_MAX);
        pm_emit_log(g_api, m);

        if (g_diag_maps.count >= WIFI5G_MAPS_MAX)
            pm_emit_log(g_api,
                        "WIFI5G_DIAG TRUNCATED entry table is full; "
                        "later mappings were dropped");
        if (raw + 1u >= sizeof(g_diag_maps_buf))
            pm_emit_log(g_api,
                        "WIFI5G_DIAG TRUNCATED maps text filled the read buffer");
    }

    for (i = 0; i < g_diag_maps.count; i++) {
        const Wifi5gMapEntry *e = &g_diag_maps.entries[i];
        char perm[4];

        if (!e->path[0])
            continue; /* anonymous: not a library */

        perm[0] = (e->prot & WIFI5G_PROT_R) ? 'r' : '-';
        perm[1] = (e->prot & WIFI5G_PROT_W) ? 'w' : '-';
        perm[2] = (e->prot & WIFI5G_PROT_X) ? 'x' : '-';
        perm[3] = '\0';

        snprintf(m, sizeof(m), "WIFI5G_MAP %s %012llx-%012llx off=%08llx %s",
                 perm,
                 (unsigned long long)e->lo, (unsigned long long)e->hi,
                 (unsigned long long)e->file_off, e->path);
        pm_emit_log(g_api, m);
        hits++;
    }

    snprintf(m, sizeof(m), "WIFI5G_DIAG trigger=%s end mapped=%u",
             trigger, hits);
    pm_emit_log(g_api, m);

    /* Was the library mapped but rejected by our own lookup?
     *
     * The engine asks for a mapping that both ends with the soname AND is
     * readable+executable AND contains the patch offset. A library that is
     * present but mapped r--p only, or whose text segment starts after our
     * offset, would fail all three silently. Report each condition separately
     * so the log distinguishes "absent" from "present but not what we need". */
    {
        static const struct {
            const char *soname;
            uint64_t off;
            uint64_t len;
            const char *what;
        } probes[2] = {
            { WIFI5G_WLAN_SONAME, WIFI5G_WLAN_OFF, WIFI5G_WLAN_LEN, "wlan" },
            { WIFI5G_NETS_SONAME, WIFI5G_NETS_OFF, WIFI5G_NETS_LEN, "nets" },
        };
        unsigned p;

        for (p = 0; p < 2u; p++) {
            uint32_t name_hits = 0, rx_hits = 0, off_hits = 0;

            for (i = 0; i < g_diag_maps.count; i++) {
                const Wifi5gMapEntry *e = &g_diag_maps.entries[i];
                if (!e->path[0] || !wifi5g_path_ends_with(e->path, probes[p].soname))
                    continue;
                name_hits++;
                if ((e->prot & (WIFI5G_PROT_R | WIFI5G_PROT_X)) ==
                    (WIFI5G_PROT_R | WIFI5G_PROT_X))
                    rx_hits++;
                if (probes[p].off >= e->file_off &&
                    probes[p].off + probes[p].len <= e->file_off + (e->hi - e->lo))
                    off_hits++;
            }

            snprintf(m, sizeof(m),
                     "WIFI5G_WHY %s soname=%s by_name=%u by_r_x=%u by_offset=%u "
                     "want_off=%#llx",
                     probes[p].what, probes[p].soname, name_hits, rx_hits,
                     off_hits, (unsigned long long)probes[p].off);
            pm_emit_log(g_api, m);
        }
    }

    /* Is the library mapped in some OTHER process?
     *
     * Wi-Fi is often owned by a separate daemon, and a library loaded there is
     * invisible to /proc/self/maps. If it shows up anywhere else on the system,
     * then the offsets are fine and the module simply is not running in the
     * process that owns the radio — which changes the fix entirely.
     *
     * Two things this scan got wrong the first time, both of which made it
     * unable to find anything even if the library were there:
     *   - it read only 64 bytes of each maps file, which is one or two lines;
     *   - its inner loop used `j + LEN < n` instead of `<=`, so the last LEN
     *     bytes of every buffer were never compared.
     * It reads in chunks now and reports how much it actually consumed, so a
     * "found=0" is a statement about the bytes it read rather than a guess. */
    {
        DIR *d = opendir("/proc");
        if (d) {
            struct dirent *de;
            unsigned scanned = 0, found = 0, skipped = 0;
            uint64_t total_bytes = 0;
            static char chunk[16384];

            while ((de = readdir(d)) != NULL) {
                char path[64];
                FILE *f;
                size_t n, carry;
                uint64_t file_bytes = 0;
                int hit = 0;

                if (de->d_name[0] < '0' || de->d_name[0] > '9')
                    continue;
                /* A hard cap, but reported: "scanned=N, capped" must never be
                 * mistaken for "the system only has N processes". */
                if (scanned >= 512u) {
                    skipped++;
                    continue;
                }
                scanned++;

                snprintf(path, sizeof(path), "/proc/%s/maps", de->d_name);
                f = fopen(path, "r");
                if (!f)
                    continue; /* not ours to read: not a negative result */

                /* A soname can straddle a chunk boundary, so the tail of each
                 * chunk is carried into the next one. Without the overlap a
                 * library whose path happened to land on a 16 KB boundary
                 * would be missed — the same class of silent miss this scan
                 * exists to rule out. */
                carry = 0;
                while ((n = fread(chunk + carry, 1, sizeof(chunk) - 1u - carry, f)) > 0) {
                    unsigned j;
                    size_t have = carry + n;
                    chunk[have] = '\0';
                    file_bytes += (uint64_t)n;

                    if (!hit) {
                        for (j = 0; j + WIFI5G_WLAN_SONAME_LEN <= have; j++) {
                            if (memcmp(chunk + j, WIFI5G_WLAN_SONAME,
                                       WIFI5G_WLAN_SONAME_LEN) == 0) {
                                snprintf(m, sizeof(m),
                                         "WIFI5G_ELSE pid=%s has %s",
                                         de->d_name, WIFI5G_WLAN_SONAME);
                                pm_emit_log(g_api, m);
                                hit = 1;
                                break;
                            }
                        }
                    }
                    if (!hit) {
                        for (j = 0; j + WIFI5G_NETS_SONAME_LEN <= have; j++) {
                            if (memcmp(chunk + j, WIFI5G_NETS_SONAME,
                                       WIFI5G_NETS_SONAME_LEN) == 0) {
                                snprintf(m, sizeof(m),
                                         "WIFI5G_ELSE pid=%s has %s",
                                         de->d_name, WIFI5G_NETS_SONAME);
                                pm_emit_log(g_api, m);
                                hit = 1;
                                break;
                            }
                        }
                    }

                    carry = 0;
                    if (have >= WIFI5G_WLAN_SONAME_LEN) {
                        carry = WIFI5G_WLAN_SONAME_LEN - 1u;
                        memmove(chunk, chunk + have - carry, carry);
                    }
                }
                fclose(f);
                total_bytes += file_bytes;
                found += (unsigned)hit;
            }
            closedir(d);

            snprintf(m, sizeof(m),
                     "WIFI5G_ELSE scanned=%u capped=%u bytes=%llu found=%u",
                     scanned, skipped, (unsigned long long)total_bytes, found);
            pm_emit_log(g_api, m);
        } else {
            pm_emit_log(g_api, "WIFI5G_ELSE /proc not listable");
        }
    }
}

static void *wifi5g_worker(void *arg)
{
    (void)arg;

    /* Wait for appFw.so to be mapped before probing: the libraries this module
     * patches are loaded by the AP process, and a probe that runs too early
     * would report unavailable and then never be retried. */
    for (uint32_t t = 0; t < 50u && !pm_find_so_base("appFw.so"); ++t)
        pm_sleep_ms(100u);

    g_pm_hub = pilot_pm_hub_acquire(g_api);
    if (g_pm_hub && g_pm_hub->register_listener) {
        const PilotPmListenerSpec lspec = {
            .name       = "pilot_wifi5g",
            .priority   = PILOT_PM_PRIO_DEFAULT,
            .on_suspend = NULL,
            .on_resume  = on_pm_resume,
            .user_data  = NULL,
        };
        g_pm_handle = g_pm_hub->register_listener(g_pm_hub, &lspec);
    }
    {
        char hmsg[96];
        snprintf(hmsg, sizeof(hmsg), "WIFI5G_PM_HUB reg=%d",
                 (g_pm_handle >= 0) ? 1 : 0);
        pm_emit_log(g_api, hmsg);
    }

    /* Probe first, so an unsupported body says so in the menu instead of
     * silently doing nothing when the toggle is turned on.
     *
     * A body that is merely not ready must not be written off. The two Wi-Fi
     * libraries are only mapped once Wi-Fi has been switched on, so a probe at
     * boot — with the radio off — cannot see them. That says nothing about
     * whether the body supports the feature, and the user's saved choice has to
     * survive it. */
    {
        PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
        PilotWifi5gState st = wifi5g_status(wifi5g_camera_hal(), NULL, 0, &why);
        int transient = wifi5g_why_is_transient(why);

        pthread_mutex_lock(&g_state_lock);
        g_available = (st != PILOT_WIFI5G_STATE_UNAVAILABLE &&
                       st != PILOT_WIFI5G_STATE_CONFLICT) ? 1 : 0;
        g_transient = (!g_available && transient) ? 1 : 0;
        pthread_mutex_unlock(&g_state_lock);

        emit_probe("boot");

        if (!g_available) {
            const Wifi5gStrings *ui = wifi5g_ui_str();
            /* Whatever the reason, record what the body actually looks like.
             * The probe can only say "not found"; the maps dump says whether
             * the library is absent, spelled differently, or present with a
             * layout the offsets do not fit. */
            emit_maps_diagnostic("boot");
            if (g_transient) {
                /* Nothing to announce: this is the ordinary state of a camera
                 * that booted with Wi-Fi off. The toggle keeps whatever the
                 * user asked for and the menu loop retries. */
                update_module_desc();
            } else {
                wifi5g_toast(ui->toast_unavailable, 3500u);
                /* A body we cannot patch must not keep an enabled toggle
                 * around: it would re-arm on every resume and fail every
                 * time. */
                pthread_mutex_lock(&g_state_lock);
                if (g_desired) {
                    g_desired = 0;
                    g_wifi5g_options[0].value = 0;
                }
                pthread_mutex_unlock(&g_state_lock);
                save_config(0);
                update_module_desc();
            }
        }
    }

    pthread_mutex_lock(&g_state_lock);
    int boot_want = g_desired;
    int boot_avail = g_available;
    pthread_mutex_unlock(&g_state_lock);

    if (boot_want && boot_avail) {
        int ok = run_transition(1, "boot", 0);
        pthread_mutex_lock(&g_state_lock);
        if (ok) {
            g_applied = 1;
        } else {
            g_desired = 0;
            g_wifi5g_options[0].value = 0;
        }
        int snap = g_applied;
        pthread_mutex_unlock(&g_state_lock);
        save_config(snap);
    }
    update_module_desc();

    /* Interactive menu event loop. */
    for (;;) {
        int want, avail, transient;
        int from_menu;

        pthread_mutex_lock(&g_state_lock);
        while (!g_pending) {
            if (pilot_pm_is_suspending(g_pm_hub)) {
                pthread_cond_wait(&g_state_cond, &g_state_lock);
                continue;
            }
            if (!g_available && g_transient && g_desired) {
                /* The user asked for this and the body is only waiting for the
                 * radio stack to come up. Poll instead of sleeping forever: no
                 * menu event will arrive to wake us when Wi-Fi is switched on,
                 * and the patch has to be applied after that, not before. */
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_sec += 1;
                pthread_cond_timedwait(&g_state_cond, &g_state_lock, &ts);
                break;
            }
            pthread_cond_wait(&g_state_cond, &g_state_lock);
        }
        /* Whether a real menu event woke us, or the poll timer did. Only the
         * first one may talk to the user: a toast every second would be a
         * banner storm over the Live View. */
        from_menu = g_pending;
        g_pending = 0;
        want = g_desired;
        avail = g_available;
        transient = g_transient;
        pthread_mutex_unlock(&g_state_lock);

        /* Re-probe whenever the last look was inconclusive. The libraries
         * appear the moment Wi-Fi Connect is switched on, and nothing else
         * will tell us. */
        if (!avail) {
            PilotWifi5gWhy why = PILOT_WIFI5G_WHY_NONE;
            PilotWifi5gState st = wifi5g_status(wifi5g_camera_hal(), NULL, 0, &why);
            int now_transient = wifi5g_why_is_transient(why);

            pthread_mutex_lock(&g_state_lock);
            g_available = (st != PILOT_WIFI5G_STATE_UNAVAILABLE &&
                           st != PILOT_WIFI5G_STATE_CONFLICT) ? 1 : 0;
            g_transient = (!g_available && now_transient) ? 1 : 0;
            avail = g_available;
            transient = g_transient;
            pthread_mutex_unlock(&g_state_lock);

            if (!avail && transient) {
                /* Still waiting. Keep the user's choice — rolling the toggle
                 * back here is the bug that made this feature unusable — and
                 * say what to do, but only in answer to a menu action. */
                if (want && from_menu) {
                    const Wifi5gStrings *ui = wifi5g_ui_str();
                    wifi5g_toast(ui->toast_transient, 3500u);
                }
                emit_probe("wait");
                /* Dump again when the user actually touched the menu: that is
                 * the moment they have presumably switched Wi-Fi on, and it is
                 * the only point where the answer can have changed since boot.
                 * The poll path stays quiet so a boot left waiting does not
                 * rewrite the whole map table once a second. */
                if (from_menu)
                    emit_maps_diagnostic("menu");
                update_module_desc();
                continue;
            }
            if (!avail) {
                /* A real refusal now: foreign bytes, or an image that is not
                 * this firmware. Retrying will not change it. */
                const Wifi5gStrings *ui = wifi5g_ui_str();
                if (from_menu)
                    wifi5g_toast(ui->toast_unavailable, 3500u);
                pthread_mutex_lock(&g_state_lock);
                g_desired = g_applied;
                g_wifi5g_options[0].value = g_applied;
                pthread_mutex_unlock(&g_state_lock);
                save_config(g_applied);
                update_module_desc();
                continue;
            }
            /* The body just became available with the toggle already on: apply
             * it now, because the user's intent was recorded earlier. */
            emit_probe("ready");
        }

        int ok = run_transition(want, "menu", 1);

        pthread_mutex_lock(&g_state_lock);
        if (ok) {
            g_applied = want;
        } else {
            g_desired = g_applied;
            g_wifi5g_options[0].value = g_applied;
        }
        int snap = g_applied;
        pthread_mutex_unlock(&g_state_lock);
        /* Persist what the body actually holds, not what the toggle asked for.
         * On a failed transition this rewrites the same value it already had,
         * which keeps config.txt and RAM from drifting apart. */
        save_config(snap);
        update_module_desc();
    }
    return NULL;
}

__attribute__((visibility("default")))
const char *PILOT_MODULE_MODEL_FN(void)
{
    return PILOT_MODEL_ID;
}

__attribute__((visibility("default")))
PilotStatus pilot_module_init(const PilotApi *api)
{
    if (!pm_api_compatible(api, sizeof(PilotApi)))
        return PILOT_STATUS_UNSUPPORTED;

    pthread_mutex_lock(&g_init_lock);
    if (g_started) {
        pthread_mutex_unlock(&g_init_lock);
        return PILOT_STATUS_OK;
    }

    g_api = api;
    g_sdk = pilot_sdk_bind(&g_sdk_storage, api);
    g_started = 1;

    /* Ships disabled: an absent config file leaves the body untouched. */
    struct wifi5g_config cfg = { .enabled = 0 };
    (void)g_sdk->config->load(g_sdk->config, CONFIG_FILE_NAME, &cfg, &k_wifi5g_config_schema);
    g_desired = cfg.enabled ? 1 : 0;
    g_wifi5g_options[0].value = g_desired;
    save_config(g_desired);

    const PilotUiMenuSpec menu_spec = {
        .struct_size  = sizeof(PilotUiMenuSpec),
        .options      = g_wifi5g_options,
        .option_count = sizeof(g_wifi5g_options) / sizeof(g_wifi5g_options[0]),
        .langs        = k_wifi5g_langs,
        .lang_count   = sizeof(k_wifi5g_langs) / sizeof(k_wifi5g_langs[0]),
    };
    PilotStatus ust = pilot_ui_register_menu(MODULE_SO_NAME, &menu_spec);

    char msg[128];
    if (ust != PILOT_STATUS_OK) {
        snprintf(msg, sizeof(msg), "WIFI5G_MENU_REG_FAIL status=%d", (int)ust);
    } else {
        snprintf(msg, sizeof(msg), "WIFI5G_MENU_READY enabled=%d model=%s",
                 g_desired, PILOT_MODEL_ID);
    }
    pm_emit_log(api, msg);
    pthread_mutex_unlock(&g_init_lock);

    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&tid, &attr, wifi5g_worker, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0)
        return PILOT_STATUS_SYSTEM;
    return PILOT_STATUS_OK;
}
