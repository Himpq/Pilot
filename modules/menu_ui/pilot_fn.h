/* SPDX-License-Identifier: MIT */
#ifndef PILOT_FN_H
#define PILOT_FN_H

#include "pilot_ui_fn.h"
#include <string.h>

/* Temporary native row handles never go on the card. */
enum { PILOT_FN_STOCK = 0, PILOT_FN_LIMIT = 255 };
enum { PILOT_FN_FIRST = 0x443, PILOT_FN_BANK = 12, PILOT_FN_COUNT = 24 };
#define PILOT_FN_FILE "fn-v2.bin"
#define PILOT_FN_LEGACY_FILE "fn-v1.bin"

typedef struct {
    char module[65];
    uint8_t id;
} PilotFnKey;

typedef struct {
    PilotFnKey slots[PILOT_FN_COUNT];
} PilotFnMap;

_Static_assert(sizeof(PilotFnMap) == 66 * PILOT_FN_COUNT, "Fn v2 file layout");

static inline int pilot_fn_valid(uint32_t id)
{
    return id < PILOT_FN_LIMIT;
}

static inline int pilot_fn_key_valid(const PilotFnKey *key)
{
    return pilot_fn_valid(key->id) && memchr(key->module, 0, sizeof(key->module)) &&
           !!key->module[0] == !!key->id;
}

static inline int pilot_fn_same(const PilotFnKey *a, const PilotFnKey *b)
{
    return a->id == b->id && !strcmp(a->module, b->module);
}

static inline PilotStatus pilot_fn_load(PilotFnMap *map, const PilotFileApi *file)
{
    *map = (PilotFnMap){0};
    if (!file || !file->read_bytes)
        return PILOT_STATUS_UNSUPPORTED;
    PilotFnMap next = {0};
    size_t n = 0;
    PilotStatus st = file->read_bytes(file, PILOT_FN_FILE, &next, sizeof(next), &n);
    if (st == PILOT_STATUS_NOT_FOUND) {
        /* Only the original five exports have a known v1 meaning. */
        static const PilotFnKey legacy[] = {
            [5] = {"pilot_utils.so", 1}, [6] = {"pilot_utils.so", 2},
            [7] = {"pilot_menu_ui.so", 1}, [8] = {"pilot_canvas.so", 1},
            [9] = {"pilot_video_modes.so", 1},
        };
        uint8_t ids[PILOT_FN_COUNT + 1];
        st = file->read_bytes(file, PILOT_FN_LEGACY_FILE, ids, sizeof(ids), &n);
        if (st != PILOT_STATUS_OK) return st;
        if (n != PILOT_FN_COUNT) return PILOT_STATUS_RANGE;
        for (size_t i = 0; i < n; ++i) {
            if (!ids[i]) continue;
            if (ids[i] >= sizeof(legacy) / sizeof(legacy[0]) || !legacy[ids[i]].id)
                return PILOT_STATUS_INVALID_ARGUMENT;
            next.slots[i] = legacy[ids[i]];
        }
    } else {
        if (st != PILOT_STATUS_OK) return st;
        if (n != sizeof(next)) return PILOT_STATUS_RANGE;
    }
    for (size_t i = 0; i < PILOT_FN_COUNT; ++i) {
        if (!pilot_fn_key_valid(&next.slots[i])) return PILOT_STATUS_INVALID_ARGUMENT;
        if (!next.slots[i].id) continue;
        for (size_t j = i - i % PILOT_FN_BANK; j < i; ++j)
            if (pilot_fn_same(&next.slots[i], &next.slots[j])) return PILOT_STATUS_CONFLICT;
    }
    *map = next;
    return PILOT_STATUS_OK;
}

/* Assign, clear, or move an existing binding within one shooting mode.
 * The Sony setting beneath a binding is left intact. */
static inline PilotStatus pilot_fn_assign(PilotFnMap *map, const PilotFileApi *file,
                                          uint32_t bkid, PilotFnKey key)
{
    uint32_t index = bkid - PILOT_FN_FIRST;
    if (index >= PILOT_FN_COUNT || !pilot_fn_key_valid(&key))
        return PILOT_STATUS_INVALID_ARGUMENT;
    if (!file || !file->write_bytes)
        return PILOT_STATUS_UNSUPPORTED;
    PilotFnMap next = *map;
    if (key.id) {
        size_t first = index / PILOT_FN_BANK * PILOT_FN_BANK;
        for (size_t i = first; i < first + PILOT_FN_BANK; ++i)
            if (pilot_fn_same(&next.slots[i], &key))
                next.slots[i] = map->slots[index];
    }
    next.slots[index] = key;
    if (!memcmp(next.slots, map->slots, sizeof(next.slots)))
        return PILOT_STATUS_OK;
    PilotStatus st = file->write_bytes(file, PILOT_FN_FILE, next.slots, sizeof(next.slots));
    if (st == PILOT_STATUS_OK)
        *map = next;
    return st;
}

