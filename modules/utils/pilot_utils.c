/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
/* Pilot: Utils — Unified Runtime Utility Patches Module (ILCE-6700 FW 2.00)
 *
 * Integrates standalone runtime RAM utilities behind one Pilot menu entry
 * with persistent config.txt, bilingual UI, live toggle, and status diagnostics:
 *   1. SD Card Speed Limit Bypass (libmpr.so 20B MPR-only patch)
 *   2. Shutter Close on Off & Silent Linkage
 *   3. FL2 / FL3 + SD Card Color Filter (.bin) Hot-Swap
 */

#define _GNU_SOURCE
#include "pilot_utils.h"
#include "pilot_mod_util.h"
#include "pilot_sdk.h"
#include "pilot_ui.h"
#include "localization.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define MODULE_SO_NAME   "pilot_utils.so"
#define CONFIG_FILE_NAME "config.txt"

struct utils_config {
    int sd_speed;
    int shutter_off;
    int c5_look;
    int c6_look;
};

static const PilotConfigInt k_utils_config_fields[] = {
    PILOT_CONFIG_INT(struct utils_config, sd_speed,    0, 0, 1),
    PILOT_CONFIG_INT(struct utils_config, shutter_off, 0, 0, 1),
    PILOT_CONFIG_INT(struct utils_config, c5_look,     0, 0, 15),
    PILOT_CONFIG_INT(struct utils_config, c6_look,     0, 0, 15),
};

static const PilotConfigSchema k_utils_config_schema =
    PILOT_CONFIG_SCHEMA(struct utils_config, k_utils_config_fields, 128);

static const PilotApi *g_api = NULL;
static PilotSdk g_sdk_storage;
static const PilotSdk *g_sdk = NULL;

static pthread_mutex_t g_init_lock  = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_state_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_state_cond = PTHREAD_COND_INITIALIZER;

static int g_started = 0;
static struct utils_config g_desired = { 0, 0, 0, 0 };
static struct utils_config g_applied = { 0, 0, 0, 0 };

static volatile int g_pm_suspending     = 0;
static volatile int g_pm_ap_parked      = 0;
static int          g_pm_resume_pending = 0; /* protected by g_state_lock */

static void utils_toast(const char *text, uint32_t duration_ms)
{
    pm_toast_show("utils_toast", 16, 424, 608, 36, text, duration_ms);
}

static void save_config(const struct utils_config *cfg)
{
    if (!g_sdk || !g_sdk->config)
        return;
    (void)g_sdk->config->save(g_sdk->config, CONFIG_FILE_NAME, cfg, &k_utils_config_schema);
}

static void on_sd_speed_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int want = opt->value ? 1 : 0;
    pthread_mutex_lock(&g_state_lock);
    g_desired.sd_speed = want;
    struct utils_config snap = g_desired;
    pthread_cond_signal(&g_state_cond);
    pthread_mutex_unlock(&g_state_lock);
    save_config(&snap);
}

static uint64_t rd_u64_le(uint64_t addr)
{
    uint64_t v = 0;
    memcpy(&v, (const void *)(uintptr_t)addr, sizeof(v));
    return v;
}

static uint32_t rd_u32_le(uint64_t addr)
{
    uint32_t v = 0;
    memcpy(&v, (const void *)(uintptr_t)addr, sizeof(v));
    return v;
}

static int utils_wait_appfw_ready(uint32_t max_tries, uint32_t step_ms)
{
    PilotApProcMaps maps;
    for (uint32_t t = 0; t < max_tries; ++t) {
        if (__atomic_load_n(&g_pm_suspending, __ATOMIC_ACQUIRE))
            return 0;
        if (pilot_ap_load_maps(&maps) && maps.appfw_base) {
            uint64_t base = maps.appfw_base;
            if (pilot_ap_find_region(&maps, base + 0x4F21310ull, 4u) >= 0 &&
                rd_u32_le(base + 0x4F21310ull) == 4u &&
                pilot_ap_find_region(&maps, base + 0x8D22478ull, 8u) >= 0) {
                uint64_t mgr = rd_u64_le(base + 0x8D22478ull);
                if (mgr && pilot_ap_find_region(&maps, mgr, 0x80u) >= 0) {
                    const volatile uint8_t *m = (const volatile uint8_t *)(uintptr_t)mgr;
                    if (m[0x78] == 1u && m[8] == 0u && m[9] == 0u)
                        return 1;
                }
            }
        }
        pm_sleep_ms(step_ms);
    }
    return 0;
}

