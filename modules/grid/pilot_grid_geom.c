/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Composition guide geometry. Pure integer maths, no SDK dependency, so the
 * whole file links into the host unit test.
 *
 * Every coordinate is computed in overlay pixels against the surface passed in,
 * never against the sensor: the overlay is a fixed 640x480 layer that Sony
 * scales to whichever display is active, so a guide drawn in that space lands
 * in the same place on the LCD and in the EVF.
 */
#include "pilot_grid_geom.h"

#include <string.h>

const char *grid_mode_name(GridMode mode)
{
    switch (mode) {
    case GRID_MODE_OFF:          return "off";
    case GRID_MODE_THIRDS:       return "thirds";
    case GRID_MODE_GOLDEN:       return "golden";
    case GRID_MODE_DIAGONAL:     return "diagonal";
    case GRID_MODE_SQUARE_1_1:   return "square_1_1";
    case GRID_MODE_CINEMA_2_39:  return "cinema_2_39";
    case GRID_MODE_CINEMA_2_35:  return "cinema_2_35";
    case GRID_MODE_CENTER_CROSS: return "center_cross";
    case GRID_MODE_COUNT:        break;
    }
    return "off";
}

GridMode grid_mode_from_int(int value)
{
    if (value < 0 || value >= (int)GRID_MODE_COUNT)
        return GRID_MODE_OFF;
    return (GridMode)value;
}

int grid_coord(int span, uint32_t num, uint32_t den)
{
    if (span <= 0 || den == 0u)
        return 0;
    /* Round to nearest using integer arithmetic only. Adding den/2 before the
     * division keeps the result centred on the true fraction instead of
     * biasing every line half a pixel towards the origin, which is visible as
     * an asymmetric grid once the overlay is scaled up to the LCD. */
    int64_t scaled = (int64_t)span * (int64_t)num + (int64_t)(den / 2u);
    int64_t v = scaled / (int64_t)den;
    if (v < 0)
        v = 0;
    if (v > span)
        v = span;
    return (int)v;
}

/* Append one segment. Silently drops anything that would overflow the fixed
 * array: a guide that emitted more than GRID_MAX_SEGMENTS would be a bug in
 * the table below, and drawing a truncated grid is better than writing past
 * the end of the caller's buffer. */
static void push(GridLayout *out, int x0, int y0, int x1, int y1,
                 GridSegAxis axis, uint8_t thickness)
{
    if (out->count >= GRID_MAX_SEGMENTS)
        return;
    GridSegment *s = &out->segs[out->count++];
    s->x0 = (int16_t)x0;
    s->y0 = (int16_t)y0;
    s->x1 = (int16_t)x1;
    s->y1 = (int16_t)y1;
    s->axis = (uint8_t)axis;
    s->thickness = thickness;
}

static void push_v(GridLayout *out, int x, int h, uint8_t thickness)
{
    push(out, x, 0, x, h - 1, GRID_SEG_VERTICAL, thickness);
}

static void push_h(GridLayout *out, int y, int w, uint8_t thickness)
{
    push(out, 0, y, w - 1, y, GRID_SEG_HORIZONTAL, thickness);
}

/* A letterbox band for a target aspect wider than the live view: two
 * horizontal lines marking where the frame would be cropped to.
 *
 * Returns without emitting anything when the target aspect is taller than the
 * view, because there is no crop to mark in that case. */
static void push_letterbox(GridLayout *out, int w, int h,
                           uint32_t aspect_num, uint32_t aspect_den)
{
    /* Height of the band that would be left after cropping `w` to the target
     * aspect. Computed as w * den / num so it never overflows at 640 wide. */
    int band = grid_coord(w, aspect_den, aspect_num);
    if (band >= h)
        return; /* target aspect is taller than the view: nothing to mark */
    int top = (h - band) / 2;
    int bottom = top + band - 1;
    push_h(out, top, w, GRID_LINE_THIN);
    push_h(out, bottom, w, GRID_LINE_THIN);
}

