/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 *
 * Host unit test for the composition guide geometry.
 *
 * Build (Windows, zig cc):
 *   zig cc -std=c11 -O1 -Wall -Wextra -UNDEBUG \
 *       -I modules/grid modules/grid/tests/test_grid.c -o test_grid.exe
 *
 * -UNDEBUG is mandatory: without it assert() is compiled away and the test
 * passes while checking nothing.
 *
 * pilot_grid_geom.c has no SDK or camera dependency, so this links the real
 * implementation rather than a model of it.
 */
#define _GNU_SOURCE
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../pilot_grid_geom.c"

static int g_checks;
static int g_failed;

static void check(int cond, const char *what)
{
    g_checks++;
    if (cond) {
        printf("  ok   %s\n", what);
    } else {
        g_failed++;
        printf("  FAIL %s\n", what);
    }
}

/* Every segment must stay inside the surface. An off-canvas line is not
 * merely invisible: the overlay blit would clip it and the surviving stub
 * looks like a rendering bug. */
static int all_inside(const GridLayout *l, int w, int h)
{
    for (uint32_t i = 0; i < l->count; ++i) {
        const GridSegment *s = &l->segs[i];
        if (s->x0 < 0 || s->y0 < 0 || s->x1 < 0 || s->y1 < 0)
            return 0;
        if (s->x0 > w - 1 || s->x1 > w - 1)
            return 0;
        if (s->y0 > h - 1 || s->y1 > h - 1)
            return 0;
    }
    return 1;
}

static int count_axis(const GridLayout *l, GridSegAxis axis)
{
    int n = 0;
    for (uint32_t i = 0; i < l->count; ++i)
        if (l->segs[i].axis == (uint8_t)axis)
            n++;
    return n;
}

/* ---- 1. rounding --------------------------------------------------------- */
static void t1_grid_coord_rounds_to_nearest(void)
{
    printf("1 grid_coord rounds to nearest and stays in range\n");
    check(grid_coord(640, 1u, 3u) == 213, "640/3 rounds to 213, not 212");
    check(grid_coord(640, 2u, 3u) == 427, "1280/3 rounds to 427");
    check(grid_coord(480, 1u, 3u) == 160, "480/3 is exact");
    check(grid_coord(640, 0u, 3u) == 0, "zero fraction lands on the origin");
    check(grid_coord(640, 3u, 3u) == 640, "full fraction lands on the far edge");
    check(grid_coord(640, 1u, 0u) == 0, "zero denominator is rejected, not a crash");
    check(grid_coord(-5, 1u, 3u) == 0, "negative span clamps to 0");
    check(grid_coord(0, 1u, 3u) == 0, "zero span is 0");
    /* An out-of-range fraction must clamp rather than escape the surface. */
    check(grid_coord(640, 5u, 3u) == 640, "fraction above 1 clamps to the edge");
}

/* ---- 2. symmetry --------------------------------------------------------- */
static void t2_thirds_are_symmetric(void)
{
    printf("2 thirds lines are mirror-symmetric\n");
    GridLayout l;
    memset(&l, 0, sizeof(l));
    check(grid_layout_build(GRID_MODE_THIRDS, 640, 480, &l) == 1, "thirds builds");
    check(l.count == 4u, "thirds emits exactly 4 segments");
    check(count_axis(&l, GRID_SEG_VERTICAL) == 2, "two vertical lines");
    check(count_axis(&l, GRID_SEG_HORIZONTAL) == 2, "two horizontal lines");
    /* The two vertical lines must be equidistant from the centre. */
    int xs[2] = { l.segs[0].x0, l.segs[1].x0 };
    check((xs[0] + xs[1]) == 640, "vertical pair sums to the width");
    int ys[2] = { l.segs[2].y0, l.segs[3].y0 };
    check((ys[0] + ys[1]) == 480, "horizontal pair sums to the height");
    check(all_inside(&l, 640, 480), "every thirds segment is on canvas");
}

/* ---- 3. golden section --------------------------------------------------- */
static void t3_golden_is_symmetric_and_distinct(void)
{
    printf("3 golden section is symmetric and distinct from thirds\n");
    GridLayout g, t;
    memset(&g, 0, sizeof(g));
    memset(&t, 0, sizeof(t));
    check(grid_layout_build(GRID_MODE_GOLDEN, 640, 480, &g) == 1, "golden builds");
    check(grid_layout_build(GRID_MODE_THIRDS, 640, 480, &t) == 1, "thirds builds");
    check(g.count == 4u, "golden emits 4 segments");
    check((g.segs[0].x0 + g.segs[1].x0) == 640, "golden pair sums to the width");
    /* 0.382 vs 0.333 must actually differ, otherwise the guide is a duplicate
     * of thirds and the menu entry is pointless. Golden sits slightly outside
     * the thirds line because 0.382 > 0.333. */
    check(g.segs[0].x0 != t.segs[0].x0, "golden differs from thirds on x");
    check(g.segs[0].x0 > t.segs[0].x0, "golden first line sits outside thirds");
    check(all_inside(&g, 640, 480), "every golden segment is on canvas");
}