static void on_appfw_suspend(void)
{
    __atomic_store_n(&g_pm_suspending, 1, __ATOMIC_RELEASE);
    int parked = fl23_on_suspend_park_ap();
    __atomic_store_n(&g_pm_ap_parked, parked, __ATOMIC_RELEASE);
}

static void on_appfw_resume(void)
{
    __atomic_store_n(&g_pm_suspending, 0, __ATOMIC_RELEASE);
    pthread_mutex_lock(&g_state_lock);
    g_pm_resume_pending = 1;
    pthread_cond_signal(&g_state_cond);
    pthread_mutex_unlock(&g_state_lock);
}

static void on_shutter_off_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int want = opt->value ? 1 : 0;
    pthread_mutex_lock(&g_state_lock);
    g_desired.shutter_off = want;
    struct utils_config snap = g_desired;
    pthread_cond_signal(&g_state_cond);
    pthread_mutex_unlock(&g_state_lock);
    save_config(&snap);
}

static void on_c5_look_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int want = opt->value;
    if (want < 0 || (size_t)want >= fl23_get_choice_count())
        want = 0;
    pthread_mutex_lock(&g_state_lock);
    g_desired.c5_look = want;
    struct utils_config snap = g_desired;
    pthread_cond_signal(&g_state_cond);
    pthread_mutex_unlock(&g_state_lock);
    save_config(&snap);
}

static void on_c6_look_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int want = opt->value;
    if (want < 0 || (size_t)want >= fl23_get_choice_count())
        want = 0;
    pthread_mutex_lock(&g_state_lock);
    g_desired.c6_look = want;
    struct utils_config snap = g_desired;
    pthread_cond_signal(&g_state_cond);
    pthread_mutex_unlock(&g_state_lock);
    save_config(&snap);
}

static PilotUiOption g_utils_options[] = {
    {
        .label     = "SD Speed Bypass",
        .kind      = PILOT_UI_OPT_BOOL,
        .value     = 0,
        .on_change = on_sd_speed_change,
    },
    {
        .label     = "Shutter Close on Off",
        .kind      = PILOT_UI_OPT_BOOL,
        .value     = 0,
        .on_change = on_shutter_off_change,
    },
    {
        .label     = "Custom 5+ST",
        .kind      = PILOT_UI_OPT_ENUM,
        .value     = 0,
        .on_change = on_c5_look_change,
    },
    {
        .label     = "Custom 6+ST",
        .kind      = PILOT_UI_OPT_ENUM,
        .value     = 0,
        .on_change = on_c6_look_change,
    },
};

static int run_tool_transition(const PilotUtilTool *tool,
                               int enable,
                               const char *trigger,
                               int show_ui_toast)
{
    char detail[160] = {0};
    char msg[256];
    int ok = enable
        ? tool->apply(g_api, detail, sizeof(detail))
        : tool->revert(g_api, detail, sizeof(detail));

    snprintf(msg, sizeof(msg), "UTILS_%s trigger=%s op=%s ok=%d detail=%s",
             tool->id, trigger, enable ? "apply" : "revert", ok, detail);
    pm_emit_log(g_api, msg);

    if (show_ui_toast) {
        const UtilsStrings *ui = utils_ui_str();
        if (tool == &g_util_sd_speed) {
            utils_toast(ok ? (enable ? ui->toast_sd_on : ui->toast_sd_off)
                           : ui->toast_sd_err,
                        ok ? 2500u : 3500u);
        } else if (tool == &g_util_shutter_off) {
            utils_toast(ok ? (enable ? ui->toast_shutter_on : ui->toast_shutter_off)
                           : ui->toast_shutter_err,
                        ok ? 2500u : 3500u);
        } else if (tool == &g_util_fl23) {
            utils_toast(ok ? (enable ? ui->toast_fl23_on : ui->toast_fl23_off)
                           : ui->toast_fl23_err,
                        ok ? 2500u : 3500u);
        }
    }
    return ok;
}

