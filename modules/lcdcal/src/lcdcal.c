// SPDX-License-Identifier: GPL-3.0-only
#define _GNU_SOURCE
#include "pilot_ui.h"
#include "pilot_config.h"
#include "panel.h"
#include "vdf.h"
#include "vph.h"
#include <pthread.h>

#ifndef PILOT_MODEL_A6700
#error LCD panel commands require ILCE-6700
#endif
PILOT_DECLARE_MODULE_MODEL();
#ifndef LCDCAL_MODULE_NAME
#define LCDCAL_MODULE_NAME "pilot_lcdcal.so"
#endif

static const PilotApi *pilot;
static Panel panel;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
enum { CAL_APPLY = -3, CAL_ORIGINAL = -4, ROWS = 14 };
static int request, pending_params[PARAMS];
static Session session;
#ifdef LCDCAL_QEMU
/* The headless LCD runs in mode 0. Request a refresh of that same
 * mode so AppFw does not wait for a continuous scanout surface. */
static void refresh_virtual_panel(void)
{
    const PilotCpMemApi *cp = pilot->cp_mem;
    const uint32_t idle_addr = 0x1205a50, pending = 0x2268c10;
    const uint32_t empty[2] = {0}, request_mode[2] = {1, 0};
    uint32_t init, running, mode, signature, ptr, idle;
    if (!PM_CP_HAS(cp, patch) || !cp->read ||
        !word(cp, 0x54cac8, &signature) || signature != 0xaf03b5f0 ||
        !word(cp, 0x2268bf8, &init) || init != 1 ||
        !word(cp, 0x2268c18, &running) || running ||
        !word(cp, 0x2268c2c, &mode) || mode ||
        !word(cp, 0x12059c0, &ptr) || ptr != 0xd06c04 ||
        !word(cp, 0x12059c4, &ptr) || ptr != idle_addr - 0x58 ||
        !word(cp, idle_addr, &idle) || idle > 1) return;
    // Same pending mode input as BACD8E. CP owns all acknowledgements.
    if (cp->patch(pending, empty, request_mode, sizeof empty)) return;
    uint32_t one = 1;
    if (!idle && cp->patch(idle_addr, &idle, &one, 4)) {
        cp->patch(pending, request_mode, empty, sizeof empty);
        return;
    }
    uint8_t cmd[] = {1,32,24,2,12,0,1,0,0,0,0,0};
    uint8_t reply[16] = {0};
    int rc = vdf_exchange(cmd, sizeof cmd, reply);
    pm_sleep_ms(300);
    word(cp, 0x2268c18, &running);
    word(cp, 0x2268c2c, &mode);
    char msg[96];
    snprintf(msg, sizeof msg, "LCD refresh rc=%d reply=%02x%02x status=%u mode=%u active=%u",
             rc, reply[3], reply[2], reply[8], mode, running);
    pm_emit_log(pilot, msg);
}
#endif
static const char *const steps[] = {
    "-7","-6","-5","-4","-3","-2","-1","0","+1","+2","+3","+4","+5","+6","+7"
};
static const char *const keys[] = {"temp","tint","sat","contrast","gamma","red","green","blue"};

static int save(int index, const int *p)
{
    char cfg[192];
    int used = snprintf(cfg, sizeof cfg, "panel=%d\n", index);
    for (int i = 0; i < PARAMS; i++)
        used += snprintf(cfg+used, sizeof cfg-used, "%s=%d\n", keys[i], p[i]);
    return pm_config_write(pilot, "config.txt", cfg, sizeof cfg);
}
static int pending_index, restore_queued;
static const char *const numbers[] = {
    "00","01","02","03","04","05","06","07","08","09","10","11","12","13","14","15"
};

#if defined(LCDCAL_QEMU) && defined(LCDCAL_SWEEP)
#include "../tests/sweep.h"
#endif

