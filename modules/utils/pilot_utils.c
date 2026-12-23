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
 *   2. Dust Curtain & Silent Linkage
 *   3. FL2 / FL3 + SD Card Color Filter (.bin) Hot-Swap
 */

#define _GNU_SOURCE
#include "pilot_utils.h"
#include "util_flex_exposure.h"
#include "pilot_mod_util.h"
#include "pilot_pm_hook.h"
#include "pilot_sdk.h"
#include "pilot_ui_fn.h"
#include "localization.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define MODULE_SO_NAME   "pilot_utils.so"
#define CONFIG_FILE_NAME "config.txt"

PILOT_MODULE_META("utils", "0.2.0", "pm_hub=1,cine_ei=1,log_off=1,flex_exp=1,ftp=1")

struct utils_config {
    int sd_speed;
    int shutter_off;
    int cine_ei;
    int flex_exp;
    int ftp;
    int c5_look;
    int c6_look;
};

static const PilotConfigInt k_utils_config_fields[] = {
    PILOT_CONFIG_INT(struct utils_config, sd_speed,    0, 0, 1),
    PILOT_CONFIG_INT(struct utils_config, shutter_off, 0, 0, 1),
    PILOT_CONFIG_INT(struct utils_config, cine_ei,     0, 0, 1),
    PILOT_CONFIG_INT(struct utils_config, flex_exp,    0, 0, 1),
    { "flex_exposure", offsetof(struct utils_config, flex_exp), 0, 0, 1 },
    PILOT_CONFIG_INT(struct utils_config, ftp,         0, 0, 1),
    PILOT_CONFIG_INT(struct utils_config, c5_look,     0, 0, 15),
    PILOT_CONFIG_INT(struct utils_config, c6_look,     0, 0, 15),
};

static const PilotConfigSchema k_utils_config_schema =
    PILOT_CONFIG_SCHEMA(struct utils_config, k_utils_config_fields, 128);

static const PilotApi *g_api = NULL;
static PilotSdk g_sdk_storage;
static const PilotSdk *g_sdk = NULL;

static pthread_mutex_t g_init_lock    = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_state_lock   = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_state_cond   = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t g_fl23_op_lock = PTHREAD_MUTEX_INITIALIZER;

static int g_started = 0;
static struct utils_config g_desired = { 0 };
static struct utils_config g_applied = { 0 };

static PilotPmHub *g_pm_hub       = NULL;
static int         g_pm_handle    = -1;
static volatile int g_pm_ap_parked = 0;

static void utils_toast(const char *text, uint32_t duration_ms)
{
    PilotStatus rc = pilot_ui_show_text(text, duration_ms);
    if (rc != PILOT_STATUS_OK) {
        char log[96];
        snprintf(log, sizeof(log), "UTILS_TOAST status=%d bytes=%zu", (int)rc, strlen(text));
        pm_emit_log(g_api, log);
    }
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

static void on_cine_ei_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int want = opt->value ? 1 : 0;
    pthread_mutex_lock(&g_state_lock);
    g_desired.cine_ei = want;
    struct utils_config snap = g_desired;
    pthread_cond_signal(&g_state_cond);
    pthread_mutex_unlock(&g_state_lock);
    save_config(&snap);
}

static void on_flex_exp_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int want = opt->value ? 1 : 0;
    pthread_mutex_lock(&g_state_lock);
    g_desired.flex_exp = want;
    struct utils_config snap = g_desired;
    pthread_cond_signal(&g_state_cond);
    pthread_mutex_unlock(&g_state_lock);
    save_config(&snap);
}

static void on_ftp_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int want = opt->value ? 1 : 0;
    pthread_mutex_lock(&g_state_lock);
    g_desired.ftp = want;
    struct utils_config snap = g_desired;
    pthread_cond_signal(&g_state_cond);
    pthread_mutex_unlock(&g_state_lock);
    save_config(&snap);
}