static int run_looks_transition(int c5_idx, int c6_idx,
                                const char *trigger, int show_ui_toast)
{
    char detail[160] = {0};
    char msg[256];
    int ok = fl23_set_slots(g_api, c5_idx, c6_idx, detail, sizeof(detail));
    snprintf(msg, sizeof(msg), "UTILS_fl23 trigger=%s c5=%d c6=%d ok=%d detail=%s",
             trigger, c5_idx, c6_idx, ok, detail);
    pm_emit_log(g_api, msg);

    if (show_ui_toast) {
        if (!ok) {
            utils_toast("Custom 5/6 Look: Failed", 3500u);
        } else if (c5_idx == 0 && c6_idx == 0) {
            utils_toast("Custom 5/6 Look: OFF", 2500u);
        } else {
            const char *const *labels = fl23_get_choice_labels();
            char tbuf[96];
            snprintf(tbuf, sizeof(tbuf), "C5:%s / C6:%s",
                     labels[c5_idx], labels[c6_idx]);
            utils_toast(tbuf, 2500u);
        }
    }
    return ok;
}

static void handle_menu_looks(int want_c5, int want_c6)
{
    int ok = run_looks_transition(want_c5, want_c6, "menu", 1);
    pthread_mutex_lock(&g_state_lock);
    if (ok) {
        g_applied.c5_look = want_c5;
        g_applied.c6_look = want_c6;
    } else {
        g_applied.c5_look = 0;
        g_applied.c6_look = 0;
        g_desired.c5_look = 0;
        g_desired.c6_look = 0;
        g_utils_options[2].value = 0;
        g_utils_options[3].value = 0;
        struct utils_config snap = g_desired;
        pthread_mutex_unlock(&g_state_lock);
        save_config(&snap);
        pthread_mutex_lock(&g_state_lock);
    }
    pthread_mutex_unlock(&g_state_lock);
    if (ok)
        fl23_refresh_lv(g_api);
}

static void handle_menu_toggle(const PilotUtilTool *tool,
                               int want,
                               int *desired_field,
                               int *applied_field,
                               PilotUiOption *opt)
{
    int ok = run_tool_transition(tool, want, "menu", 1);
    pthread_mutex_lock(&g_state_lock);
    if (ok) {
        *applied_field = want;
    } else {
        *desired_field = *applied_field;
        opt->value = *applied_field;
        struct utils_config snap = g_desired;
        pthread_mutex_unlock(&g_state_lock);
        save_config(&snap);
        pthread_mutex_lock(&g_state_lock);
    }
    pthread_mutex_unlock(&g_state_lock);
}

static void handle_resume_reapply(int cur_c5, int cur_c6)
{
    int parked = __atomic_exchange_n(&g_pm_ap_parked, 0, __ATOMIC_ACQ_REL);
    char rmsg[128];
    snprintf(rmsg, sizeof(rmsg), "UTILS_PM_RESUME ap_parked=%d c5=%d c6=%d",
             parked, cur_c5, cur_c6);
    pm_emit_log(g_api, rmsg);

    if (cur_c5 <= 0 && cur_c6 <= 0)
        return;

    int ready = utils_wait_appfw_ready(150u, 100u);
    if (__atomic_load_n(&g_pm_suspending, __ATOMIC_ACQUIRE))
        return;

    char detail[160] = {0};
    int need_lv = 0;
    int ok = 0;
    if (ready) {
        ok = fl23_resume_reapply(g_api, cur_c5, cur_c6, &need_lv, detail, sizeof(detail));
    } else {
        snprintf(detail, sizeof(detail), "engine_not_ready");
    }

    char lmsg[256];
    snprintf(lmsg, sizeof(lmsg), "UTILS_fl23 trigger=resume c5=%d c6=%d ok=%d detail=%s",
             cur_c5, cur_c6, ok, detail);
    pm_emit_log(g_api, lmsg);

    pthread_mutex_lock(&g_state_lock);
    if (ok) {
        g_applied.c5_look = cur_c5;
        g_applied.c6_look = cur_c6;
    } else if (!__atomic_load_n(&g_pm_suspending, __ATOMIC_ACQUIRE)) {
        g_applied.c5_look = 0;
        g_applied.c6_look = 0;
        g_desired.c5_look = 0;
        g_desired.c6_look = 0;
        g_utils_options[2].value = 0;
        g_utils_options[3].value = 0;
        struct utils_config snap = g_desired;
        pthread_mutex_unlock(&g_state_lock);
        save_config(&snap);
        pthread_mutex_lock(&g_state_lock);
    }
    pthread_mutex_unlock(&g_state_lock);

    if (ok && need_lv && !__atomic_load_n(&g_pm_suspending, __ATOMIC_ACQUIRE))
        fl23_refresh_lv(g_api);
}

