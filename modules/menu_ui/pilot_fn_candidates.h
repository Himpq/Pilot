/* SPDX-License-Identifier: MIT */
#ifndef PILOT_FN_CANDIDATES_H
#define PILOT_FN_CANDIDATES_H

#include "pilot_fn.h"

/* The target header supplies IDs for the filtered native list.
 * Keep stock rows intact. A Sony ID alone cannot identify a Pilot choice. */
typedef struct {
    uint32_t id, page;
} PilotFnRow;

typedef struct {
    uint32_t title, group, count;
    PilotFnRow rows[23];
} PilotFnGroup;

_Static_assert(sizeof(PilotFnGroup) == 0xc4, "Fn group layout");

typedef struct {
    uint32_t state_id; /* Sony state lookup only, never assignment. */
    uint32_t binding;  /* Temporary handle for Pilot dispatch. */
} PilotFnCandidate;

typedef struct {
    uint32_t count;
    PilotFnGroup groups[14];
} PilotFnTab;

typedef struct {
    uint32_t pages, count;
    PilotFnTab tabs[8];
    uint32_t tab_ids[8];
} PilotFnList;

_Static_assert(sizeof(PilotFnTab) == 0xabc, "Fn tab layout");
_Static_assert(offsetof(PilotFnList, tab_ids) == 0x55e8, "Fn tab IDs");

static inline int pilot_fn_is_operation(const PilotFnGroup *g)
{
    return g && g->title == PILOT_FN_OPERATION_TITLE && g->group == PILOT_FN_OPERATION;
}

/* Freeze the row order for both the controller and view until the next
 * slot opens. A disabled module must not shift confirmation to another ID. */
typedef struct {
    uint32_t mode, count;
    uint8_t ids[PILOT_FN_PAGE_ROWS];
} PilotFnRows;

static inline int pilot_fn_matches(const PilotFnGroup *g, const PilotFnRows *rows)
{
    if (!pilot_fn_is_operation(g) || !rows || !rows->count ||
        g->count > PILOT_FN_PAGE_ROWS || g->count <= rows->count) return 0;
    for (size_t i = g->count - rows->count; i < g->count; ++i)
        if (g->rows[i].id != PILOT_FN_LOOK) return 0;
    return 1;
}

static inline PilotFnGroup *pilot_fn_append_operations(PilotFnList *list, uint32_t mode,
                                                        const PilotFnRows *rows)
{
    if (!list || list->count > 8 ||
        (mode != PILOT_FN_STILL && mode != PILOT_FN_MOVIE)) return NULL;
    int available = 0;
    PilotFnGroup *ops = NULL;
    for (size_t i = 0; i < list->count; ++i) {
        PilotFnTab *tab = &list->tabs[i];
        if (tab->count > 14) return NULL;
        for (size_t j = 0; j < tab->count; ++j) {
            PilotFnGroup *g = &tab->groups[j];
            if (list->tab_ids[i] == PILOT_FN_SETUP && pilot_fn_is_operation(g)) ops = g;
            if (list->tab_ids[i] != PILOT_FN_COLOR_TAB ||
                g->group != PILOT_FN_COLOR || g->count > 23) continue;
            for (size_t k = 0; k < g->count; ++k)
                available |= g->rows[k].id == PILOT_FN_LOOK;
        }
    }
    if (!available || !ops || !ops->count || !rows || rows->mode != mode ||
        !rows->count || rows->count >= PILOT_FN_PAGE_ROWS ||
        ops->count > PILOT_FN_PAGE_ROWS - rows->count || pilot_fn_matches(ops, rows)) return NULL;
    /* Borrow Creative Look only when it is selectable in this mode.
     * Its presence in the user's configured Fn slots is irrelevant. */
    PilotFnRow look = {PILOT_FN_LOOK, ops->rows[0].page};
    for (size_t i = 0; i < rows->count; ++i) ops->rows[ops->count++] = look;
    return ops;
}

static inline int pilot_fn_candidate(const PilotFnGroup *group, const PilotFnRows *rows,
                                     size_t row, PilotFnCandidate *out)
{
    if (!out || !pilot_fn_matches(group, rows) || row >= group->count ||
        row < group->count - rows->count ||
        (rows->mode != PILOT_FN_STILL && rows->mode != PILOT_FN_MOVIE)) return 0;
    uint32_t id = rows->ids[row - (group->count - rows->count)];
    if (!id || !pilot_fn_valid(id)) return 0;
    *out = (PilotFnCandidate){PILOT_FN_LOOK, id};
    return 1;
}

/* A Pilot selection must never fall through to the Sony setter, even if
 * persistence fails. Stock choices remain owned by the original handler. */
static inline PilotStatus pilot_fn_bind_candidate(PilotFnMap *map, const PilotFileApi *file,
                                                  uint32_t bkid, const PilotFnGroup *group,
                                                  const PilotFnRows *rows, size_t row,
                                                  uint32_t expected_binding, PilotFnKey key)
{
    PilotFnCandidate item;
    uint32_t index = bkid - PILOT_FN_FIRST;
    if (!map || index >= PILOT_FN_COUNT ||
        !rows || rows->mode != (index < PILOT_FN_BANK ? PILOT_FN_STILL : PILOT_FN_MOVIE) ||
        !pilot_fn_candidate(group, rows, row, &item))
        return PILOT_STATUS_INVALID_ARGUMENT;
    if (item.binding == PILOT_FN_STOCK || item.binding != expected_binding)
        return PILOT_STATUS_CONFLICT;
    if (!key.id) return PILOT_STATUS_INVALID_ARGUMENT;
    return pilot_fn_assign(map, file, bkid, key);
}
#endif
