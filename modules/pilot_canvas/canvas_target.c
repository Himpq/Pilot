#include "pilot_canvas_internal.h"
#include "canvas_target.h"

static const CanvasTargetOffsets g_empty_offsets;

static const CanvasTarget g_canvas_target_unknown = {
    .name = "unknown",
    .caps = 0u,
    .off = &g_empty_offsets,
    .probe = NULL,
    .install_host_hooks = NULL,
};

static const CanvasTarget *g_active_target;

static const CanvasTarget *const g_targets[] = {
    &g_canvas_target_a7c2_fw201,
    &g_canvas_target_a6700_fw200,
};

const CanvasTarget *canvas_target_init(void)
{
    if (g_active_target)
        return g_active_target;

    uintptr_t base = canvas_appfw_base();
    if (base) {
        for (size_t i = 0; i < sizeof(g_targets) / sizeof(g_targets[0]); ++i) {
            if (g_targets[i]->probe && g_targets[i]->probe(base)) {
                g_active_target = g_targets[i];
                mlogf("CANVAS_TARGET selected=%s caps=0x%x base=0x%lx",
                      g_active_target->name,
                      (unsigned)g_active_target->caps,
                      (unsigned long)base);
                return g_active_target;
            }
        }
    }

    g_active_target = &g_canvas_target_unknown;
    mlogf("CANVAS_TARGET selected=unknown base=0x%lx", (unsigned long)base);
    return g_active_target;
}

const CanvasTarget *canvas_target_get(void)
{
    return g_active_target ? g_active_target : &g_canvas_target_unknown;
}
