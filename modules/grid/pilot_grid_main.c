/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Composition guides for the ILCE-6700 (firmware 2.00).
 *
 * Module entry point, MenuUI registration and config persistence. The guide
 * geometry and rasteriser live in pilot_grid_geom.c (host-tested), the
 * pilot_canvas plumbing in pilot_grid.c.
 *
 * Nothing here patches the body. The module's only effect is the pixels it
 * hands to pilot_canvas, so it is inert when pilot_canvas.so is absent and a
 * battery pull leaves no residue.
 */
#define _GNU_SOURCE
#include "pilot_grid.h"
#include "pilot_compat.h"
#include "pilot_mod_util.h"
#include "pilot_sdk.h"
#include "pilot_target_select.h"
#include "pilot_ui.h"
#include "localization.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define MODULE_SO_NAME   "pilot_grid.so"
#define CONFIG_FILE_NAME "config.txt"

PILOT_MODULE_META("grid", "0.1.0", "")

struct grid_config {
    int mode;
    int alpha;
};

static const PilotConfigInt k_grid_config_fields[] = {
    /* Both fields are clamped on load by the schema bounds, so a hand-edited
     * config cannot make the module index outside its choice arrays. */
    PILOT_CONFIG_INT(struct grid_config, mode,  0, 0, (int)GRID_MODE_COUNT - 1),
    PILOT_CONFIG_INT(struct grid_config, alpha, 2, 0, GRID_ALPHA_COUNT - 1),
};

static const PilotConfigSchema k_grid_config_schema =
    PILOT_CONFIG_SCHEMA(struct grid_config, k_grid_config_fields, 64);

static const PilotApi *g_api = NULL;
static PilotSdk g_sdk_storage;
static const PilotSdk *g_sdk = NULL;

static pthread_mutex_t g_init_lock  = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_state_lock = PTHREAD_MUTEX_INITIALIZER;

static int g_started = 0;
static int g_mode  = 0;
static int g_alpha = 2;
static int g_drawn = 0;

/* The last mode actually handed to the overlay. Redrawing the same frame on
 * every menu callback would push identical pixels through the compositor for
 * no reason, so a no-op change is skipped. */
static int g_last_drawn_mode = -1;
static int g_last_drawn_alpha = -1;

static void save_config(int mode, int alpha)
{
    if (!g_sdk || !g_sdk->config)
        return;
    struct grid_config cfg = { .mode = mode, .alpha = alpha };
    (void)g_sdk->config->save(g_sdk->config, CONFIG_FILE_NAME, &cfg, &k_grid_config_schema);
}

/* Show a short status line on the camera screen.
 *
 * pm_toast_show() only reaches the canvas text slots, which need an attached
 * Live View panel; with no panel on screen the text is accepted but never
 * drawn. The MenuUI banner (pilot_ui_text_show_v1) is independent of the
 * canvas, so it is used as the primary channel here. */
static void grid_toast(const char *text, uint32_t duration_ms)
{
    typedef PilotStatus (*grid_banner_fn)(const char *, uint32_t);
    static grid_banner_fn s_banner;
    static int s_banner_resolved;

    if (!s_banner_resolved) {
        s_banner = (grid_banner_fn)dlsym(RTLD_DEFAULT, "pilot_ui_text_show_v1");
        s_banner_resolved = 1;
    }
    if (s_banner && s_banner(text, duration_ms) == PILOT_STATUS_OK)
        return;
    pm_toast_show("grid_toast", 16, 424, 608, 36, text, duration_ms);
}

static void update_module_desc(void)
{
    const GridStrings *ui = grid_ui_str();
    const char *text;

    if (grid_probe() != GRID_STATE_READY)
        text = ui->desc_unavailable;
    else if (g_mode == GRID_MODE_OFF)
        text = ui->desc_off;
    else
        text = ui->desc_on;
    (void)pilot_ui_set_module_desc(MODULE_SO_NAME, text);
}

/* Push the current selection to the overlay.
 *
 * Split out so boot, resume and both menu callbacks share one path, and so
 * the "nothing changed" check lives in exactly one place. */
