#ifndef SIGMA_FONT_AA_H
#define SIGMA_FONT_AA_H

#include <stdint.h>

typedef struct {
    uint32_t cp;
    uint8_t  w;
    uint8_t  h;
    int8_t   xoff;
    int8_t   yoff;
    uint8_t  adv;
    uint32_t offset;
} SigmaAaGlyph;

typedef struct {
    uint8_t             size;
    uint8_t             ascent;
    uint8_t             descent;
    uint16_t            glyph_count;
    const SigmaAaGlyph *glyphs; /* sorted ascending by cp */
    const uint8_t      *data;
} SigmaAaFont;

typedef struct {
    uint8_t        w;
    uint8_t        h;
    const uint8_t *data;
} SigmaAaIcon;

extern const SigmaAaFont g_sigma_font_28;
extern const SigmaAaFont g_sigma_font_24;
extern const SigmaAaFont g_sigma_font_18;
extern const SigmaAaFont g_sigma_font_12b;

extern const SigmaAaIcon g_sigma_icon_shoot;
extern const SigmaAaIcon g_sigma_icon_record;
extern const SigmaAaIcon g_sigma_icon_color;
extern const SigmaAaIcon g_sigma_icon_pilot;
extern const SigmaAaIcon g_sigma_icon_system;

#endif /* SIGMA_FONT_AA_H */
