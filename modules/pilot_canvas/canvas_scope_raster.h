#ifndef PILOT_CANVAS_SCOPE_RASTER_H
#define PILOT_CANVAS_SCOPE_RASTER_H

#include "pilot_canvas_internal.h"

typedef struct {
    int mode, width, height;
    char meta[32];
} CanvasScopeRasterKey;

typedef void (*CanvasScopePaint)(PilotCanvas *canvas, const void *context);

typedef struct {
    const u16 *pixels;
    u16 width, height;
    u64 generation;
} CanvasScopeRasterFrame;

CanvasScopeRasterFrame canvas_scope_rasterize(const CanvasScopeRasterKey *key,
                                             const PilotOpdFrame *opd,
                                             CanvasScopePaint paint_base,
                                             CanvasScopePaint paint_data,
                                             const void *context);

#endif
