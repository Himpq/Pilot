/* SPDX-License-Identifier: MIT */
#ifndef PILOT_UI_FN_H
#define PILOT_UI_FN_H

#include "pilot_ui.h"

/* fn_id is stable within the module filename, including all submenus.
 * Never reuse a retired ID for another option. */
enum { PILOT_FN_FORMAT_DEFAULT, PILOT_FN_FORMAT_LANGUAGE, PILOT_FN_FORMAT_MONITOR };
enum { PILOT_FN_PHOTO_ONLY = 1, PILOT_FN_VIDEO_ONLY = 2, PILOT_FN_BOTH = 3 };
#endif
