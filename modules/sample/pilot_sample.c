/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
/* Pilot Sample Module — Minimal Reference Template
 *
 * Demonstrates:
 *   1. ABI check (`pm_api_compatible`) + module metadata (`PILOT_MODULE_META`)
 *   2. Per-model isolation export (`PILOT_MODULE_MODEL_FN` via `pilot_model.h`)
 *   3. Schema-validated config persistence (`sdk->config->load` / `save`)
 *   4. Bilingual MenuUI registration (`pilot_ui_register_menu`) + description/toast
 *   5. Non-blocking background worker (`pthread`) + optional CP capability probe
 */

#define _GNU_SOURCE
#include "pilot_compat.h"
#include "pilot_mod_util.h"
#include "pilot_sdk.h"
#include "pilot_ui.h"
#include "localization.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define MODULE_SO_NAME   "pilot_sample.so"
#define CONFIG_FILE_NAME "config.txt"

PILOT_MODULE_META("sample", "0.1.0", "sdk=1")

struct sample_config {
    int enabled;
    int mode;
};

static const PilotConfigInt k_sample_config_fields[] = {
    PILOT_CONFIG_INT(struct sample_config, enabled, 1, 0, 1),
    PILOT_CONFIG_INT(struct sample_config, mode,    1, 0, 2),
};

static const PilotConfigSchema k_sample_config_schema =
    PILOT_CONFIG_SCHEMA(struct sample_config, k_sample_config_fields, 128);

static const PilotApi *g_api = NULL;
static PilotSdk g_sdk_storage;
static const PilotSdk *g_sdk = NULL;

static pthread_mutex_t g_init_lock  = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_state_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_started = 0;
static struct sample_config g_cfg = { 1, 1 };

static void update_module_desc(const char *lang_code)
{
    const char *code = lang_code ? lang_code : pilot_ui_get_language_code();
    const SampleStrings *ui = sample_ui_str(code);

    pthread_mutex_lock(&g_state_lock);
    struct sample_config snap = g_cfg;
    pthread_mutex_unlock(&g_state_lock);

    int mode_idx = (snap.mode >= 0 && snap.mode < 3) ? snap.mode : 1;
    char desc[128];
    snprintf(desc, sizeof(desc), ui->desc_fmt,
             PILOT_MODEL_ID,
             snap.enabled ? "ON" : "OFF",
             ui->mode_choices[mode_idx]);
    (void)pilot_ui_set_module_desc(MODULE_SO_NAME, desc);
}

static void save_config(const struct sample_config *cfg)
{
    if (!g_sdk || !g_sdk->config)
        return;
    (void)g_sdk->config->save(g_sdk->config, CONFIG_FILE_NAME, cfg, &k_sample_config_schema);
}

static void show_sample_toast(const struct sample_config *cfg)
{
    const SampleStrings *ui = sample_ui_str(pilot_ui_get_language_code());
    int mode_idx = (cfg->mode >= 0 && cfg->mode < 3) ? cfg->mode : 1;
    char toast[96];
    snprintf(toast, sizeof(toast), ui->toast_fmt,
             cfg->enabled ? "ON" : "OFF",
             ui->mode_choices[mode_idx]);
    pm_toast_show("sample_toast", 16, 424, 608, 36, toast, 2000u);
}

static void on_enabled_change(PilotUiOption *opt, void *user)
{
    (void)user;
    pthread_mutex_lock(&g_state_lock);
    g_cfg.enabled = opt->value ? 1 : 0;
    struct sample_config snap = g_cfg;
    pthread_mutex_unlock(&g_state_lock);

    save_config(&snap);
    update_module_desc(NULL);
    show_sample_toast(&snap);
    if (g_api && snap.mode >= 1) {
        char msg[64];
        snprintf(msg, sizeof(msg), "SAMPLE_SET enabled=%d", snap.enabled);
        pm_emit_log(g_api, msg);
    }
}