/* ---- 4. diagonals -------------------------------------------------------- */
static void t4_diagonals_span_corners(void)
{
    printf("4 diagonal guide spans both corners\n");
    GridLayout l;
    memset(&l, 0, sizeof(l));
    check(grid_layout_build(GRID_MODE_DIAGONAL, 640, 480, &l) == 1, "diagonal builds");
    check(l.count == 6u, "thirds plus two diagonals");
    const GridSegment *d0 = &l.segs[4];
    const GridSegment *d1 = &l.segs[5];
    check(d0->x0 == 0 && d0->y0 == 0, "first diagonal starts top-left");
    check(d0->x1 == 639 && d0->y1 == 479, "first diagonal ends bottom-right");
    check(d1->x0 == 639 && d1->y0 == 0, "second diagonal starts top-right");
    check(d1->x1 == 0 && d1->y1 == 479, "second diagonal ends bottom-left");
    check(all_inside(&l, 640, 480), "every diagonal segment is on canvas");
}

/* ---- 5. square and letterbox --------------------------------------------- */
static void t5_square_and_letterbox(void)
{
    printf("5 square and letterbox bands\n");
    GridLayout s;
    memset(&s, 0, sizeof(s));
    check(grid_layout_build(GRID_MODE_SQUARE_1_1, 640, 480, &s) == 1, "square builds");
    check(s.count == 2u, "square marks two verticals");
    /* Side is min(w, h) = 480, so the pair must be 480 apart and centred. */
    check((s.segs[1].x0 - s.segs[0].x0) == 479, "square sides are 480 wide");
    check((s.segs[0].x0 + s.segs[1].x0) == 639, "square is centred");
    check(all_inside(&s, 640, 480), "square segments are on canvas");

    GridLayout c;
    memset(&c, 0, sizeof(c));
    check(grid_layout_build(GRID_MODE_CINEMA_2_39, 640, 480, &c) == 1, "2.39 builds");
    check(c.count == 2u, "letterbox emits two horizontals");
    /* 640 / 2.39 = 267.8, so the band is 268 tall and the lines sit at 106/373. */
    check((c.segs[1].y0 - c.segs[0].y0) == 267, "2.39 band is 268 rows tall");
    check((c.segs[0].y0 + c.segs[1].y0) == 479, "2.39 band is centred");
    check(all_inside(&c, 640, 480), "2.39 segments are on canvas");

    GridLayout c2;
    memset(&c2, 0, sizeof(c2));
    check(grid_layout_build(GRID_MODE_CINEMA_2_35, 640, 480, &c2) == 1, "2.35 builds");
    check(c2.count == 2u, "2.35 emits two horizontals");
    /* 2.35 is narrower than 2.39, so its band must be taller. */
    check(c2.segs[0].y0 < c.segs[0].y0, "2.35 band starts higher than 2.39");
    check(all_inside(&c2, 640, 480), "2.35 segments are on canvas");

    /* A letterbox target taller than the view has nothing to mark: at 640 wide
     * the 2.39 band is 268 rows, so a view only 100 rows tall cannot hold it. */
    GridLayout none;
    memset(&none, 0, sizeof(none));
    check(grid_layout_build(GRID_MODE_CINEMA_2_39, 640, 100, &none) == 0,
          "letterbox on a view shorter than the band draws nothing");
    check(none.count == 0u, "refused letterbox emits no segments");
}

/* ---- 6. centre cross ----------------------------------------------------- */
static void t6_center_cross(void)
{
    printf("6 centre cross is centred and bounded\n");
    GridLayout l;
    memset(&l, 0, sizeof(l));
    check(grid_layout_build(GRID_MODE_CENTER_CROSS, 640, 480, &l) == 1, "cross builds");
    check(l.count == 2u, "cross emits two segments");
    const GridSegment *h = &l.segs[0];
    const GridSegment *v = &l.segs[1];
    check(h->y0 == h->y1, "horizontal arm is level");
    check(v->x0 == v->x1, "vertical arm is plumb");
    check(((h->x0 + h->x1) / 2) == 320, "horizontal arm is centred on x");
    check(((v->y0 + v->y1) / 2) == 240, "vertical arm is centred on y");
    /* The arm must not split the whole frame; it is a marker, not a grid. */
    check((h->x1 - h->x0) < 640 / 2, "arm is shorter than half the width");
    check(all_inside(&l, 640, 480), "cross segments are on canvas");
}

