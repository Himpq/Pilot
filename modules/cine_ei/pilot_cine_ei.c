/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Cine EI / Cine EI Quick research (ILCE-6700 FW 2.00 offsets and unlock model):
 *   - https://github.com/xyzhangxin/sony-a6700-powerful     (GPL-3.0-only)
 *       upstream a6700-2.00.json, the original offset source
 *   - https://github.com/Mehanna98/Project-Wildcard-a6700   (GPL-3.0)
 *   - https://github.com/Mehanna98/sony-a6700-open-gate      (GPL-3.0)
 */
/* Pilot: Cine EI / Cine EI Quick (ILCE-6700 FW 2.00)
 *
 * Module entry point, bilingual MenuUI registration, config persistence and a
 * background worker that applies / reverts the RAM unlock. The patch itself
 * lives in pilot_cine_ei_tool.c.
 *
 * This module ships DISABLED by default, unlike flex_exposure. Two reasons:
 *   1. It rewrites nine live R-X instruction sites, not just data bytes.
 *   2. The feature is not battery-pull safe. Selecting Cine EI in the camera
 *      menu makes the stock set_log_shooting() setter persist Log mode 2/3 to
 *      flash; a later disable then leaves the body in Cine EI with a locked EI
 *      panel. An opt-in switch keeps that decision with the user.
 */

#define _GNU_SOURCE
#include "pilot_cine_ei.h"
#include "pilot_ap_hook.h"
#include "pilot_compat.h"
#include "pilot_mod_util.h"
#include "pilot_pm_hook.h"
#include "pilot_sdk.h"
#include "pilot_target_select.h"
#include "pilot_ui.h"
#include "localization.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define MODULE_SO_NAME   "pilot_cine_ei.so"
#define CONFIG_FILE_NAME "config.txt"

PILOT_MODULE_META("cine_ei", "0.1.0", "pm_hub=1")

struct cine_config {
    int enabled;
};

static const PilotConfigInt k_cine_config_fields[] = {
    PILOT_CONFIG_INT(struct cine_config, enabled, 0, 0, 1),
};

static const PilotConfigSchema k_cine_config_schema =
    PILOT_CONFIG_SCHEMA(struct cine_config, k_cine_config_fields, 64);

static const PilotApi *g_api = NULL;
static PilotSdk g_sdk_storage;
static const PilotSdk *g_sdk = NULL;

static pthread_mutex_t g_init_lock  = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_state_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_state_cond = PTHREAD_COND_INITIALIZER;

static int g_started = 0;
static int g_desired = 0;
static int g_applied = 0;

static PilotPmHub *g_pm_hub    = NULL;
static int         g_pm_handle = -1;

static void save_config(int enabled)
{
    if (!g_sdk || !g_sdk->config)
        return;
    struct cine_config cfg = { .enabled = enabled };
    (void)g_sdk->config->save(g_sdk->config, CONFIG_FILE_NAME, &cfg, &k_cine_config_schema);
}

/* Show a short status line on the camera screen.
 *
 * pm_toast_show() only reaches the canvas text slots, which need an attached
 * Live View panel; with no panel on screen the text is accepted but never
 * drawn. The MenuUI banner (pilot_ui_text_show_v1) is independent of the
 * canvas, so it is used as the primary channel here and the canvas slot is
 * only a fallback for setups that do draw a panel. */
static void cine_toast(const char *text, uint32_t duration_ms)
{
    typedef PilotStatus (*cine_banner_fn)(const char *, uint32_t);
    static cine_banner_fn s_banner;
    static int s_banner_resolved;

    if (!s_banner_resolved) {
        s_banner = (cine_banner_fn)dlsym(RTLD_DEFAULT, "pilot_ui_text_show_v1");
        s_banner_resolved = 1;
    }
    if (s_banner) {
        if (s_banner(text, duration_ms) == PILOT_STATUS_OK)
            return;
    }
    pm_toast_show("cine_ei_toast", 16, 424, 608, 36, text, duration_ms);
}

static void update_module_desc(void)
{
    const CineStrings *ui = cine_ui_str();
    pthread_mutex_lock(&g_state_lock);
    int applied = g_applied;
    int desired = g_desired;
    pthread_mutex_unlock(&g_state_lock);

    const char *text = (applied == desired)
        ? (applied ? ui->desc_on : ui->desc_off)
        : ui->desc_err;
    (void)pilot_ui_set_module_desc(MODULE_SO_NAME, text);
}

static int run_transition(int enable, const char *trigger, int show_toast)
{
    char detail[96] = {0};
    char msg[192];
    int ok = enable
        ? cine_ei_apply(g_api, detail, sizeof(detail))
        : cine_ei_revert(g_api, detail, sizeof(detail));

    snprintf(msg, sizeof(msg), "CINE_%s trigger=%s op=%s ok=%d detail=%s",
             enable ? "APPLY" : "REVERT", trigger, enable ? "apply" : "revert", ok, detail);
    pm_emit_log(g_api, msg);

    if (show_toast) {
        const CineStrings *ui = cine_ui_str();
        if (!ok) {
            cine_toast(ui->toast_err, 3500u);
        } else if (enable) {
            cine_toast(ui->toast_on, 2500u);
        } else {
            /* The RAM side is stock again, but Log Shooting may still be
             * persisted in flash. Say so instead of implying a clean undo. */
            cine_toast(ui->toast_warn, 4500u);
        }
    }
    return ok;
}

static void on_enable_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int want = opt->value ? 1 : 0;

    pthread_mutex_lock(&g_state_lock);
    g_desired = want;
    pthread_cond_signal(&g_state_cond);
    pthread_mutex_unlock(&g_state_lock);

    save_config(want);
}

