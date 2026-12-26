/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Composition guide geometry for the ILCE-6700 (firmware 2.00).
 *
 * This translation unit is deliberately free of every SDK and camera
 * dependency: it is pure integer maths over a 640x480 canvas, so the whole
 * file links into the host unit test and every guide can be verified without
 * a camera. The only thing pilot_grid.c adds is the call into pilot_canvas.
 */
#ifndef PILOT_GRID_GEOM_H
#define PILOT_GRID_GEOM_H

#include <stddef.h>
#include <stdint.h>

/* The overlay coordinate space is the one pilot_canvas uses for its texture
 * layers (CANVAS_SCREEN_W / CANVAS_SCREEN_H), not the sensor or the LCD. */
#define GRID_CANVAS_W 640
#define GRID_CANVAS_H 480

/* Guard against a degenerate surface: a guide on a 1x1 canvas would place
 * every line on the same pixel and turn the frame into a solid block. */
#define GRID_MIN_DIM 16

/* Upper bound on segments one guide may emit. The densest guide (golden
 * section plus its diagonals) needs 12; the cap leaves room without letting a
 * future guide silently allocate. */
#define GRID_MAX_SEGMENTS 24

/* Line thickness in overlay pixels. The overlay is drawn at 640x480 and
 * scaled up to the LCD, so 1 px already reads as a hairline on screen; 2 px
 * is used only for the centre cross, which has to survive being drawn over a
 * bright sky. */
#define GRID_LINE_THIN   1
#define GRID_LINE_BOLD   2

typedef enum {
    GRID_MODE_OFF = 0,
    GRID_MODE_THIRDS,        /* rule of thirds                          */
    GRID_MODE_GOLDEN,        /* phi grid: 0.382 / 0.618                 */
    GRID_MODE_DIAGONAL,      /* thirds + both diagonals                 */
    GRID_MODE_SQUARE_1_1,    /* 1:1 frame centred in the 3:2 live view  */
    GRID_MODE_CINEMA_2_39,   /* 2.39:1 letterbox band                   */
    GRID_MODE_CINEMA_2_35,   /* 2.35:1 letterbox band                   */
    GRID_MODE_CENTER_CROSS,  /* centre cross only                       */
    GRID_MODE_COUNT
} GridMode;

typedef enum {
    GRID_SEG_VERTICAL = 0,
    GRID_SEG_HORIZONTAL
} GridSegAxis;

typedef struct {
    int16_t x0, y0, x1, y1;
    uint8_t axis;      /* GridSegAxis */
    uint8_t thickness; /* GRID_LINE_THIN or GRID_LINE_BOLD */
} GridSegment;

typedef struct {
    GridSegment segs[GRID_MAX_SEGMENTS];
    uint32_t    count;
} GridLayout;

/* Human-readable name for logs and the menu. Never NULL. */
const char *grid_mode_name(GridMode mode);

/* Clamp an arbitrary integer onto a valid mode. Anything out of range becomes
 * GRID_MODE_OFF rather than an out-of-bounds read, because the value reaches
 * here from a config file the user can edit by hand. */
GridMode grid_mode_from_int(int value);

/* Build the segment list for `mode` inside a w x h surface.
 *
 * Returns 0 and leaves *out untouched when the surface is too small to draw a
 * meaningful guide (see GRID_MIN_DIM) or when the mode is out of range. A
 * surface that cannot hold the guide is a transient state (the overlay may not
 * have its final size yet), not an error to report to the user.
 *
 * The caller owns *out; nothing here allocates. */
int grid_layout_build(GridMode mode, int w, int h, GridLayout *out);

/* Place a line at fraction num/den of `span`, in overlay pixels.
 *
 * Rounds to nearest and never returns a coordinate outside [0, span], so a
 * caller cannot produce an off-canvas segment. Kept separate from
 * grid_layout_build() because the host test pins the rounding behaviour. */
int grid_coord(int span, uint32_t num, uint32_t den);

/* Pack an 8-bit RGBA colour into the overlay's 0xRGBA4444 layout.
 *
 * Matches sigma_argb_to_rgba4444(): a zero alpha writes a zero pixel so the
 * transparent areas of a frame cost the compositor nothing. */
uint16_t grid_pack_rgba4444(uint8_t r, uint8_t g, uint8_t b, uint8_t a);

/* Rasterise `layout` into a width x height RGBA4444 frame.
 *
 * The caller owns `pixels`, which must hold width*height entries; the function
 * only writes inside that range and never reads it, so a provider-cleared
 * buffer stays transparent wherever no line lands. Segments outside the frame
 * are clipped rather than skipped, so a guide drawn near an edge is not lost.
 *
 * Each line is white with a one-pixel dark edge: a white hairline disappears
 * against a bright sky and a black one against a night scene, so the edge is
 * what keeps the guide readable on either. Every outline is written before
 * any core, so a line never paints its dark edge over a neighbouring line's
 * white core. */
void grid_paint(uint16_t *pixels, int width, int height, const GridLayout *layout);

#endif /* PILOT_GRID_GEOM_H */