static inline int pilot_fn_supports(const PilotUiOption *opt, unsigned bank)
{
    if (!opt || bank > 1 || (opt->kind != PILOT_UI_OPT_BOOL && opt->kind != PILOT_UI_OPT_ENUM))
        return 0;
    if (!opt->fn_id || (opt->fn_modes && !(opt->fn_modes & (1u << bank)))) return 0;
    if (!opt->on_change || !opt->label) return 0;
    return opt->kind == PILOT_UI_OPT_BOOL ||
        (opt->kind == PILOT_UI_OPT_ENUM && opt->choices && opt->choice_count &&
         opt->choice_count <= 16);
}

enum { PILOT_FN_CAPTION_MAX = 8 };

/* Allow full single words. Keep the established two-word abbreviations. Ignore trailing
 * parenthesized details and prefer CamelCase initials for long words. */
static inline size_t pilot_fn_words(char out[PILOT_FN_CAPTION_MAX + 1], const char *name)
{
    char words[2][PILOT_FN_CAPTION_MAX];
    char initials[2] = {0};
    size_t len[2] = {0};
    const unsigned char *s = (const unsigned char *)name;
    for (size_t i = 0; i < 2 && *s && *s != '('; ) {
        if (*s == ' ' || *s == '\t') { ++s; continue; }
        char initial = 0;
        unsigned char prev = 0;
        while (*s && *s != '(' && *s != ' ' && *s != '\t') {
            unsigned char c = *s++;
            if (prev >= 'a' && prev <= 'z' && c >= 'A' && c <= 'Z' && !initial)
                initial = c;
            int decimal = c == '.' && prev >= '0' && prev <= '9' && *s >= '0' && *s <= '9';
            prev = c;
            if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
            if (len[i] == PILOT_FN_CAPTION_MAX) continue;
            if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || decimal)
                words[i][len[i]++] = c;
        }
        if (!len[i]) continue;
        initials[i] = initial;
        ++i;
    }
    if (len[1]) {
        for (unsigned i = 0; i < 2; ++i) {
            if (initials[i] && len[i] > 2) {
                words[i][1] = initials[i];
                len[i] = 2;
            }
        }
    }
    size_t a = len[0], b = len[1];
    /* Preserve complete resolution names such as 1080p and 5.76K. */
    if (a == 5 && words[0][0] >= '0' && words[0][0] <= '9') b = 0;
    if (b && a + b > 5) {
        if (a > 2) a = 2;
        if (b > 2) b = 2;
    }
    memcpy(out, words[0], a);
    if (b && a + b < 5) out[a++] = ' ';
    memcpy(out + a, words[1], b);
    return a + b;
}

static inline int pilot_fn_caption(char out[PILOT_FN_CAPTION_MAX + 1], const PilotUiOption *opt)
{
    if (!opt || !opt->fn_id) return 0;
    uint32_t value = (uint32_t)opt->value;
    const char *name;
    if (opt->kind == PILOT_UI_OPT_BOOL) name = value ? "ON" : "OFF";
    else if (opt->kind == PILOT_UI_OPT_ENUM && opt->choices && value < opt->choice_count)
        name = opt->choices[value];
    else return 0;
    /* The native grid needs short ASCII captions even for localized choices. */
    if (opt->fn_format == PILOT_FN_FORMAT_LANGUAGE)
        name = value == PILOT_UI_LANG_ZH ? "ZH" : "EN";
    else if (opt->fn_format == PILOT_FN_FORMAT_MONITOR)
        name = value ? "ON" : "OFF";
    if (!name) return 0;
    size_t n = pilot_fn_words(out, name);
    if (!n) {
        out[n++] = '#';
        if (value >= 10) out[n++] = '0' + value / 10 % 10;
        out[n++] = '0' + value % 10;
    }
    out[n] = 0;
    return 1;
}

static inline int pilot_apply_choice(PilotUiOption *opt, uint32_t choice)
{
    if (!opt)
        return 0;
    if (opt->kind == PILOT_UI_OPT_BOOL && choice < 2)
        opt->value = !choice;
    else if (opt->kind == PILOT_UI_OPT_ENUM && choice < opt->choice_count)
        opt->value = (int32_t)choice;
    else
        return 0;
    if (opt->on_change)
        opt->on_change(opt, opt->user);
    return 1;
}
#endif