/* The menu exposes exactly one option: the unlock switch.
 *
 * There is deliberately no self-test action. State diagnostics stay in the
 * log (CINE_APPLY / CINE_REVERT / CINE_PM_REAPPLY), which is where a developer
 * looks; an extra "Run (n)" row in the user menu only raises questions about
 * what the parenthesised counter means. */
static PilotUiOption g_cine_options[] = {
    {
        .label     = "Cine EI / Cine EI Quick",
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
    pthread_mutex_unlock(&g_state_lock);

    char msg[128];
    snprintf(msg, sizeof(msg), "CINE_PM_RESUME ep=%u ap=%d cp=%d want=%d",
             info->epoch, info->ap_ready, info->cp_ready, want);
    pm_emit_log(g_api, msg);

    /* The AP process survives WBI suspend, but the exclusion engine may rebuild
     * its support state on resume. Re-apply idempotently when enabled. */
    if (want && info->ap_ready && !pilot_pm_is_interrupted(info->hub, info->epoch)) {
        char detail[96] = {0};
        int ok = cine_ei_apply(g_api, detail, sizeof(detail));
        char amsg[192];
        snprintf(amsg, sizeof(amsg), "CINE_PM_REAPPLY ok=%d detail=%s", ok, detail);
        pm_emit_log(g_api, amsg);
    }
}

static void *cine_worker(void *arg)
{
    (void)arg;

    /* Acquire the shared WBI suspend/resume hub before touching engine state. */
    for (uint32_t t = 0; t < 50u && !pm_find_so_base("appFw.so"); ++t)
        pm_sleep_ms(100u);
    g_pm_hub = pilot_pm_hub_acquire(g_api);
    if (g_pm_hub && g_pm_hub->register_listener) {
        const PilotPmListenerSpec lspec = {
            .name       = "pilot_cine_ei",
            .priority   = PILOT_PM_PRIO_DEFAULT,
            .on_suspend = NULL,
            .on_resume  = on_pm_resume,
            .user_data  = NULL,
        };
        g_pm_handle = g_pm_hub->register_listener(g_pm_hub, &lspec);
    }
    {
        PilotPmStats st;
        memset(&st, 0, sizeof(st));
        if (g_pm_hub && g_pm_hub->get_stats)
            g_pm_hub->get_stats(g_pm_hub, &st);
        char hmsg[96];
        snprintf(hmsg, sizeof(hmsg), "CINE_PM_HUB reg=%d sus=%d res=%d",
                 (g_pm_handle >= 0) ? 1 : 0, st.suspend_hooked, st.resume_hooked);
        pm_emit_log(g_api, hmsg);
    }

    /* Boot apply: wait until engine_manager finished support initialization,
     * otherwise the live support map is still empty and the menu stays hidden. */
    pthread_mutex_lock(&g_state_lock);
    int boot_want = g_desired;
    pthread_mutex_unlock(&g_state_lock);

    if (boot_want) {
        int ready = pilot_pm_wait_appfw_ready(150u, 100u, g_pm_hub);
        if (!ready) {
            pm_emit_log(g_api, "CINE_APPLY trigger=boot skip=ENGINE_NOT_READY_TIMEOUT");
        } else {
            int ok = run_transition(1, "boot", 0);
            pthread_mutex_lock(&g_state_lock);
            if (ok) {
                g_applied = 1;
            } else {
                g_desired = 0;
                g_cine_options[0].value = 0;
                pthread_mutex_unlock(&g_state_lock);
                save_config(0);
                pthread_mutex_lock(&g_state_lock);
            }
            pthread_mutex_unlock(&g_state_lock);
        }
    }
    update_module_desc();

    /* Interactive menu event loop. */
    for (;;) {
        pthread_mutex_lock(&g_state_lock);
        while (pilot_pm_is_suspending(g_pm_hub) || g_desired == g_applied)
            pthread_cond_wait(&g_state_cond, &g_state_lock);
        int want = g_desired;
        pthread_mutex_unlock(&g_state_lock);

        int ok = run_transition(want, "menu", 1);

        pthread_mutex_lock(&g_state_lock);
        if (ok) {
            g_applied = want;
        } else {
            g_desired = g_applied;
            g_cine_options[0].value = g_applied;
            int snap = g_applied;
            pthread_mutex_unlock(&g_state_lock);
            save_config(snap);
            pthread_mutex_lock(&g_state_lock);
        }
        pthread_mutex_unlock(&g_state_lock);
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
    struct cine_config cfg = { .enabled = 0 };
    (void)g_sdk->config->load(g_sdk->config, CONFIG_FILE_NAME, &cfg, &k_cine_config_schema);
    g_desired = cfg.enabled ? 1 : 0;
    g_cine_options[0].value = g_desired;
    save_config(g_desired);

    const PilotUiMenuSpec menu_spec = {
        .struct_size  = sizeof(PilotUiMenuSpec),
        .options      = g_cine_options,
        .option_count = sizeof(g_cine_options) / sizeof(g_cine_options[0]),
        .langs        = k_cine_langs,
        .lang_count   = sizeof(k_cine_langs) / sizeof(k_cine_langs[0]),
    };
    PilotStatus ust = pilot_ui_register_menu(MODULE_SO_NAME, &menu_spec);

    char msg[128];
    if (ust != PILOT_STATUS_OK) {
        snprintf(msg, sizeof(msg), "CINE_MENU_REG_FAIL status=%d", (int)ust);
    } else {
        snprintf(msg, sizeof(msg), "CINE_MENU_READY enabled=%d model=%s",
                 g_desired, PILOT_MODEL_ID);
    }
    pm_emit_log(api, msg);
    pthread_mutex_unlock(&g_init_lock);

    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&tid, &attr, cine_worker, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0)
        return PILOT_STATUS_SYSTEM;
    return PILOT_STATUS_OK;
}
