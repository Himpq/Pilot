/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: MIT
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
/* Present registered options in the active language without modifying them. */
#include "../pilot_canvas/localization.h"

typedef struct {
    const char *label;
    const char *const *choices;
    const char *action_text;
} PilotOptionText;

typedef struct {
    const char *opt_mode, *opt_src, *opt_lcd, *opt_evf, *opt_hdmi;
    const char *mode_names[8];
    const char *src_names[2];
} DesqueezeOptionText;

static int option_text_matches(const char *text, const char *en, const char *zh)
{
    return text && (strcmp(text, en) == 0 || strcmp(text, zh) == 0);
}

static const char *const *option_localized_choices(const PilotUiOption *opt,
                                                    const char *const *en,
                                                    const char *const *zh,
                                                    size_t count,
                                                    PilotMenuLang lang)
{
    if (opt->kind != PILOT_UI_OPT_ENUM || !opt->choices || opt->choice_count != count)
        return NULL;
    for (size_t i = 0; i < count; ++i) {
        if (!option_text_matches(opt->choices[i], en[i], zh[i]))
            return opt->choices;
    }
    return lang == PILOT_LANG_ZH ? zh : en;
}

static PilotOptionText pilot_legacy_option_text(const char *module, const PilotUiOption *opt)
{
    const PilotMenuLang lang = g_menu_lang;
    PilotOptionText text = {opt->label, NULL, opt->action_text};
    if (opt->kind == PILOT_UI_OPT_ENUM)
        text.choices = opt->choices;

#define LABEL(field) \
    if (option_text_matches(opt->label, en->field, zh->field)) \
        return (PilotOptionText){current->field, text.choices, text.action_text}
#define ENUM(field, names) \
    if (option_text_matches(opt->label, en->field, zh->field)) { \
        const char *const *localized = option_localized_choices( \
            opt, en->names, zh->names, sizeof(en->names) / sizeof(en->names[0]), lang); \
        return (PilotOptionText){current->field, localized ? localized : text.choices, text.action_text}; \
    }

    if (strcmp(module, "pilot_canvas.so") == 0) {
        const PilotCanvasStrings *en = &k_canvas_strings[PILOT_LANG_EN];
        const PilotCanvasStrings *zh = &k_canvas_strings[PILOT_LANG_ZH];
        const PilotCanvasStrings *current = &k_canvas_strings[lang];
        if (opt->kind == PILOT_UI_OPT_SUBMENU) {
            LABEL(menu_scope);
            LABEL(menu_fc);
            LABEL(menu_focal);
            LABEL(menu_status);
            LABEL(menu_global);
        }
        ENUM(menu_focus_distance, onoff_choices);
        ENUM(opt_scope_mode, mode_choices);
        ENUM(opt_size, size_choices);
        LABEL(opt_gamma);
        ENUM(opt_wb_calib, wb_choices);
        ENUM(opt_lock_pos, lock_choices);
        ENUM(opt_fc_mode, fc_choices);
        ENUM(opt_focal_mode, focal_choices);
        if (opt->kind == PILOT_UI_OPT_ENUM && opt->fn_format == PILOT_FN_FORMAT_MONITOR &&
            opt->choice_count == 2)
            return (PilotOptionText){lang == PILOT_LANG_ZH ? "监视器" : "Monitor",
                                     current->onoff_choices, NULL};
        ENUM(opt_status_show, onoff_choices);
        ENUM(opt_disp_mode, disp_choices);
    } else if (strcmp(module, "pilot_desqueeze.so") == 0) {
        static const DesqueezeOptionText strings[PILOT_LANG_COUNT] = {
            [PILOT_LANG_EN] = {
                "De-Squeeze", "Aspect Base", "Monitor (LCD)", "Viewfinder (EVF)",
                "External (HDMI)",
                { "Off", "1.33x", "1.3x", "1.5x", "1.6x", "1.8x", "2.0x (Crop)", "2.0x (Full)" },
                { "16:9 (Normal)", "3:2 (OpenGate)" },
            },
            [PILOT_LANG_ZH] = {
                "反挤压倍率", "画幅基准", "屏幕 (LCD)", "取景器 (EVF)", "外接 (HDMI)",
                { "关闭", "1.33x", "1.3x", "1.5x", "1.6x", "1.8x", "2.0x (裁幅)", "2.0x (全宽)" },
                { "16:9 (常规)", "3:2 (OpenGate)" },
            },
        };
        const DesqueezeOptionText *en = &strings[PILOT_LANG_EN];
        const DesqueezeOptionText *zh = &strings[PILOT_LANG_ZH];
        const DesqueezeOptionText *current = &strings[lang];
        ENUM(opt_mode, mode_names);
        ENUM(opt_src, src_names);
        LABEL(opt_lcd);
        LABEL(opt_evf);
        LABEL(opt_hdmi);
    }
#undef ENUM
#undef LABEL
    return text;
}
