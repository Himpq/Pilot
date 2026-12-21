#ifndef PILOT_AI_WB_BACKEND_H
#define PILOT_AI_WB_BACKEND_H

#include "pilot_compat.h"
#include <stddef.h>
#include <stdint.h>

/*
 * Public backend contract for the experimental Pilot AI WB module.
 * All model/device details, buffer layouts, algorithms, and firmware
 * addresses live in the private backend (AI_WB_PRIVATE_DIR).
 */

#define AI_WB_MODE_FAST     0
#define AI_WB_MODE_BALANCED 1
#define AI_WB_MODE_MULTISTAGE 2

typedef struct {
    uint32_t state_tag;
    uint32_t code_tag;
    uint32_t cmd_load_pkg;
    uint32_t cmd_run_npu;
    uint32_t net_id;
    const char *archive_name;

    uint32_t state_bytes;
    uint32_t state_hdr_bytes;
    uint32_t path_offset;
    uint32_t path_max_bytes;
    uint32_t mbox_offset;
    uint32_t job_offset;
    uint32_t job_bytes;
    uint32_t in_offset;
    uint32_t in_bytes;
    uint32_t out_offset;
    uint32_t out_bytes;
    uint32_t tap_offset;
    uint32_t tap_ai_off;
    uint32_t tap_alpha_off;

    uint32_t registry_va;
    uint32_t min_reg_count;

    uint32_t hook_site_va;
    uint32_t hook_aux_site_va;
    uint8_t  hook_orig[4];
    uint8_t  hook_aux_orig[4];
    uint8_t  hook_aux_patch[4];

    const uint8_t *cp_stub;
    uint32_t       cp_stub_len;
    uint32_t       cp_hook_off;

    uint32_t default_rg;
    uint32_t default_bg;
    uint32_t out_min;
    uint32_t out_max;
} AiWbTargetInfo;

typedef struct {
    float pred_rg;
    float pred_bg;
    int   failed;
} AiWbEstimate;

typedef struct {
    float    ai_rg;
    float    ai_bg;
    uint32_t auto_w;
    int      zone_a;
    int      zone_b;
} AiWbBlendOut;

typedef struct AiWbBackendCtx AiWbBackendCtx;

static inline const AiWbTargetInfo *ai_wb_backend_target(void);
static inline int  ai_wb_backend_init(AiWbBackendCtx *ctx);
static inline void ai_wb_backend_reset_temporal(AiWbBackendCtx *ctx);
static inline int  ai_wb_backend_is_shooting(const PilotApi *api, uintptr_t appfw_base);
static inline int  ai_wb_backend_npu_ready(const PilotApi *api);
static inline uint32_t ai_wb_backend_query_net_state(const PilotApi *api,
                                                     uint32_t registry_va,
                                                     uint32_t net_id,
                                                     uint32_t *out_state);
static inline void ai_wb_backend_build_job(uint8_t *job, uint32_t job_bytes, uint32_t net_id);

static inline int  ai_wb_backend_capture_and_preprocess(AiWbBackendCtx *ctx,
                                                        const PilotApi *api,
                                                        uint8_t *out_in,
                                                        size_t in_bytes,
                                                        float *out_clip_frac);

static inline void ai_wb_backend_decode(AiWbBackendCtx *ctx,
                                        const uint8_t *out_all,
                                        size_t out_bytes,
                                        int mode,
                                        float base_rg,
                                        float base_bg,
                                        AiWbEstimate *out_est);

static inline void ai_wb_backend_blend(AiWbBackendCtx *ctx,
                                       const AiWbEstimate *est,
                                       float stock_rg,
                                       float stock_bg,
                                       float clip_frac,
                                       int det_human,
                                       int strength_idx,
                                       uint32_t manual_alpha,
                                       float max_shift,
                                       AiWbBlendOut *out_blend);

#endif /* PILOT_AI_WB_BACKEND_H */
