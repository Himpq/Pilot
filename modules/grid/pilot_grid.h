/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Composition guides for the ILCE-6700 (firmware 2.00).
 *
 * Sony ships a single grid option (rule of thirds) on this body. This module
 * adds golden section, thirds-plus-diagonals, a 1:1 frame marker, 2.39:1 and
 * 2.35:1 letterbox bands and a centre cross, drawn as an overlay on Live View.
 *
 * It patches nothing. Every guide is drawn through pilot_canvas' shared texture
 * layer API, so the module is inert until pilot_canvas.so is loaded and its
 * only effect is the pixels it draws. Pulling the battery cannot leave residue
 * because nothing outside RAM is ever touched.
 *
 * The geometry lives in pilot_grid_geom.c, which has no SDK dependency and is
 * covered by the host unit test; this file is only glue.
 */
#ifndef PILOT_GRID_H
#define PILOT_GRID_H

#include <stddef.h>
#include <stdint.h>

#include "pilot.h"
#include "pilot_grid_geom.h"

/* Opacity steps offered in the menu. A guide drawn at full strength competes
 * with the subject, so a lower step is the default. */
#define GRID_ALPHA_COUNT 4

/* Opacity of each step, as the 0..255 alpha the overlay takes. */
extern const uint8_t k_grid_alpha_values[GRID_ALPHA_COUNT];

typedef enum {
    GRID_STATE_UNAVAILABLE = 0, /* pilot_canvas.so not loaded / too old */
    GRID_STATE_READY       = 1  /* guide can be drawn                    */
} GridState;

/* Check whether pilot_canvas exposes the shared texture layer API, without
 * claiming anything. Used for the menu description so an unavailable module
 * says why instead of silently doing nothing. */
GridState grid_probe(void);

/* Claim one shared texture layer.
 *
 * Called lazily from grid_render(), never at module init: a module that is
 * loaded but switched Off must not hold one of the two layers pilot_canvas
 * offers, because SigmaUI needs one for its menu. Returns GRID_STATE_READY
 * when a layer is held, GRID_STATE_UNAVAILABLE when the provider is missing,
 * too old, or has no free layer left. */
GridState grid_acquire(void);

/* Release the layer, if one is held. Idempotent. */
void grid_release(void);

/* Draw `mode` at `alpha_index` onto Live View.
 *
 * Returns 1 when the overlay was updated, 0 when nothing was drawn: no layer
 * available, the surface is too small, or the mode is Off. Turning the guide
 * off clears the layer rather than drawing an empty frame, so the overlay stops
 * compositing entirely instead of pushing a transparent frame forever. */
int grid_render(GridMode mode, int alpha_index);

/* Clear the overlay and hand the layer back. Returns 1 when a layer was held
 * and cleared. */
int grid_render_off(void);

/* Whether a layer is currently held. */
int grid_is_ready(void);

#endif /* PILOT_GRID_H */
