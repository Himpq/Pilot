#ifndef SIGMA_TARGET_H
#define SIGMA_TARGET_H

#if (defined(PILOT_MODEL_A6700) + defined(PILOT_MODEL_A7C2) + defined(PILOT_MODEL_FX30)) != 1
#error "SigmaUI requires exactly one model. Use modules/sigma_ui/build.sh"
#elif defined(PILOT_MODEL_A6700) && defined(SIGMA_FW_200)
#include "a6700_fw200.h"
#elif defined(PILOT_MODEL_A7C2) && defined(SIGMA_FW_201)
#include "a7c2_fw201.h"
#elif defined(PILOT_MODEL_A7C2)
#error "SigmaUI: unsupported A7C II firmware (expected SIGMA_FW_201)"
#else
#error "SigmaUI: unsupported model or firmware"
#endif

#if SIGMA_TEXT_X_NUM <= 0 || SIGMA_TEXT_X_DEN <= 0
#error "SigmaUI requires a positive TextRM scale"
#endif
#if SIGMA_INPUT_WORDS < 4
#error "SigmaUI input events require at least four words"
#endif

#endif