static void apply_request(int target)
{
    char text[96];
    if (target == CAL_APPLY || target == CAL_ORIGINAL) {
        const PilotCpMemApi *cp = pilot->cp_mem;
        uint32_t route=~0u, mode=~0u, kind=~0u, dirty=~0u;
        if (PM_CP_HAS(cp, read)) {
            word(cp, ROUTE, &route);
            word(cp, MODE, &mode);
            word(cp, KIND, &kind);
            word(cp, REFRESH, &dirty);
        }
        snprintf(text, sizeof text, "LCD VPH route=%u mode=%u kind=%u dirty=%u", route, mode, kind, dirty);
        pm_emit_log(pilot, text);
        int result = change_calibration(&session, pilot->cp_mem,
                                        target == CAL_APPLY ? pending_params : NULL);
        if (result == 1 && session.layout.matrix) {
            Calibration readback;
#ifdef LCDCAL_QEMU
            if (word(cp, REFRESH, &dirty) && dirty) refresh_virtual_panel();
#endif
            pm_sleep_ms(120);
            int match = transfer(cp, session.layout, &readback, NULL, NULL) &&
                        !memcmp(&readback, &session.applied, sizeof readback);
            if (!word(cp, REFRESH, &dirty)) dirty = ~0u;
            snprintf(text, sizeof text, "LCD readback match=%d dirty=%u m0=%u y24=%u", match, dirty,
                     session.applied.matrix[0], session.applied.curve[0][24]);
            pm_emit_log(pilot, text);
        }
        const char *status = result < 0 ? "LCD rollback failed" :
            !result ? "LCD unavailable or changed" :
            dirty ? "LCD refresh pending" : session.active ? "LCD calibration requested" : "LCD original";
        if (result == 1 && target == CAL_APPLY && save(pending_index, pending_params))
            status = "LCD settings not saved";
        snprintf(text, sizeof text, "%s", status);
        pm_emit_log(pilot, text);
        goto done;
    }
    int rc = panel_change(&panel, target, vdf_exchange);
    snprintf(text, sizeof text, "LCD target=%d read=%d original=%d pending=%d rc=%d",
             target, panel.current, panel.original, panel.pending, rc);
    pm_emit_log(pilot, text);
    if (rc) {
        snprintf(text, sizeof text, "LCD: %s", panel.current < 0 ? "read failed" : "change unconfirmed");
    } else {
        snprintf(text, sizeof text, "LCD %02d", panel.current);
        if (target >= 0 && save(target, pending_params))
            snprintf(text, sizeof text, "LCD %02d (not saved)", panel.current);
    }
done:
    pm_toast_show("lcdcal", 0, 36, 480, 32, text, 2500);
}

static void *apply(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&lock);
    while (request != LCD_COUNT) {
        int target = request;
        pthread_mutex_unlock(&lock);
#if defined(LCDCAL_QEMU) && defined(LCDCAL_SWEEP)
        if (target == CAL_APPLY) sweep_panel();
        else apply_request(target);
#else
        apply_request(target);
#endif
        pthread_mutex_lock(&lock);
        request = restore_queued ? CAL_ORIGINAL : LCD_COUNT;
        restore_queued = 0;
    }
    pthread_mutex_unlock(&lock);
    return NULL;
}

