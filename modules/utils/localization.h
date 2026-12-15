/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#ifndef PILOT_UTILS_LOCALIZATION_H
#define PILOT_UTILS_LOCALIZATION_H

#include "pilot_ui.h"

typedef struct UtilsStrings {
    const char *opt_sd_speed;
    const char *opt_shutter_off;
    const char *opt_fl23;
    const char *toast_sd_on;
    const char *toast_sd_off;
    const char *toast_sd_err;
    const char *toast_shutter_on;
    const char *toast_shutter_off;
    const char *toast_shutter_err;
    const char *toast_fl23_on;
    const char *toast_fl23_off;
    const char *toast_fl23_err;
} UtilsStrings;

static const UtilsStrings k_utils_strings[2] = {
    [PILOT_UI_LANG_EN] = {
        .opt_sd_speed      = "SD Speed Bypass",
        .opt_shutter_off   = "Shutter Close on Off",
        .opt_fl23          = "FL2/3 Look",
        .toast_sd_on       = "SD Speed Bypass: ON",
        .toast_sd_off      = "SD Speed Bypass: OFF",
        .toast_sd_err      = "SD Speed Bypass: Failed",
        .toast_shutter_on  = "Shutter on Off: ON",
        .toast_shutter_off = "Shutter on Off: OFF",
        .toast_shutter_err = "Shutter on Off: Failed",
        .toast_fl23_on     = "FL2/3 Look: ON",
        .toast_fl23_off    = "FL2/3 Look: OFF",
        .toast_fl23_err    = "FL2/3 Look: Failed",
    },
    [PILOT_UI_LANG_ZH] = {
        .opt_sd_speed      = "绕过 SD 卡速限制",
        .opt_shutter_off   = "关机快门帘与静音联动",
        .opt_fl23          = "FL2/3滤镜",
        .toast_sd_on       = "SD Speed Bypass: ON",
        .toast_sd_off      = "SD Speed Bypass: OFF",
        .toast_sd_err      = "SD Speed Bypass: Failed",
        .toast_shutter_on  = "Shutter on Off: ON",
        .toast_shutter_off = "Shutter on Off: OFF",
        .toast_shutter_err = "Shutter on Off: Failed",
        .toast_fl23_on     = "FL2/3 Look: ON",
        .toast_fl23_off    = "FL2/3 Look: OFF",
        .toast_fl23_err    = "FL2/3 Look: Failed",
    },
};

static inline const UtilsStrings *utils_ui_str(void)
{
    int lang = pilot_ui_get_language();
    return &k_utils_strings[(lang == PILOT_UI_LANG_ZH) ? PILOT_UI_LANG_ZH : PILOT_UI_LANG_EN];
}

static const PilotUiOptionText k_utils_texts_en[4] = {
    { .label = "SD Speed Bypass" },
    { .label = "Shutter Close on Off" },
    { .label = "Custom 5+ST" },
    { .label = "Custom 6+ST" },
};

static const PilotUiOptionText k_utils_texts_zh[4] = {
    { .label = "绕过 SD 卡速限制" },
    { .label = "关机快门帘与静音联动" },
    { .label = "Custom 5+ST 滤镜" },
    { .label = "Custom 6+ST 滤镜" },
};

static const PilotUiLangTexts k_utils_langs[] = {
    { .language = "en", .items = k_utils_texts_en, .item_count = 4u },
    { .language = "zh", .items = k_utils_texts_zh, .item_count = 4u },
};

#endif /* PILOT_UTILS_LOCALIZATION_H */