static void *utils_worker(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_state_lock);
    struct utils_config boot_cfg = g_desired;
    pthread_mutex_unlock(&g_state_lock);

    /* 1. Apply SD Speed Bypass immediately at boot if enabled (libmpr.so is already mapped). */
    if (boot_cfg.sd_speed) {
        int ok = run_tool_transition(&g_util_sd_speed, 1, "boot", 0);
        pthread_mutex_lock(&g_state_lock);
        g_applied.sd_speed = ok ? 1 : 0;
        if (!ok) {
            g_desired.sd_speed = 0;
            g_utils_options[0].value = 0;
        }
        pthread_mutex_unlock(&g_state_lock);
    }

    /* 2. Apply appFw.so runtime patches once engine_manager finishes support initialization. */
    if (boot_cfg.shutter_off || boot_cfg.c5_look || boot_cfg.c6_look) {
        int ready = utils_wait_appfw_ready(150u, 100u);
        if (boot_cfg.shutter_off) {
            int ok = ready ? run_tool_transition(&g_util_shutter_off, 1, "boot", 0) : 0;
            if (!ready)
                pm_emit_log(g_api, "UTILS_shutter_off trigger=boot skip=ENGINE_NOT_READY_TIMEOUT");
            pthread_mutex_lock(&g_state_lock);
            g_applied.shutter_off = ok ? 1 : 0;
            if (!ok) {
                g_desired.shutter_off = 0;
                g_utils_options[1].value = 0;
            }
            pthread_mutex_unlock(&g_state_lock);
            if (ok)
                fl23_refresh_lv(g_api);
        }
        if (boot_cfg.c5_look || boot_cfg.c6_look) {
            int ok = ready ? run_looks_transition(boot_cfg.c5_look, boot_cfg.c6_look, "boot", 0) : 0;
            if (!ready)
                pm_emit_log(g_api, "UTILS_fl23 trigger=boot skip=ENGINE_NOT_READY_TIMEOUT");
            pthread_mutex_lock(&g_state_lock);
            g_applied.c5_look = ok ? boot_cfg.c5_look : 0;
            g_applied.c6_look = ok ? boot_cfg.c6_look : 0;
            if (!ok) {
                g_desired.c5_look = 0;
                g_desired.c6_look = 0;
                g_utils_options[2].value = 0;
                g_utils_options[3].value = 0;
            }
            pthread_mutex_unlock(&g_state_lock);
            if (ok)
                fl23_refresh_lv(g_api);
        }
    }

    /* 2b. Install deterministic WBI suspend/resume lifecycle hooks in appFw.so (pure RAM). */
    for (uint32_t t = 0; t < 50u && !pm_find_so_base("appFw.so"); ++t)
        pm_sleep_ms(100u);
    {
        int sus_ok = 0, res_ok = 0;
        (void)fl23_install_pm_hooks(on_appfw_suspend, on_appfw_resume, &sus_ok, &res_ok);
        char hmsg[64];
        snprintf(hmsg, sizeof(hmsg), "UTILS_PM_HOOK sus=%d res=%d", sus_ok, res_ok);
        pm_emit_log(g_api, hmsg);
    }

    /* 3. Interactive menu + resume event loop (single worker serializes all CP ops). */
    for (;;) {
        pthread_mutex_lock(&g_state_lock);
        while (__atomic_load_n(&g_pm_suspending, __ATOMIC_ACQUIRE) ||
               (!g_pm_resume_pending &&
                g_desired.sd_speed == g_applied.sd_speed &&
                g_desired.shutter_off == g_applied.shutter_off &&
                g_desired.c5_look == g_applied.c5_look &&
                g_desired.c6_look == g_applied.c6_look)) {
            pthread_cond_wait(&g_state_cond, &g_state_lock);
        }
        int do_resume = g_pm_resume_pending;
        g_pm_resume_pending = 0;
        int cur_c5 = g_desired.c5_look;
        int cur_c6 = g_desired.c6_look;
        int do_sd  = (g_desired.sd_speed != g_applied.sd_speed);
        int want_sd = g_desired.sd_speed;
        int do_sh  = (g_desired.shutter_off != g_applied.shutter_off);
        int want_sh = g_desired.shutter_off;
        int do_fl  = (!do_resume) && (g_desired.c5_look != g_applied.c5_look ||
                                      g_desired.c6_look != g_applied.c6_look);
        int want_c5 = g_desired.c5_look;
        int want_c6 = g_desired.c6_look;
        pthread_mutex_unlock(&g_state_lock);

        if (do_resume)
            handle_resume_reapply(cur_c5, cur_c6);
        if (do_sd)
            handle_menu_toggle(&g_util_sd_speed, want_sd, &g_desired.sd_speed, &g_applied.sd_speed, &g_utils_options[0]);
        if (do_sh)
            handle_menu_toggle(&g_util_shutter_off, want_sh, &g_desired.shutter_off, &g_applied.shutter_off, &g_utils_options[1]);
        if (do_fl)
            handle_menu_looks(want_c5, want_c6);
    }
    return NULL;
}