/* ---- 7. degenerate input ------------------------------------------------- */
static void t7_degenerate_input_is_refused(void)
{
    printf("7 degenerate surfaces and modes are refused\n");
    GridLayout l;
    memset(&l, 0, sizeof(l));
    check(grid_layout_build(GRID_MODE_THIRDS, 640, 480, NULL) == 0, "NULL out refused");
    check(grid_layout_build(GRID_MODE_OFF, 640, 480, &l) == 0, "OFF draws nothing");
    check(grid_layout_build(GRID_MODE_COUNT, 640, 480, &l) == 0, "COUNT refused");
    check(grid_layout_build((GridMode)99, 640, 480, &l) == 0, "out-of-range mode refused");
    check(grid_layout_build((GridMode)-3, 640, 480, &l) == 0, "negative mode refused");
    check(grid_layout_build(GRID_MODE_THIRDS, 8, 480, &l) == 0, "narrow surface refused");
    check(grid_layout_build(GRID_MODE_THIRDS, 640, 8, &l) == 0, "short surface refused");
    check(grid_layout_build(GRID_MODE_THIRDS, 0, 0, &l) == 0, "zero surface refused");
    check(grid_layout_build(GRID_MODE_THIRDS, -640, -480, &l) == 0, "negative surface refused");

    /* A refused build must not have scribbled on the caller's layout. */
    GridLayout keep;
    memset(&keep, 0, sizeof(keep));
    keep.count = 7u;
    keep.segs[0].x0 = 1234;
    check(grid_layout_build(GRID_MODE_THIRDS, 4, 4, &keep) == 0, "tiny build refused");
    check(keep.count == 7u && keep.segs[0].x0 == 1234,
          "refused build leaves the output untouched");
}

/* ---- 8. every mode, several surfaces ------------------------------------- */
static void t8_every_mode_stays_inside(void)
{
    printf("8 every mode stays inside every tested surface\n");
    static const int dims[][2] = {
        { 640, 480 }, { 480, 640 }, { 1920, 1080 }, { 16, 16 },
        { 17, 480 }, { 640, 17 }, { 1024, 768 }, { 320, 240 },
    };
    int bad = 0;
    int empty = 0;
    for (int m = GRID_MODE_THIRDS; m < GRID_MODE_COUNT; ++m) {
        for (size_t d = 0; d < sizeof(dims) / sizeof(dims[0]); ++d) {
            GridLayout l;
            memset(&l, 0, sizeof(l));
            int ok = grid_layout_build((GridMode)m, dims[d][0], dims[d][1], &l);
            if (!ok) {
                /* Only the minimal surface is allowed to decline. */
                if (dims[d][0] >= 32 && dims[d][1] >= 32)
                    empty++;
                continue;
            }
            if (l.count == 0u || l.count > GRID_MAX_SEGMENTS)
                bad++;
            else if (!all_inside(&l, dims[d][0], dims[d][1]))
                bad++;
        }
    }
    check(bad == 0, "no mode emits an off-canvas or empty layout");
    check(empty == 0, "no mode declines a surface of 32 px or more");
}

/* ---- 9. mode names and clamping ------------------------------------------ */
static void t9_mode_names_and_clamping(void)
{
    printf("9 mode names and out-of-range clamping\n");
    check(strcmp(grid_mode_name(GRID_MODE_OFF), "off") == 0, "OFF is named off");
    check(strcmp(grid_mode_name(GRID_MODE_THIRDS), "thirds") == 0, "thirds is named");
    check(strcmp(grid_mode_name(GRID_MODE_CINEMA_2_39), "cinema_2_39") == 0,
          "2.39 is named");
    /* An unknown mode must still return a valid string, never NULL: the name
     * goes straight into a log line. */
    check(grid_mode_name((GridMode)99) != NULL, "unknown mode name is not NULL");
    check(strcmp(grid_mode_name(GRID_MODE_COUNT), "off") == 0, "COUNT falls back to off");

    check(grid_mode_from_int(0) == GRID_MODE_OFF, "0 maps to OFF");
    check(grid_mode_from_int(1) == GRID_MODE_THIRDS, "1 maps to thirds");
    check(grid_mode_from_int((int)GRID_MODE_COUNT - 1) == GRID_MODE_CENTER_CROSS,
          "last valid index maps through");
    check(grid_mode_from_int((int)GRID_MODE_COUNT) == GRID_MODE_OFF,
          "COUNT clamps to OFF");
    check(grid_mode_from_int(-1) == GRID_MODE_OFF, "negative clamps to OFF");
    check(grid_mode_from_int(999999) == GRID_MODE_OFF, "huge value clamps to OFF");
}