static PilotUiOption g_utils_options[] = {
    {
        .label     = "Bypass SD Speed Check",
        .kind      = PILOT_UI_OPT_BOOL,
        .value     = 0,
        .on_change = on_sd_speed_change,
    },
    {
        .label     = "Dust Curtain",
        .kind      = PILOT_UI_OPT_BOOL,
        .value     = 0,
        .on_change = on_shutter_off_change,
    },
    {
        .label     = "Custom 5 Look (ST)",
        .kind      = PILOT_UI_OPT_ENUM,
        .value     = 0,
        .on_change = on_c5_look_change,
        .fn_id     = 1,
        .fn_setup_rid = FL23_RID_C5_SHORT,
    },
    {
        .label     = "Custom 6 Look (ST)",
        .kind      = PILOT_UI_OPT_ENUM,
        .value     = 0,
        .on_change = on_c6_look_change,
        .fn_id     = 2,
        .fn_setup_rid = FL23_RID_C6_SHORT,
    },
    {
        .label     = "Cine EI",
        .kind      = PILOT_UI_OPT_BOOL,
        .value     = 0,
        .on_change = on_cine_ei_change,
    },
    {
        .label     = "Flexible Exposure",
        .kind      = PILOT_UI_OPT_BOOL,
        .value     = 0,
        .on_change = on_flex_exp_change,
    },
    {
        .label     = "FTP",
        .kind      = PILOT_UI_OPT_BOOL,
        .value     = 0,
        .on_change = on_ftp_change,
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
        } else if (tool == &g_util_cine_ei) {
            utils_toast(ok ? (enable ? ui->toast_ei_on : ui->toast_ei_off)
                           : ui->toast_ei_err,
                        ok ? 2500u : 3500u);
        } else if (tool == &g_util_flex_exposure) {
            utils_toast(ok ? (enable ? ui->toast_exp_on : ui->toast_exp_off)
                           : ui->toast_exp_err,
                        ok ? 2500u : 3500u);
        } else if (tool == &g_util_ftp) {
            utils_toast(ok ? (enable ? ui->toast_ftp_on : ui->toast_ftp_off)
                           : ui->toast_ftp_err,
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
            utils_toast("Custom Looks: Failed", 3500u);
        } else if (c5_idx == 0 && c6_idx == 0) {
            utils_toast("Custom Looks: Off", 2500u);
        } else {
            const char *const *labels = fl23_get_choice_labels();
            char tbuf[96];
            snprintf(tbuf, sizeof(tbuf), "C5: %s / C6: %s",
                     labels[c5_idx], labels[c6_idx]);
            utils_toast(tbuf, 2500u);
        }
    }
    return ok;
}

/* Retry only the pending step. Never send ST twice or restore a stale
 * selection after a suspend/resume during the 20 ms gap. */
static void refresh_look(const char *trigger, const PilotPmHub *hub, uint32_t epoch,
                         int changed5, int changed6)
{
    static const char *const names[] = {
        [FL23_SENT] = "sent", [FL23_BUSY] = "busy", [FL23_INACTIVE] = "inactive",
        [FL23_FW_MISMATCH] = "fw_mismatch", [FL23_NO_MAPPING] = "no_mapping",
    };
    Fl23Color color = {.changed5 = changed5, .changed6 = changed6};
    const char *result = "interrupted";
    unsigned attempts = 0, retries = 0;
    int target = 0;
    while (!pilot_pm_is_interrupted(hub, epoch) && pilot_pm_epoch(hub) == epoch) {
        ++attempts;
        Fl23Request status = fl23_send_color(&color, target);
        if (status == FL23_SENT && !target) {
            target = 1;
            retries = 0;
            pm_sleep_ms(20u);
        } else if (status == FL23_BUSY && ++retries < 6) {
            pm_sleep_ms(40u);
        } else {
            result = names[status];
            break;
        }
    }
    char msg[160];
    snprintf(msg, sizeof(msg),
             "UTILS_fl23 color trigger=%s mode=%u slot=%u ids=%u/%u attempts=%u result=%s",
             trigger, color.mode, color.slot, color.ids[0], color.ids[1], attempts, result);
    pm_emit_log(g_api, msg);
}

