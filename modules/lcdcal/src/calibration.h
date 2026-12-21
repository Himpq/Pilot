// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

enum { TEMP, TINT, SAT, CONTRAST, GAMMA, RED, GREEN, BLUE, PARAMS };
typedef struct {
    uint16_t matrix[9], curve[3][49];
} Calibration;

// Q9 unity is loaded by CP 0xbb366e. The output functions mask to 11 bits.
// RGB order and column-major layout are provisional until measured on LCD.
static int coefficient(uint16_t raw)
{
    return ((raw & 2047) ^ 1024) - 1024;
}

static int valid_base(const Calibration *base)
{
    for (int i = 0; i < 9; i++) {
        int n = coefficient(base->matrix[i]);
        if (base->matrix[i] > 2047 && base->matrix[i] != (uint16_t)n) return 0;
        if (i % 4 == 0 && n < 128) return 0;
    }
    for (int c = 0; c < 3; c++) {
        const uint16_t *v = base->curve[c];
        if (v[0] > 512 || v[48] < 768 || v[48] > 2047) return 0;
        for (int i = 1; i < 49; i++) if (v[i] < v[i-1]) return 0;
    }
    return 1;
}

static int compose(const Calibration *base, const int p[PARAMS], Calibration *out)
{
    if (!valid_base(base)) return 0;
    for (int i = 0; i < PARAMS; i++) if (p[i] < -7 || p[i] > 7) return 0;
    *out = *base;
    if (p[TEMP] || p[TINT] || p[SAT] || p[RED] || p[GREEN] || p[BLUE]) {
        const double y[] = {.299, .587, .114};
        double gain[] = {1 + .020*p[TEMP] + .01*p[TINT],
                         1 - .020*p[TINT], 1 - .020*p[TEMP] + .01*p[TINT]};
        double norm = gain[0]*y[0] + gain[1]*y[1] + gain[2]*y[2];
        double sat = 1 + .05*p[SAT];
        for (int r = 0; r < 3; r++) {
            gain[r] *= (1 + .020*p[RED+r]) / norm;
            for (int c = 0; c < 3; c++) {
                double v = 0;
                for (int k = 0; k < 3; k++)
                    v += ((k == r ? sat : 0) + (1-sat)*y[k]) *
                         coefficient(base->matrix[3*c+k]);
                int q = (int)round(gain[r]*v);
                if (q < -1024 || q > 1023) return 0;
                out->matrix[3*c+r] = (uint16_t)(q & 2047);
            }
        }
    }
    if (p[GAMMA] || p[CONTRAST]) {
        double exponent = exp2(-.05*p[GAMMA]);
        for (int c = 0; c < 3; c++) {
            const uint16_t *v = base->curve[c];
            double span = v[48] - v[0];
            for (int i = 1; i < 48; i++) {
                double x = pow((v[i]-v[0])/span, exponent);
                x += .12*p[CONTRAST]*(x-.5)*x*(1-x);
                out->curve[c][i] = v[0] + (uint16_t)round(span*x);
            }
        }
    }
    return valid_base(out);
}