static void action(PilotUiOption *, void *);
static PilotUiOption options[] = {
    [4 ... 11] = {.kind=PILOT_UI_OPT_ENUM, .value=7, .choices=steps, .choice_count=15},
    [12] = {.kind=PILOT_UI_OPT_ACTION, .on_change=action},
    [13] = {.kind=PILOT_UI_OPT_ACTION, .on_change=action},
    [0] = {.kind=PILOT_UI_OPT_ENUM, .choices=numbers, .choice_count=LCD_COUNT},
    {.kind=PILOT_UI_OPT_ACTION, .on_change=action},
    {.kind=PILOT_UI_OPT_ACTION, .on_change=action},
    {.kind=PILOT_UI_OPT_ACTION, .on_change=action},
};
static const PilotUiOptionText en[] = {
    {.label="Panel index", .choices=numbers},
    {.label="Apply panel index", .action_text="Apply"},
    {.label="Current panel index", .action_text="Read"},
    {.label="Original panel index", .action_text="Restore"},
    {.label="Temperature", .choices=steps},
    {.label="Tint", .choices=steps},
    {.label="Saturation", .choices=steps},
    {.label="Contrast", .choices=steps},
    {.label="Gamma", .choices=steps},
    {.label="Red gain", .choices=steps},
    {.label="Green gain", .choices=steps},
    {.label="Blue gain", .choices=steps},
    {.label="Apply calibration", .action_text="Apply"},
    {.label="Original calibration", .action_text="Restore"},
};
static const PilotUiOptionText zh[] = {
    {.label="面板编号", .choices=numbers},
    {.label="应用面板编号", .action_text="应用"},
    {.label="当前屏幕编号", .action_text="读取"},
    {.label="恢复原面板编号", .action_text="恢复"},
    {.label="色温", .choices=steps},
    {.label="色调", .choices=steps},
    {.label="饱和度", .choices=steps},
    {.label="对比度", .choices=steps},
    {.label="伽马", .choices=steps},
    {.label="红色增益", .choices=steps},
    {.label="绿色增益", .choices=steps},
    {.label="蓝色增益", .choices=steps},
    {.label="应用校色", .action_text="应用"},
    {.label="恢复原厂曲线和矩阵", .action_text="恢复"},
};
static const PilotUiLangTexts langs[] = {{"en", en, ROWS}, {"zh", zh, ROWS}};
static const PilotUiMenuSpec menu = {
    .struct_size=sizeof menu, .options=options, .option_count=ROWS,
    .langs=langs, .lang_count=2,
};

static void action(PilotUiOption *opt, void *unused)
{
    (void)unused;
    pthread_mutex_lock(&lock);
    // A restore pressed while Apply is saving must run after that write.
    if (request == CAL_APPLY && opt == &options[13]) {
        restore_queued = 1;
        pthread_mutex_unlock(&lock);
        return;
    }
    if (request != LCD_COUNT) {
        pthread_mutex_unlock(&lock);
        pm_toast_show("lcdcal", 0, 36, 480, 32, "LCD busy", 1200);
        return;
    }
    for (int i = 0; i < PARAMS; i++) pending_params[i] = options[4+i].value - 7;
    pending_index = options[0].value;
    request = opt == &options[12] ? CAL_APPLY : opt == &options[13] ? CAL_ORIGINAL :
              opt == &options[1] ? pending_index :
              opt == &options[2] ? LCD_READ : LCD_RESTORE;
    pthread_t worker;
    int rc = pthread_create(&worker, NULL, apply, NULL);
    if (rc) request = LCD_COUNT;
    else pthread_detach(worker);
    pthread_mutex_unlock(&lock);
    if (rc) pm_emit_log(pilot, "LCD worker unavailable");
}

__attribute__((visibility("default")))
PilotStatus pilot_module_init(const PilotApi *api)
{
    if (!pm_api_compatible(api, sizeof *api)) return PILOT_STATUS_INVALID_ARGUMENT;
    if (pilot) return PILOT_STATUS_OK;
    dl_iterate_phdr(locate_fw, NULL);
    if (!appfw) return PILOT_STATUS_UNSUPPORTED;
    pilot = api;
    request = LCD_COUNT;
    char cfg[192];
    if (pm_config_read(api, "config.txt", cfg, sizeof cfg) == PILOT_STATUS_OK) {
        options[0].value = pm_config_int(cfg, "panel", 0, 0, LCD_COUNT-1);
        for (int i = 0; i < PARAMS; i++)
            options[4+i].value = pm_config_int(cfg, keys[i], 0, -7, 7) + 7;
    }
    // Loading a saved selection never changes the panel at startup.
    PilotStatus rc = pilot_ui_register_menu(LCDCAL_MODULE_NAME, &menu);
    if (rc != PILOT_STATUS_OK) pilot = NULL;
    return rc;
}
