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
#ifndef PILOT_CINE_EI_LOCALIZATION_H
#define PILOT_CINE_EI_LOCALIZATION_H

#include "pilot_ui.h"

typedef struct CineStrings {
    const char *opt_enable;
    const char *toast_on;
    const char *toast_off;
    const char *toast_err;
    const char *toast_warn;
    const char *toast_fallback;
    const char *desc_off;
    const char *desc_on;
    const char *desc_fallback;
    const char *desc_err;
} CineStrings;

/* The banner buffer is 160 bytes, so every string here stays well under that.
 *
 * The "off" text deliberately does NOT promise a battery pull restores stock:
 * once the user has selected Cine EI in the camera menu, the stock
 * set_log_shooting() setter has already written Log mode 2/3 to flash, and no
 * RAM module can undo that.
 *
 * The toast_* strings are ASCII on purpose, in BOTH languages. They go through
 * the MenuUI banner, which renders with Sony's native recording-time font
 * (RID 0x0207A018). That font carries digits and Latin only, so any CJK
 * character there renders as a tofu box. SigmaUI draws its own pre-rasterised
 * YaHei glyphs instead, which is why desc_* can safely stay translated: those
 * are shown in the SigmaUI overlay, not in the banner. */
static const CineStrings k_cine_strings[2] = {
    [PILOT_UI_LANG_EN] = {
        .opt_enable     = "Cine EI / Cine EI Quick",
        .toast_on       = "Cine EI: ON",
        .toast_off      = "Cine EI: OFF",
        .toast_err      = "Cine EI: Failed",
        .toast_warn     = "Set Log Shooting to Off first",
        .toast_fallback = "Cine EI: restored (Log Shooting was on)",
        .desc_off       = "Off. Log Shooting back to Off/Flex ISO",
        .desc_on        = "On. Movie: Log Shooting",
        .desc_fallback  = "Auto: body was left in Cine EI",
        .desc_err       = "Failed, see log",
    },
    [PILOT_UI_LANG_ZH] = {
        .opt_enable     = "Cine EI / Cine EI 快速",
        /* ASCII only: the banner font has no CJK glyphs (see note above). */
        .toast_on       = "Cine EI: ON",
        .toast_off      = "Cine EI: OFF",
        .toast_err      = "Cine EI: Failed",
        .toast_warn     = "Set Log Shooting to Off first",
        .toast_fallback = "Cine EI: restored (Log Shooting was on)",
        .desc_off       = "已关闭。Log 拍摄请切回关闭/灵活 ISO",
        .desc_on        = "已开启。摄像：Log 拍摄",
        .desc_fallback  = "自动：机身停在 Cine EI 未归位",
        .desc_err       = "失败，见日志",
    },
};

static inline const CineStrings *cine_ui_str(void)
{
    int lang = pilot_ui_get_language();
    return &k_cine_strings[(lang == PILOT_UI_LANG_ZH) ? PILOT_UI_LANG_ZH : PILOT_UI_LANG_EN];
}

/* One option only: the unlock switch. Diagnostics live in the log. */
static const PilotUiOptionText k_cine_texts_en[1] = {
    { .label = "Cine EI / Cine EI Quick" },
};

static const PilotUiOptionText k_cine_texts_zh[1] = {
    { .label = "Cine EI / Cine EI 快速" },
};

static const PilotUiLangTexts k_cine_langs[] = {
    { .language = "en", .items = k_cine_texts_en, .item_count = 1u },
    { .language = "zh", .items = k_cine_texts_zh, .item_count = 1u },
};

#endif /* PILOT_CINE_EI_LOCALIZATION_H */