static void apply_current(const char *trigger)
{
    pthread_mutex_lock(&g_state_lock);
    int mode  = g_mode;
    int alpha = g_alpha;
    int same = (mode == g_last_drawn_mode && alpha == g_last_drawn_alpha);
    pthread_mutex_unlock(&g_state_lock);

    if (same && g_drawn) {
        return;
    }

    int ok;
    if (mode == GRID_MODE_OFF) {
        /* Release the layer rather than drawing an empty frame, so an Off
         * guide stops costing the compositor and frees the layer for SigmaUI. */
        ok = grid_render_off();
    } else {
        ok = grid_render((GridMode)mode, alpha);
    }

    char msg[160];
    snprintf(msg, sizeof(msg),
             "GRID_APPLY trigger=%s mode=%s alpha=%d ok=%d layer=%d",
             trigger, grid_mode_name((GridMode)mode), alpha, ok,
             grid_is_ready());
    pm_emit_log(g_api, msg);

    if (ok) {
        pthread_mutex_lock(&g_state_lock);
        g_last_drawn_mode  = mode;
        g_last_drawn_alpha = alpha;
        g_drawn = 1;
        pthread_mutex_unlock(&g_state_lock);
    } else if (mode != GRID_MODE_OFF) {
        /* The layer API may simply not be there yet (pilot_canvas loads after
         * us, or SigmaUI is holding both layers). Say so once instead of
         * leaving the user wondering why the menu changed and the screen did
         * not; the next menu change retries. */
        const GridStrings *ui = grid_ui_str();
        grid_toast(ui->toast_unavailable, 3500u);
    }
    update_module_desc();
}

static void on_mode_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int want = (int)opt->value;
    if (want < 0 || want >= (int)GRID_MODE_COUNT)
        want = GRID_MODE_OFF;

    pthread_mutex_lock(&g_state_lock);
    g_mode = want;
    pthread_mutex_unlock(&g_state_lock);

    save_config(g_mode, g_alpha);
    apply_current("menu");
}

static void on_alpha_change(PilotUiOption *opt, void *user)
{
    (void)user;
    int want = (int)opt->value;
    if (want < 0 || want >= GRID_ALPHA_COUNT)
        want = GRID_ALPHA_COUNT - 1;

    pthread_mutex_lock(&g_state_lock);
    g_alpha = want;
    pthread_mutex_unlock(&g_state_lock);

    save_config(g_mode, g_alpha);
    apply_current("menu");
}

static PilotUiOption g_grid_options[] = {
    {
        .label        = "Composition Guide",
        .kind         = PILOT_UI_OPT_ENUM,
        .value        = 0,
        .choices      = k_grid_mode_choices_en,
        .choice_count = GRID_MODE_COUNT,
        .on_change    = on_mode_change,
    },
    {
        .label        = "Guide Opacity",
        .kind         = PILOT_UI_OPT_ENUM,
        .value        = 2,
        .choices      = k_grid_alpha_choices_en,
        .choice_count = GRID_ALPHA_COUNT,
        .on_change    = on_alpha_change,
    },
};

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

    /* Ships with the guide off: an absent config file leaves the live view
     * untouched, and no layer is claimed until the user picks a guide. */
    struct grid_config cfg = { .mode = 0, .alpha = 2 };
    (void)g_sdk->config->load(g_sdk->config, CONFIG_FILE_NAME, &cfg, &k_grid_config_schema);
    g_mode  = grid_mode_from_int(cfg.mode);
    g_alpha = (cfg.alpha >= 0 && cfg.alpha < GRID_ALPHA_COUNT) ? cfg.alpha : 2;
    g_grid_options[0].value = g_mode;
    g_grid_options[1].value = g_alpha;
    save_config(g_mode, g_alpha);

    const PilotUiMenuSpec menu_spec = {
        .struct_size  = sizeof(PilotUiMenuSpec),
        .options      = g_grid_options,
        .option_count = sizeof(g_grid_options) / sizeof(g_grid_options[0]),
        .langs        = k_grid_langs,
        .lang_count   = sizeof(k_grid_langs) / sizeof(k_grid_langs[0]),
    };
    PilotStatus ust = pilot_ui_register_menu(MODULE_SO_NAME, &menu_spec);

    char msg[128];
    if (ust != PILOT_STATUS_OK) {
        snprintf(msg, sizeof(msg), "GRID_MENU_REG_FAIL status=%d", (int)ust);
    } else {
        snprintf(msg, sizeof(msg), "GRID_MENU_READY mode=%s alpha=%d provider=%d model=%s",
                 grid_mode_name((GridMode)g_mode), g_alpha,
                 (int)grid_probe(), PILOT_MODEL_ID);
    }
    pm_emit_log(api, msg);
    pthread_mutex_unlock(&g_init_lock);

    /* Draw the persisted guide once, if any. No worker thread: unlike the RAM
     * patches there is nothing to wait for and nothing to re-apply, so a
     * synchronous call keeps the module free of thread lifetime concerns. */
    apply_current("boot");
    return PILOT_STATUS_OK;
}