__attribute__((visibility("default")))
PilotStatus pilot_module_init(const PilotApi *api)
{
    if (!pm_api_compatible(api, sizeof(PilotApi)))
        return PILOT_STATUS_INVALID_ARGUMENT;

    pthread_mutex_lock(&g_init_lock);
    if (g_started) {
        pthread_mutex_unlock(&g_init_lock);
        return PILOT_STATUS_OK;
    }
    g_api = api;
    g_sdk = pilot_sdk_bind(&g_sdk_storage, api);
    g_started = 1;

    fl23_init_presets(api);
    size_t choice_cnt = fl23_get_choice_count();
    const char *const *choice_labels = fl23_get_choice_labels();
    g_utils_options[2].choices      = choice_labels;
    g_utils_options[2].choice_count = choice_cnt;
    g_utils_options[3].choices      = choice_labels;
    g_utils_options[3].choice_count = choice_cnt;

    (void)g_sdk->config->load(g_sdk->config, CONFIG_FILE_NAME,
                              &g_desired, &k_utils_config_schema);
    if (g_desired.c5_look < 0 || (size_t)g_desired.c5_look >= choice_cnt)
        g_desired.c5_look = 0;
    if (g_desired.c6_look < 0 || (size_t)g_desired.c6_look >= choice_cnt)
        g_desired.c6_look = 0;

    g_utils_options[0].value = g_desired.sd_speed;
    g_utils_options[1].value = g_desired.shutter_off;
    g_utils_options[2].value = g_desired.c5_look;
    g_utils_options[3].value = g_desired.c6_look;
    save_config(&g_desired);

    const PilotUiMenuSpec menu_spec = {
        .struct_size  = sizeof(PilotUiMenuSpec),
        .options      = g_utils_options,
        .option_count = sizeof(g_utils_options) / sizeof(g_utils_options[0]),
        .langs        = k_utils_langs,
        .lang_count   = sizeof(k_utils_langs) / sizeof(k_utils_langs[0]),
    };
    PilotStatus ust = pilot_ui_register_menu(MODULE_SO_NAME, &menu_spec);

    char msg[128];
    if (ust != PILOT_STATUS_OK) {
        snprintf(msg, sizeof(msg), "UTILS_MENU_REG_FAIL status=%d", (int)ust);
    } else {
        snprintf(msg, sizeof(msg), "UTILS_MENU_READY sd=%d sht=%d c5=%d c6=%d n=%zu",
                 g_desired.sd_speed, g_desired.shutter_off,
                 g_desired.c5_look, g_desired.c6_look, choice_cnt);
    }
    pm_emit_log(api, msg);
    pthread_mutex_unlock(&g_init_lock);

    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&tid, &attr, utils_worker, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0)
        return PILOT_STATUS_SYSTEM;
    return PILOT_STATUS_OK;
}
