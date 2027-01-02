/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 */
#ifndef PILOT_WIFI5G_LOCALIZATION_H
#define PILOT_WIFI5G_LOCALIZATION_H

#include "pilot_ui.h"

typedef struct Wifi5gStrings {
    const char *opt_enable;
    const char *toast_on;
    const char *toast_off;
    const char *toast_err;
    const char *toast_unavailable;
    const char *toast_transient;
    const char *toast_rehint;
    const char *desc_off;
    const char *desc_on;
    const char *desc_unavailable;
    const char *desc_transient;
    const char *desc_err;
} Wifi5gStrings;

/* The banner buffer is 160 bytes, so every string here stays well under that.
 *
 * The toast_* strings are ASCII on purpose, in BOTH languages. They go through
 * the MenuUI banner, which renders with Sony's native recording-time font
 * (RID 0x0207A018). That font carries digits and Latin only, so any CJK
 * character there renders as a tofu box. SigmaUI draws its own pre-rasterised
 * YaHei glyphs instead, which is why desc_* can safely stay translated: those
 * are shown in the SigmaUI overlay, not in the banner. */
static const Wifi5gStrings k_wifi5g_strings[2] = {
    [PILOT_UI_LANG_EN] = {
        .opt_enable       = "5 GHz Wi-Fi",
        .toast_on         = "5GHz Wi-Fi: ON",
        .toast_off        = "5GHz Wi-Fi: OFF",
        .toast_err        = "5GHz Wi-Fi: Failed",
        .toast_unavailable= "5GHz Wi-Fi: unsupported body",
        .toast_transient  = "5GHz Wi-Fi: turn Wi-Fi ON first",
        .toast_rehint     = "Toggle Wi-Fi Connect OFF then ON",
        .desc_off         = "Off. Stock 2.4 GHz region",
        .desc_on          = "On. Then toggle Wi-Fi Connect OFF/ON",
        .desc_unavailable = "Unavailable on this body",
        .desc_transient   = "On. Waiting for Wi-Fi to be switched on",
        .desc_err         = "Failed, see log",
    },
    [PILOT_UI_LANG_ZH] = {
        .opt_enable       = "5 GHz Wi-Fi",
        /* ASCII only: the banner font has no CJK glyphs (see note above). */
        .toast_on         = "5GHz Wi-Fi: ON",
        .toast_off        = "5GHz Wi-Fi: OFF",
        .toast_err        = "5GHz Wi-Fi: Failed",
        .toast_unavailable= "5GHz Wi-Fi: unsupported body",
        .toast_transient  = "5GHz Wi-Fi: turn Wi-Fi ON first",
        .toast_rehint     = "Toggle Wi-Fi Connect OFF then ON",
        .desc_off         = "已关闭。原厂 2.4 GHz 区域",
        .desc_on          = "已开启。随后把 Wi-Fi 连接 关→开 一次",
        .desc_unavailable = "本机身不可用",
        .desc_transient   = "已开启。等 Wi-Fi 打开后自动生效",
        .desc_err         = "失败，见日志",
    },
};

static inline const Wifi5gStrings *wifi5g_ui_str(void)
{
    int lang = pilot_ui_get_language();
    return &k_wifi5g_strings[(lang == PILOT_UI_LANG_ZH) ? PILOT_UI_LANG_ZH : PILOT_UI_LANG_EN];
}

/* One option only: the unlock switch. Diagnostics live in the log. */
static const PilotUiOptionText k_wifi5g_texts_en[1] = {
    { .label = "5 GHz Wi-Fi" },
};

static const PilotUiOptionText k_wifi5g_texts_zh[1] = {
    { .label = "5 GHz Wi-Fi" },
};

static const PilotUiLangTexts k_wifi5g_langs[] = {
    { .language = "en", .items = k_wifi5g_texts_en, .item_count = 1u },
    { .language = "zh", .items = k_wifi5g_texts_zh, .item_count = 1u },
};

#endif /* PILOT_WIFI5G_LOCALIZATION_H */