static void handle_menu_looks(int want_c5, int want_c6)
{
    pthread_mutex_lock(&g_fl23_op_lock);
    uint32_t epoch = pilot_pm_epoch(g_pm_hub);
    int ok = run_looks_transition(want_c5, want_c6, "menu", 1);
    pthread_mutex_lock(&g_state_lock);
    int changed5 = g_applied.c5_look != want_c5;
    int changed6 = g_applied.c6_look != want_c6;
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
        refresh_look("menu", g_pm_hub, epoch, changed5, changed6);
    pthread_mutex_unlock(&g_fl23_op_lock);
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

static void on_pm_suspend(uint32_t suspend_count, void *user_data)
{
    (void)suspend_count;
    (void)user_data;
    int parked = fl23_on_suspend_park_ap();
    __atomic_store_n(&g_pm_ap_parked, parked, __ATOMIC_RELEASE);
}

static void on_pm_resume(const PilotPmResumeInfo *info, void *user_data)
{
    (void)user_data;
    if (!info)
        return;

    pthread_mutex_lock(&g_fl23_op_lock);

    pthread_mutex_lock(&g_state_lock);
    int cur_c5 = g_desired.c5_look;
    int cur_c6 = g_desired.c6_look;
    pthread_mutex_unlock(&g_state_lock);

    int parked = __atomic_exchange_n(&g_pm_ap_parked, 0, __ATOMIC_ACQ_REL);
    char rmsg[128];
    snprintf(rmsg, sizeof(rmsg),
             "UTILS_PM_RESUME ep=%u ap=%d cp=%d ap_parked=%d c5=%d c6=%d",
             info->epoch, info->ap_ready, info->cp_ready, parked, cur_c5, cur_c6);
    pm_emit_log(g_api, rmsg);

    if ((cur_c5 > 0 || cur_c6 > 0) &&
        !pilot_pm_is_interrupted(info->hub, info->epoch)) {
        char detail[160] = {0};
        int ok = 0;
        if (info->ap_ready) {
            ok = fl23_resume_reapply(g_api, cur_c5, cur_c6,
                                     info->settled_ms >= 200u,
                                     detail, sizeof(detail));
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
        } else if (!pilot_pm_is_interrupted(info->hub, info->epoch)) {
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
            refresh_look("resume", info->hub, info->epoch, cur_c5 > 0, cur_c6 > 0);
    }

    pthread_mutex_unlock(&g_fl23_op_lock);

    pthread_mutex_lock(&g_state_lock);
    pthread_cond_signal(&g_state_cond);
    pthread_mutex_unlock(&g_state_lock);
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

    int refresh_on_boot = 0;
    /* 2. Apply appFw.so runtime patches once engine_manager finishes support initialization. */
    if (boot_cfg.shutter_off || boot_cfg.cine_ei || boot_cfg.flex_exp || boot_cfg.ftp || boot_cfg.c5_look || boot_cfg.c6_look) {
        int ready = pilot_pm_wait_appfw_ready(150u, 100u, g_pm_hub);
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
        if (boot_cfg.cine_ei) {
            int ok = ready ? run_tool_transition(&g_util_cine_ei, 1, "boot", 0) : 0;
            if (!ready)
                pm_emit_log(g_api, "UTILS_cine_ei trigger=boot skip=ENGINE_NOT_READY_TIMEOUT");
            pthread_mutex_lock(&g_state_lock);
            g_applied.cine_ei = ok ? 1 : 0;
            if (!ok) {
                g_desired.cine_ei = 0;
                g_utils_options[4].value = 0;
            }
            pthread_mutex_unlock(&g_state_lock);
        }
        if (boot_cfg.flex_exp) {
            int ok = ready ? run_tool_transition(&g_util_flex_exposure, 1, "boot", 0) : 0;
            if (!ready)
                pm_emit_log(g_api, "UTILS_flex_exposure trigger=boot skip=ENGINE_NOT_READY_TIMEOUT");
            pthread_mutex_lock(&g_state_lock);
            g_applied.flex_exp = ok ? 1 : 0;
            if (!ok) {
                g_desired.flex_exp = 0;
                g_utils_options[5].value = 0;
            }
            pthread_mutex_unlock(&g_state_lock);
        }
        if (boot_cfg.ftp) {
            int ok = ready ? run_tool_transition(&g_util_ftp, 1, "boot", 0) : 0;
            if (!ready)
                pm_emit_log(g_api, "UTILS_ftp trigger=boot skip=ENGINE_NOT_READY_TIMEOUT");
            pthread_mutex_lock(&g_state_lock);
            g_applied.ftp = ok ? 1 : 0;
            if (!ok) {
                g_desired.ftp = 0;
                g_utils_options[6].value = 0;
            }
            pthread_mutex_unlock(&g_state_lock);
        }
        if (boot_cfg.c5_look || boot_cfg.c6_look) {
            pthread_mutex_lock(&g_fl23_op_lock);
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
            refresh_on_boot = ok;
            pthread_mutex_unlock(&g_fl23_op_lock);
        }
    }

    /* 2b. Acquire SDK PM Hub & register WBI suspend/resume callbacks (pure RAM). */
    for (uint32_t t = 0; t < 50u && !pm_find_so_base("appFw.so"); ++t)
        pm_sleep_ms(100u);
    {
        PilotPmStats st;
        memset(&st, 0, sizeof(st));
        g_pm_hub = pilot_pm_hub_acquire(g_api);
        if (g_pm_hub && g_pm_hub->register_listener) {
            const PilotPmListenerSpec lspec = {
                .name       = "pilot_utils_fl23",
                .priority   = PILOT_PM_PRIO_DEFAULT,
                .on_suspend = on_pm_suspend,
                .on_resume  = on_pm_resume,
                .user_data  = NULL,
            };
            g_pm_handle = g_pm_hub->register_listener(g_pm_hub, &lspec);
            if (g_pm_hub->get_stats)
                g_pm_hub->get_stats(g_pm_hub, &st);
        }
        char hmsg[96];
        snprintf(hmsg, sizeof(hmsg), "UTILS_PM_HUB reg=%d sus=%d res=%d",
                 (g_pm_handle >= 0) ? 1 : 0, st.suspend_hooked, st.resume_hooked);
        pm_emit_log(g_api, hmsg);
    }

    if (refresh_on_boot) {
        pthread_mutex_lock(&g_fl23_op_lock);
        refresh_look("boot", g_pm_hub, pilot_pm_epoch(g_pm_hub),
                     boot_cfg.c5_look > 0, boot_cfg.c6_look > 0);
        pthread_mutex_unlock(&g_fl23_op_lock);
    }

    if (g_applied.cine_ei)
        (void)util_cine_ei_post_boot_refresh(g_api);

    /* 3. Interactive menu event loop (resume runs on SDK PM Hub worker). */
    for (;;) {
        pthread_mutex_lock(&g_state_lock);
        while (pilot_pm_is_suspending(g_pm_hub) ||
               (g_desired.sd_speed == g_applied.sd_speed &&
                g_desired.shutter_off == g_applied.shutter_off &&
                g_desired.cine_ei == g_applied.cine_ei &&
                g_desired.flex_exp == g_applied.flex_exp &&
                g_desired.ftp == g_applied.ftp &&
                g_desired.c5_look == g_applied.c5_look &&
                g_desired.c6_look == g_applied.c6_look)) {
            pthread_cond_wait(&g_state_cond, &g_state_lock);
        }
        int do_sd  = (g_desired.sd_speed != g_applied.sd_speed);
        int want_sd = g_desired.sd_speed;
        int do_sh  = (g_desired.shutter_off != g_applied.shutter_off);
        int want_sh = g_desired.shutter_off;
        int do_ei  = (g_desired.cine_ei != g_applied.cine_ei);
        int want_ei = g_desired.cine_ei;
        int do_ex  = (g_desired.flex_exp != g_applied.flex_exp);
        int want_ex = g_desired.flex_exp;
        int do_ftp = (g_desired.ftp != g_applied.ftp);
        int want_ftp = g_desired.ftp;
        int do_fl  = (g_desired.c5_look != g_applied.c5_look ||
                      g_desired.c6_look != g_applied.c6_look);
        int want_c5 = g_desired.c5_look;
        int want_c6 = g_desired.c6_look;
        pthread_mutex_unlock(&g_state_lock);

        if (do_sd)
            handle_menu_toggle(&g_util_sd_speed, want_sd, &g_desired.sd_speed, &g_applied.sd_speed, &g_utils_options[0]);
        if (do_sh)
            handle_menu_toggle(&g_util_shutter_off, want_sh, &g_desired.shutter_off, &g_applied.shutter_off, &g_utils_options[1]);
        if (do_ei)
            handle_menu_toggle(&g_util_cine_ei, want_ei, &g_desired.cine_ei, &g_applied.cine_ei, &g_utils_options[4]);
        if (do_ex)
            handle_menu_toggle(&g_util_flex_exposure, want_ex, &g_desired.flex_exp, &g_applied.flex_exp, &g_utils_options[5]);
        if (do_ftp)
            handle_menu_toggle(&g_util_ftp, want_ftp, &g_desired.ftp, &g_applied.ftp, &g_utils_options[6]);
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
    /* Migrate private flex_exp / public flex_exposure without changing either key. */
    char flex_cfg[PILOT_CONFIG_TEXT_CAPACITY];
    if (pm_config_read(g_api, CONFIG_FILE_NAME, flex_cfg, sizeof(flex_cfg)) == PILOT_STATUS_OK)
        g_desired.flex_exp = pm_config_int(flex_cfg, "flex_exposure",
                                     pm_config_int(flex_cfg, "flex_exp", 0, 0, 1), 0, 1);

    if (g_desired.c5_look < 0 || (size_t)g_desired.c5_look >= choice_cnt)
        g_desired.c5_look = 0;
    if (g_desired.c6_look < 0 || (size_t)g_desired.c6_look >= choice_cnt)
        g_desired.c6_look = 0;

    g_utils_options[0].value = g_desired.sd_speed;
    g_utils_options[1].value = g_desired.shutter_off;
    g_utils_options[2].value = g_desired.c5_look;
    g_utils_options[3].value = g_desired.c6_look;
    g_utils_options[4].value = g_desired.cine_ei;
    g_utils_options[5].value = g_desired.flex_exp;
    g_utils_options[6].value = g_desired.ftp;
    save_config(&g_desired);

    /* v1 treats the Fn union as an action_text pointer. Keep legacy
     * registries from interpreting the two packed Fn identifiers as text. */
    if (!dlsym(RTLD_DEFAULT, PILOT_UI_REGISTER_MENU_V2_SYMBOL)) {
        g_utils_options[2].action_text = NULL;
        g_utils_options[3].action_text = NULL;
    }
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
        snprintf(msg, sizeof(msg), "UTILS_MENU_READY sd=%d sht=%d ei=%d ex=%d ftp=%d c5=%d c6=%d n=%zu",
                 g_desired.sd_speed, g_desired.shutter_off, g_desired.cine_ei,
                 g_desired.flex_exp, g_desired.ftp,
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
