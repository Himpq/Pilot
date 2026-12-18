/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#ifndef PILOT_SAMPLE_LOCALIZATION_H
#define PILOT_SAMPLE_LOCALIZATION_H

#include "pilot_ui.h"

typedef struct SampleStrings {
    const char *const *mode_choices;
    const char *desc_fmt;
    const char *toast_fmt;
    const char *action_toast;
} SampleStrings;

static const char *const k_sample_modes_en[3] = {
    "Quiet",
    "Balanced",
    "Verbose",
};

static const char *const k_sample_modes_zh[3] = {
    "静默",
    "标准",
    "详细",
};

static const SampleStrings k_sample_strings[2] = {
    [PILOT_UI_LANG_EN] = {
        .mode_choices = k_sample_modes_en,
        .desc_fmt     = "Model: %s | Enabled: %s | Mode: %s",
        .toast_fmt    = "Sample: %s (%s)",
        .action_toast = "Sample ping logged",
    },
    [PILOT_UI_LANG_ZH] = {
        .mode_choices = k_sample_modes_zh,
        .desc_fmt     = "机型: %s | 启用: %s | 模式: %s",
        .toast_fmt    = "示例: %s (%s)",
        .action_toast = "已记录一次示例触发",
    },
};

static inline const SampleStrings *sample_ui_str(const char *lang_code)
{
    int is_zh = (lang_code && lang_code[0] == 'z' && lang_code[1] == 'h');
    return &k_sample_strings[is_zh ? PILOT_UI_LANG_ZH : PILOT_UI_LANG_EN];
}

static const PilotUiOptionText k_sample_texts_en[3] = {
    { .label = "Enable Sample" },
    { .label = "Log Level", .choices = k_sample_modes_en },
    { .label = "Send Test Toast", .action_text = "Run" },
};

static const PilotUiOptionText k_sample_texts_zh[3] = {
    { .label = "启用示例开关" },
    { .label = "日志级别", .choices = k_sample_modes_zh },
    { .label = "发送测试提示", .action_text = "执行" },
};

static const PilotUiLangTexts k_sample_langs[] = {
    { .language = "en", .items = k_sample_texts_en, .item_count = 3u },
    { .language = "zh", .items = k_sample_texts_zh, .item_count = 3u },
};

#endif /* PILOT_SAMPLE_LOCALIZATION_H */
