#include "canvas_scope_raster.h"

/* 336 pixels aligned for the native uploader, plus the labels below the card. */
enum { SCOPE_RASTER_PIXELS = 336 * 180 };

static u32 g_base[SCOPE_RASTER_PIXELS];
static u32 g_work[SCOPE_RASTER_PIXELS];
static u16 g_pixels[SCOPE_RASTER_PIXELS];
static CanvasScopeRasterKey g_key;
static PilotOpdFrame g_opd;
static u64 g_generation;

static u16 pack_rgba4444(u32 p)
{
    const unsigned a = p >> 24;
    if (!a)
        return 0;
    /* The raster is premultiplied; the native texture stores straight RGBA. */
    unsigned r = ((((p >> 16) & 255u) * 15u) + a / 2u) / a;
    unsigned g = ((((p >> 8) & 255u) * 15u) + a / 2u) / a;
    unsigned b = (((p & 255u) * 15u) + a / 2u) / a;
    if (r > 15u) r = 15u;
    if (g > 15u) g = 15u;
    if (b > 15u) b = 15u;
    return (u16)((r << 12) | (g << 8) | (b << 4) | ((a + 8u) / 17u));
}

CanvasScopeRasterFrame canvas_scope_rasterize(const CanvasScopeRasterKey *key,
                                             const PilotOpdFrame *opd,
                                             CanvasScopePaint paint_base,
                                             CanvasScopePaint paint_data,
                                             const void *context)
{
    const u16 width = (u16)((key->width + 15) & ~15);
    const u16 height = (u16)(key->height + 10);
    const size_t count = (size_t)width * height;
    if (count == 0 || count > SCOPE_RASTER_PIXELS)
        return (CanvasScopeRasterFrame){0};

    const int base_changed = !g_generation || key->mode != g_key.mode ||
        key->width != g_key.width || key->height != g_key.height || strcmp(key->meta, g_key.meta) != 0;
    PilotCanvas target = {.w = width, .h = height, .backend = PILOT_CANVAS_BACKEND_PIXEL,
                          .pixels = g_base, .pixel_bytes = count * sizeof(u32), .raster_alpha = 1};
    if (base_changed) {
        memset(g_base, 0, target.pixel_bytes);
        paint_base(&target, context);
        g_key = *key;
    }
    if (base_changed || memcmp(&g_opd, opd, sizeof(*opd)) != 0) {
        memcpy(g_work, g_base, target.pixel_bytes);
        target.pixels = g_work;
        target.has_dirty = 0;
        paint_data(&target, context);
        for (size_t i = 0; i < count; ++i)
            g_pixels[i] = pack_rgba4444(g_work[i]);
        memcpy(&g_opd, opd, sizeof(*opd));
        ++g_generation;
    }
    return (CanvasScopeRasterFrame){g_pixels, width, height, g_generation};
}