int grid_layout_build(GridMode mode, int w, int h, GridLayout *out)
{
    if (!out)
        return 0;
    if (mode <= GRID_MODE_OFF || mode >= GRID_MODE_COUNT)
        return 0;
    if (w < GRID_MIN_DIM || h < GRID_MIN_DIM)
        return 0;

    GridLayout tmp;
    memset(&tmp, 0, sizeof(tmp));

    switch (mode) {
    case GRID_MODE_THIRDS:
        push_v(&tmp, grid_coord(w, 1u, 3u), h, GRID_LINE_THIN);
        push_v(&tmp, grid_coord(w, 2u, 3u), h, GRID_LINE_THIN);
        push_h(&tmp, grid_coord(h, 1u, 3u), w, GRID_LINE_THIN);
        push_h(&tmp, grid_coord(h, 2u, 3u), w, GRID_LINE_THIN);
        break;

    case GRID_MODE_GOLDEN:
        /* Phi splits at 0.382 and 0.618. Expressed as fractions with a
         * denominator of 1000 so grid_coord() stays in integers. */
        push_v(&tmp, grid_coord(w, 382u, 1000u), h, GRID_LINE_THIN);
        push_v(&tmp, grid_coord(w, 618u, 1000u), h, GRID_LINE_THIN);
        push_h(&tmp, grid_coord(h, 382u, 1000u), w, GRID_LINE_THIN);
        push_h(&tmp, grid_coord(h, 618u, 1000u), w, GRID_LINE_THIN);
        break;

    case GRID_MODE_DIAGONAL:
        /* Thirds for the frame, plus the two full diagonals. */
        push_v(&tmp, grid_coord(w, 1u, 3u), h, GRID_LINE_THIN);
        push_v(&tmp, grid_coord(w, 2u, 3u), h, GRID_LINE_THIN);
        push_h(&tmp, grid_coord(h, 1u, 3u), w, GRID_LINE_THIN);
        push_h(&tmp, grid_coord(h, 2u, 3u), w, GRID_LINE_THIN);
        /* Diagonals are not axis-aligned; they are emitted with an explicit
         * endpoint pair and drawn with pilot_canvas_line(). */
        push(&tmp, 0, 0, w - 1, h - 1, GRID_SEG_VERTICAL, GRID_LINE_THIN);
        push(&tmp, w - 1, 0, 0, h - 1, GRID_SEG_VERTICAL, GRID_LINE_THIN);
        break;

    case GRID_MODE_SQUARE_1_1: {
        /* The live view is 3:2, so a 1:1 frame is a centred square as tall as
         * the short side of the view. Which pair of lines marks it depends on
         * the surface: on a landscape view the square is height-limited and the
         * crop shows as two verticals, on a portrait view it is width-limited
         * and the crop shows as two horizontals. Emitting only the vertical
         * pair left the portrait case with nothing to draw at all, which made
         * the guide silently disappear instead of marking the frame. */
        int side = h < w ? h : w;
        int left = (w - side) / 2;
        int top = (h - side) / 2;
        if (left > 0) {
            push_v(&tmp, left, h, GRID_LINE_BOLD);
            push_v(&tmp, left + side - 1, h, GRID_LINE_BOLD);
        }
        if (top > 0) {
            push_h(&tmp, top, w, GRID_LINE_BOLD);
            push_h(&tmp, top + side - 1, w, GRID_LINE_BOLD);
        }
        break;
    }

    case GRID_MODE_CINEMA_2_39:
        push_letterbox(&tmp, w, h, 239u, 100u);
        break;

    case GRID_MODE_CINEMA_2_35:
        push_letterbox(&tmp, w, h, 235u, 100u);
        break;

    case GRID_MODE_CENTER_CROSS: {
        int cx = w / 2;
        int cy = h / 2;
        /* A cross, not a full frame split: the two segments are a third of the
         * short side long so they stay out of the subject's face. */
        int arm = (w < h ? w : h) / 6;
        if (arm < 4)
            arm = 4;
        push(&tmp, cx - arm, cy, cx + arm, cy, GRID_SEG_HORIZONTAL, GRID_LINE_BOLD);
        push(&tmp, cx, cy - arm, cx, cy + arm, GRID_SEG_VERTICAL, GRID_LINE_BOLD);
        break;
    }

    case GRID_MODE_OFF:
    case GRID_MODE_COUNT:
        return 0;
    }

    if (tmp.count == 0u)
        return 0;
    *out = tmp;
    return 1;
}

uint16_t grid_pack_rgba4444(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    uint32_t a4 = ((uint32_t)a * 15u + 127u) / 255u;
    if (a4 == 0u)
        return 0u;
    uint32_t r4 = ((uint32_t)r * 15u + 127u) / 255u;
    uint32_t g4 = ((uint32_t)g * 15u + 127u) / 255u;
    uint32_t b4 = ((uint32_t)b * 15u + 127u) / 255u;
    return (uint16_t)((r4 << 12) | (g4 << 8) | (b4 << 4) | a4);
}

/* Largest absolute step along either axis, i.e. the number of DDA iterations
 * needed to cover the segment without leaving a gap. */
static int seg_steps(const GridSegment *s)
{
    int dx = s->x1 - s->x0;
    int dy = s->y1 - s->y0;
    int ax = dx < 0 ? -dx : dx;
    int ay = dy < 0 ? -dy : dy;
    return ax > ay ? ax : ay;
}

static void plot(uint16_t *pixels, int width, int height,
                 int x, int y, uint16_t value)
{
    if (x < 0 || y < 0 || x >= width || y >= height)
        return;
    pixels[(size_t)y * (size_t)width + (size_t)x] = value;
}

void grid_paint(uint16_t *pixels, int width, int height, const GridLayout *layout)
{
    if (!pixels || !layout || width <= 0 || height <= 0)
        return;

    const uint16_t edge = grid_pack_rgba4444(0u, 0u, 0u, 0x60u);
    const uint16_t core = grid_pack_rgba4444(0xFFu, 0xFFu, 0xFFu, 0xFFu);

    /* Pass 1: dark outlines. Pass 2: white cores. Splitting them keeps one
     * line's outline from landing on top of an adjacent line's core, which
     * would show up as a dark notch along an otherwise clean grid. */
    for (int pass = 0; pass < 2; ++pass) {
        for (uint32_t i = 0; i < layout->count; ++i) {
            const GridSegment *s = &layout->segs[i];
            int steps = seg_steps(s);
            if (steps <= 0)
                continue;
            int dx = s->x1 - s->x0;
            int dy = s->y1 - s->y0;

            if (pass == 0) {
                for (int t = 0; t <= steps; ++t) {
                    int px = s->x0 + (int)((int64_t)dx * t / steps);
                    int py = s->y0 + (int)((int64_t)dy * t / steps);
                    for (int oy = -1; oy <= 1; ++oy)
                        for (int ox = -1; ox <= 1; ++ox)
                            if (ox || oy)
                                plot(pixels, width, height, px + ox, py + oy, edge);
                }
            } else {
                int thick = s->thickness >= GRID_LINE_BOLD ? 2 : 1;
                for (int t = 0; t <= steps; ++t) {
                    int px = s->x0 + (int)((int64_t)dx * t / steps);
                    int py = s->y0 + (int)((int64_t)dy * t / steps);
                    for (int oy = 0; oy < thick; ++oy)
                        for (int ox = 0; ox < thick; ++ox)
                            plot(pixels, width, height, px + ox, py + oy, core);
                }
            }
        }
    }
}
