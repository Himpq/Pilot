#include "canvas_layout.h"

#define CANVAS_CFG_FILENAME    "layout.cfg"
#define CANVAS_CFG_DEBOUNCE_MS  250u
#define CANVAS_CFG_CAPACITY    1024u

static pthread_mutex_t g_layout_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_layout_dirty;
static u64 g_layout_save_after_ms;

static int apply_coordinate(CanvasLayoutPanel *panel, const char *key, const char *value)
{
    if (strcmp(key, "x") == 0) {
        panel->x = (int)strtol(value, NULL, 10);
        panel->has_x = 1;
    } else if (strcmp(key, "y") == 0) {
        panel->y = (int)strtol(value, NULL, 10);
        panel->has_y = 1;
    } else {
        return 0;
    }
    return 1;
}

static void apply_setting(CanvasLayoutPanel *panels, size_t count, const char *key, const char *value)
{
    /* Old configurations use bare x/y for the first draggable panel. */
    if (strcmp(key, "x") == 0 || strcmp(key, "y") == 0) {
        for (size_t i = 0; i < count; ++i) {
            if (panels[i].desc->draggable) {
                apply_coordinate(&panels[i], key, value);
                break;
            }
        }
        return;
    }

    for (size_t i = 0; i < count; ++i) {
        CanvasLayoutPanel *p = &panels[i];
        size_t len = strlen(p->desc->id);
        if (strncmp(key, p->desc->id, len) != 0 || key[len] != '.')
            continue;
        const char *sub = key + len + 1;
        if (apply_coordinate(p, sub, value))
            return;
        if (p->desc->on_cfg_load) {
            p->desc->on_cfg_load(p->panel, sub, value);
            return;
        }
        break;
    }

    for (size_t i = 0; i < count; ++i) {
        if (panels[i].desc->on_cfg_load)
            panels[i].desc->on_cfg_load(panels[i].panel, key, value);
    }
}

void canvas_layout_parse(char *text, CanvasLayoutPanel *panels, size_t count)
{
    while (*text) {
        char *line = text;
        while (*text && *text != '\n' && *text != '\r')
            ++text;
        if (*text)
            *text++ = '\0';
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = '\0';
            apply_setting(panels, count, line, eq + 1);
        }
    }
}

size_t canvas_layout_format(char *text, size_t cap, const CanvasLayoutPanel *panels, size_t count)
{
    if (cap == 0)
        return 0;
    text[0] = '\0';

    size_t pos = 0;
    for (size_t i = 0; i < count && cap - pos > 64u; ++i) {
        const CanvasLayoutPanel *p = &panels[i];
        int n = i == 0
            ? snprintf(text + pos, cap - pos, "x=%d\ny=%d\n", p->x, p->y)
            : snprintf(text + pos, cap - pos, "%s.x=%d\n%s.y=%d\n",
                       p->desc->id, p->x, p->desc->id, p->y);
        if (n < 0 || (size_t)n >= cap - pos) {
            text[pos] = '\0';
            break;
        }
        pos += (size_t)n;
        if (p->desc->on_cfg_save && cap - pos > 32u) {
            n = p->desc->on_cfg_save(p->panel, text + pos, cap - pos);
            if (n > 0 && (size_t)n < cap - pos)
                pos += (size_t)n;
            text[pos] = '\0';
        }
    }
    return pos;
}

static void mark_dirty(u64 delay_ms)
{
    u64 now = canvas_now_ms();
    pthread_mutex_lock(&g_layout_lock);
    g_layout_dirty = 1;
    g_layout_save_after_ms = now + delay_ms;
    pthread_mutex_unlock(&g_layout_lock);
}

void canvas_config_mark_dirty(void)
{
    mark_dirty(CANVAS_CFG_DEBOUNCE_MS);
}

void canvas_config_mark_dirty_now(void)
{
    mark_dirty(0);
}

void canvas_config_load(void)
{
    if (!g_api || !g_api->file || !g_api->file->read)
        return;
    char text[CANVAS_CFG_CAPACITY + 1] = {0};
    PilotStatus rc = g_api->file->read(g_api->file, CANVAS_CFG_FILENAME, text, CANVAS_CFG_CAPACITY);
    if (rc != PILOT_STATUS_OK || !text[0]) {
        mlogf("CANVAS_CFG_LOAD default rc=%d", (int)rc);
        return;
    }
    canvas_panel_load_layout(text);
}

void canvas_config_flush_if_dirty(void)
{
    if (!g_api || !g_api->file || !g_api->file->write)
        return;

    u64 now = canvas_now_ms();
    pthread_mutex_lock(&g_layout_lock);
    int should_save = g_layout_dirty && now >= g_layout_save_after_ms;
    if (should_save)
        g_layout_dirty = 0;
    pthread_mutex_unlock(&g_layout_lock);
    if (!should_save)
        return;

    char text[CANVAS_CFG_CAPACITY];
    size_t length = canvas_panel_save_layout(text, sizeof(text));
    PilotStatus rc = g_api->file->write(g_api->file, CANVAS_CFG_FILENAME, text);
    mlogf("CANVAS_CFG_SAVE rc=%d bytes=%u", (int)rc, (unsigned)length);
}