static void on_mode_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int mode = (opt->value >= 0 && opt->value < 3) ? opt->value : 1;
    pthread_mutex_lock(&g_state_lock);
    g_cfg.mode = mode;
    struct sample_config snap = g_cfg;
    pthread_mutex_unlock(&g_state_lock);

    save_config(&snap);
    update_module_desc(NULL);
    show_sample_toast(&snap);
    if (g_api && snap.mode >= 1) {
        char msg[64];
        snprintf(msg, sizeof(msg), "SAMPLE_SET mode=%d", snap.mode);
        pm_emit_log(g_api, msg);
    }
}

static void on_test_action(PilotUiOption *opt, void *user)
{
    (void)opt;
    (void)user;
    const SampleStrings *ui = sample_ui_str(pilot_ui_get_language_code());
    pm_toast_show("sample_toast", 16, 424, 608, 36, ui->action_toast, 2000u);
    pm_emit_log(g_api, "SAMPLE_ACTION triggered");
}

static void on_lang_change(const char *lang_code, int lang_id, void *user)
{
    (void)lang_id;
    (void)user;
    update_module_desc(lang_code);
}

static PilotUiOption g_sample_options[] = {
    {
        .label     = "Enable Sample",
        .kind      = PILOT_UI_OPT_BOOL,
        .value     = 1,
        .on_change = on_enabled_change,
    },
    {
        .label        = "Log Level",
        .kind         = PILOT_UI_OPT_ENUM,
        .value        = 1,
        .choices      = k_sample_modes_en,
        .choice_count = 3u,
        .on_change    = on_mode_change,
    },
    {
        .label       = "Send Test Toast",
        .kind        = PILOT_UI_OPT_ACTION,
        .action_text = "Run",
        .on_change   = on_test_action,
    },
};

static void *sample_worker(void *arg)
{
    (void)arg;
    /* Defer heavier work (AP/CP probes, wait loops, MenuUI desc sync) off init. */
    pm_sleep_ms(500u);
    update_module_desc(NULL);

    /* Example: check whether CP UIPC v4 is installed before attempting CP ops. */
    if (g_api && PM_CP_HAS(g_api->cp_mem, probe_uipc)) {
        PilotCpUipcProbeResult probe = g_api->cp_mem->probe_uipc();
        char msg[80];
        snprintf(msg, sizeof(msg), "SAMPLE_CP_PROBE uipc=%d", (int)probe);
        pm_emit_log(g_api, msg);
    }

    /* Optional SDK integration points for real modules:
     * - AP runtime hook: pilot_ap_hub_acquire() + pilot_ap_pool_alloc(...)
     * - Sleep/wake lifecycle: pilot_pm_hub_acquire(g_api)
     * - CP caves & DMA alloc: pilot_sdk_bind_cp(&storage, api, &kPilotCpTarget_<id>)
     */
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

    (void)g_sdk->config->load(g_sdk->config, CONFIG_FILE_NAME, &g_cfg, &k_sample_config_schema);
    g_sample_options[0].value = g_cfg.enabled;
    g_sample_options[1].value = g_cfg.mode;
    save_config(&g_cfg);

    const PilotUiMenuSpec menu_spec = {
        .struct_size    = sizeof(PilotUiMenuSpec),
        .options        = g_sample_options,
        .option_count   = sizeof(g_sample_options) / sizeof(g_sample_options[0]),
        .langs          = k_sample_langs,
        .lang_count     = sizeof(k_sample_langs) / sizeof(k_sample_langs[0]),
        .on_lang_change = on_lang_change,
        .lang_user      = NULL,
    };
    PilotStatus ust = pilot_ui_register_menu(MODULE_SO_NAME, &menu_spec);

    char msg[128];
    snprintf(msg, sizeof(msg),
             "SAMPLE_INIT model=%s enabled=%d mode=%d menu_status=%d",
             PILOT_MODEL_ID, g_cfg.enabled, g_cfg.mode, (int)ust);
    pm_emit_log(api, msg);
    pthread_mutex_unlock(&g_init_lock);

    pthread_t tid;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&tid, &attr, sample_worker, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0)
        return PILOT_STATUS_SYSTEM;
    return PILOT_STATUS_OK;
}
