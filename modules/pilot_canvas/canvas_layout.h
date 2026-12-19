#ifndef PILOT_CANVAS_LAYOUT_H
#define PILOT_CANVAS_LAYOUT_H

#include "pilot_canvas_internal.h"

typedef struct {
    PilotPanel *panel;
    const PilotPanelDesc *desc;
    int x, y;
    int has_x, has_y;
} CanvasLayoutPanel;

void canvas_layout_parse(char *text, CanvasLayoutPanel *panels, size_t count);
size_t canvas_layout_format(char *text, size_t cap, const CanvasLayoutPanel *panels, size_t count);

/* Bridge to the panel registry. Widget callbacks run outside the registry lock. */
void canvas_panel_load_layout(char *text);
size_t canvas_panel_save_layout(char *text, size_t cap);

#endif
