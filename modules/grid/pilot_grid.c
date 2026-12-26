/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Composition guide renderer: turns a GridLayout into an RGBA4444 overlay
 * frame and hands it to pilot_canvas' shared texture layer.
 *
 * No camera dependency beyond dlfcn, so the frame painter is exercised by the
 * host unit test; only the dlsym calls need a real camera.
 */
#define _GNU_SOURCE
#include "pilot_grid.h"

#include "pilot_canvas.h"

#include <dlfcn.h>
#include <pthread.h>
#include <string.h>

const uint8_t k_grid_alpha_values[GRID_ALPHA_COUNT] = { 64u, 128u, 192u, 255u };

/* The overlay surface is fixed by pilot_canvas (TEX_OVERLAY_MAX_W/H), and the
 * frame size is what gets stretched across the display. */
#define GRID_SURFACE_W GRID_CANVAS_W
#define GRID_SURFACE_H GRID_CANVAS_H

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static const PilotSharedCanvas *g_canvas;
static PilotCanvasLayer        g_layer;
static int                     g_have_layer;

/* The provider is resolved once. A module loaded before pilot_canvas must not
 * cache a failed lookup, so a null result is retried on the next call: load
 * order is a user decision and the layer API may appear later. */
static const PilotSharedCanvas *resolve_canvas(void)
{
    if (!g_canvas)
        g_canvas = pilot_shared_canvas();
    return g_canvas;
}

GridState grid_probe(void)
{
    const PilotSharedCanvas *c = resolve_canvas();
    if (!c || !c->create || !c->draw || !c->clear || !c->destroy)
        return GRID_STATE_UNAVAILABLE;
    return GRID_STATE_READY;
}

GridState grid_acquire(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_have_layer) {
        pthread_mutex_unlock(&g_lock);
        return GRID_STATE_READY;
    }

    const PilotSharedCanvas *c = resolve_canvas();
    if (!c || !c->create || !c->draw || !c->clear || !c->destroy) {
        pthread_mutex_unlock(&g_lock);
        return GRID_STATE_UNAVAILABLE;
    }

    PilotCanvasLayer layer = 0;
    if (c->create(&layer) != PILOT_STATUS_OK || !layer) {
        /* Both layers are taken (SigmaUI holds one while its menu is open).
         * Report unavailable and retry later rather than stealing one. */
        pthread_mutex_unlock(&g_lock);
        return GRID_STATE_UNAVAILABLE;
    }

    g_layer = layer;
    g_have_layer = 1;
    pthread_mutex_unlock(&g_lock);
    return GRID_STATE_READY;
}

void grid_release(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_have_layer && g_canvas && g_canvas->destroy) {
        (void)g_canvas->destroy(g_layer);
        /* Forget the provider too: after the last layer is gone there is
         * nothing to reuse, and a later reload may resolve a different one. */
        g_canvas = NULL;
    }
    g_layer = 0;
    g_have_layer = 0;
    pthread_mutex_unlock(&g_lock);
}

int grid_is_ready(void)
{
    pthread_mutex_lock(&g_lock);
    int have = g_have_layer;
    pthread_mutex_unlock(&g_lock);
    return have;
}

/* Paint callback handed to pilot_canvas' shared layer.
 *
 * The buffer is cleared by the provider before the call and is only valid
 * during it, so nothing is cached here. The rasteriser itself lives in
 * pilot_grid_geom.c so the host test can cover it. */
static void grid_paint_cb(uint16_t *pixels, uint16_t width, uint16_t height, void *user)
{
    grid_paint(pixels, (int)width, (int)height, (const GridLayout *)user);
}

int grid_render(GridMode mode, int alpha_index)
{
    if (mode <= GRID_MODE_OFF || mode >= GRID_MODE_COUNT)
        return 0;
    if (alpha_index < 0 || alpha_index >= GRID_ALPHA_COUNT)
        alpha_index = GRID_ALPHA_COUNT - 1;

    GridLayout layout;
    memset(&layout, 0, sizeof(layout));
    if (!grid_layout_build(mode, GRID_SURFACE_W, GRID_SURFACE_H, &layout))
        return 0;

    if (grid_acquire() != GRID_STATE_READY)
        return 0;

    pthread_mutex_lock(&g_lock);
    const PilotSharedCanvas *c = g_canvas;
    PilotCanvasLayer layer = g_layer;
    pthread_mutex_unlock(&g_lock);
    if (!c || !layer)
        return 0;

    const PilotCanvasLayerFrame frame = {
        .x = 0, .y = 0,
        .width = (uint16_t)GRID_SURFACE_W,
        .height = (uint16_t)GRID_SURFACE_H,
        .alpha = k_grid_alpha_values[alpha_index],
    };
    if (c->draw(layer, &frame, grid_paint_cb, &layout) != PILOT_STATUS_OK)
        return 0;
    return 1;
}

/* Clear the overlay and give the layer back, so an Off guide costs the
 * compositor nothing and frees the layer for SigmaUI. */
int grid_render_off(void)
{
    pthread_mutex_lock(&g_lock);
    const PilotSharedCanvas *c = g_canvas;
    PilotCanvasLayer layer = g_layer;
    int have = g_have_layer;
    pthread_mutex_unlock(&g_lock);

    if (!have || !c || !c->clear)
        return 0;
    if (c->clear(layer) != PILOT_STATUS_OK)
        return 0;
    grid_release();
    return 1;
}
