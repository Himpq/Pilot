#ifndef SIGMA_I18N_H
#define SIGMA_I18N_H

#include "pilot_ui.h"

static inline int sigma_is_zh(void)
{
    return pilot_ui_get_language() == PILOT_UI_LANG_ZH;
}

static inline const char *sigma_tr(const char *en, const char *zh)
{
    return sigma_is_zh() ? zh : en;
}

#endif /* SIGMA_I18N_H */