/* ---- 10. every mode is reachable and distinct ---------------------------- */
static void t10_modes_are_distinct(void)
{
    printf("10 every mode produces a distinct layout\n");
    GridLayout seen[GRID_MODE_COUNT];
    for (int m = 0; m < GRID_MODE_COUNT; ++m)
        memset(&seen[m], 0, sizeof(seen[m]));

    for (int m = GRID_MODE_THIRDS; m < GRID_MODE_COUNT; ++m)
        check(grid_layout_build((GridMode)m, 640, 480, &seen[m]) == 1,
              "mode builds at 640x480");

    int dupes = 0;
    for (int a = GRID_MODE_THIRDS; a < GRID_MODE_COUNT; ++a) {
        for (int b = a + 1; b < GRID_MODE_COUNT; ++b) {
            if (seen[a].count != seen[b].count)
                continue;
            if (memcmp(seen[a].segs, seen[b].segs,
                       sizeof(GridSegment) * seen[a].count) == 0)
                dupes++;
        }
    }
    check(dupes == 0, "no two modes draw the same guide");
}

/* ---- 11. pixel packing --------------------------------------------------- */
static void t11_pack_matches_sigma_layout(void)
{
    printf("11 rgba4444 packing matches the sigma_ui layout\n");
    /* Opaque white: every nibble at maximum. */
    check(grid_pack_rgba4444(0xFF, 0xFF, 0xFF, 0xFF) == 0xFFFFu, "opaque white is 0xFFFF");
    /* A zero alpha must collapse the whole pixel to zero so the compositor can
     * skip it; sigma_argb_to_rgba4444() does the same. */
    check(grid_pack_rgba4444(0xFF, 0xFF, 0xFF, 0x00) == 0u, "transparent collapses to 0");
    check(grid_pack_rgba4444(0x12, 0x34, 0x56, 0x00) == 0u, "colour is dropped at alpha 0");
    /* Channel order is R in the top nibble, A in the bottom. */
    uint16_t red = grid_pack_rgba4444(0xFF, 0x00, 0x00, 0xFF);
    check((red >> 12) == 0xFu, "red occupies the top nibble");
    check(((red >> 8) & 0xFu) == 0u, "green is zero for pure red");
    uint16_t blue = grid_pack_rgba4444(0x00, 0x00, 0xFF, 0xFF);
    check(((blue >> 4) & 0xFu) == 0xFu, "blue occupies nibble 1");
    check((blue & 0xFu) == 0xFu, "alpha occupies the bottom nibble");
    /* Rounding must match the reference: 0x60 alpha -> (96*15+127)/255 = 6. */
    check((grid_pack_rgba4444(0, 0, 0, 0x60) & 0xFu) == 6u, "alpha rounds like sigma");
    /* Never exceeds 16 bits. */
    check(grid_pack_rgba4444(0xFF, 0xFF, 0xFF, 0xFF) <= 0xFFFFu, "result fits 16 bits");
}

/* ---- 12. painter stays inside the frame ---------------------------------- */
static void t12_painter_never_writes_outside(void)
{
    printf("12 painter never writes outside the frame\n");
    /* Guard rows above and below the frame catch any out-of-bounds write.
     *
     * The buffer rows are exactly W wide on purpose: grid_paint() documents a
     * tightly packed frame (stride == width), which is what pilot_canvas
     * hands it. Padding the stride would make the guard region overlap the
     * frame and report a violation the painter never committed. */
    enum { W = 40, H = 30, PAD = 8 };
    static uint16_t buf[(H + 2 * PAD) * W];
    uint16_t *frame = buf + PAD * W;

    memset(buf, 0xAAAA, sizeof(buf));
    memset(frame, 0, (size_t)W * H * sizeof(uint16_t));

    /* A layout whose segments deliberately leave the frame on every side. */
    GridLayout l;
    memset(&l, 0, sizeof(l));
    l.count = 4u;
    l.segs[0] = (GridSegment){ -50, -50, 500, 500, GRID_SEG_VERTICAL, GRID_LINE_BOLD };
    l.segs[1] = (GridSegment){ 500, -50, -50, 500, GRID_SEG_VERTICAL, GRID_LINE_THIN };
    l.segs[2] = (GridSegment){ -3, 10, 100, 10, GRID_SEG_HORIZONTAL, GRID_LINE_THIN };
    l.segs[3] = (GridSegment){ 10, -3, 10, 100, GRID_SEG_VERTICAL, GRID_LINE_BOLD };

    grid_paint(frame, W, H, &l);

    int corrupted = 0;
    for (int y = 0; y < H + 2 * PAD; ++y) {
        int inside = (y >= PAD && y < PAD + H);
        if (inside)
            continue;
        for (int x = 0; x < W; ++x)
            if (buf[(size_t)y * W + (size_t)x] != 0xAAAAu)
                corrupted++;
    }
    check(corrupted == 0, "guard rows above and below the frame are untouched");

    /* The diagonal must actually have reached the frame. */
    int drawn = 0;
    for (int i = 0; i < W * H; ++i)
        if (frame[i])
            drawn++;
    check(drawn > 0, "clipped segments still draw inside the frame");

    /* Null and degenerate arguments must be no-ops, not crashes. */
    grid_paint(NULL, W, H, &l);
    grid_paint(frame, W, H, NULL);
    grid_paint(frame, 0, H, &l);
    grid_paint(frame, W, 0, &l);
    grid_paint(frame, -W, -H, &l);
    check(1, "degenerate painter arguments are no-ops");
}

/* ---- 13. painter output is deterministic and complete -------------------- */
static void t13_painter_is_complete(void)
{
    printf("13 painter covers every segment end to end\n");
    enum { W = 640, H = 480 };
    static uint16_t frame[W * H];

    for (int m = GRID_MODE_THIRDS; m < GRID_MODE_COUNT; ++m) {
        GridLayout l;
        memset(&l, 0, sizeof(l));
        if (!grid_layout_build((GridMode)m, W, H, &l))
            continue;

        memset(frame, 0, sizeof(frame));
        grid_paint(frame, W, H, &l);

        /* Every segment's own pixels must be white (core), not merely set:
         * an outline-only line would mean the core pass was skipped. */
        int missing = 0;
        const uint16_t core = grid_pack_rgba4444(0xFF, 0xFF, 0xFF, 0xFF);
        for (uint32_t i = 0; i < l.count; ++i) {
            const GridSegment *s = &l.segs[i];
            int dx = s->x1 - s->x0;
            int dy = s->y1 - s->y0;
            int steps = (dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy)
                      ? (dx < 0 ? -dx : dx) : (dy < 0 ? -dy : dy);
            for (int t = 0; t <= steps; ++t) {
                int px = s->x0 + (int)((int64_t)dx * t / steps);
                int py = s->y0 + (int)((int64_t)dy * t / steps);
                if (px < 0 || py < 0 || px >= W || py >= H)
                    continue;
                if (frame[(size_t)py * W + (size_t)px] != core)
                    missing++;
            }
        }
        char what[96];
        snprintf(what, sizeof(what), "%s: every segment pixel is core white",
                 grid_mode_name((GridMode)m));
        check(missing == 0, what);
    }

    /* Drawing twice must give the same picture: the overlay is redrawn on
     * every mode change, and a non-idempotent painter would smear. */
    GridLayout l;
    memset(&l, 0, sizeof(l));
    check(grid_layout_build(GRID_MODE_DIAGONAL, W, H, &l) == 1, "diagonal builds");
    static uint16_t a[W * H], b[W * H];
    memset(a, 0, sizeof(a));
    memset(b, 0, sizeof(b));
    grid_paint(a, W, H, &l);
    grid_paint(b, W, H, &l);
    check(memcmp(a, b, sizeof(a)) == 0, "painting twice gives the same frame");

    /* A guide must not fill the frame: it is an overlay, not a veil. */
    int lit = 0;
    for (int i = 0; i < W * H; ++i)
        if (a[i])
            lit++;
    check(lit > 0, "diagonal guide is visible");
    check(lit < (W * H) / 2, "diagonal guide leaves most of the frame clear");
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    t1_grid_coord_rounds_to_nearest();
    t2_thirds_are_symmetric();
    t3_golden_is_symmetric_and_distinct();
    t4_diagonals_span_corners();
    t5_square_and_letterbox();
    t6_center_cross();
    t7_degenerate_input_is_refused();
    t8_every_mode_stays_inside();
    t9_mode_names_and_clamping();
    t10_modes_are_distinct();
    t11_pack_matches_sigma_layout();
    t12_painter_never_writes_outside();
    t13_painter_is_complete();
    printf("\n%d passed, %d failed\n", g_checks - g_failed, g_failed);
    return g_failed ? 1 : 0;
}
