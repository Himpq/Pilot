/* SPDX-License-Identifier: MIT */
#include "../../utils/pilot_utils.c"
#include "../targets/a6700.h"
#include "../pilot_fn_candidates.h"
#include <assert.h>

static uint8_t disk[sizeof(PilotFnMap) + 1];
static uint8_t legacy[PILOT_FN_COUNT];
static size_t length;
static int fail_write;
static const char *choices[] = {"Off", "FL2", "FL3", "User"};

static PilotStatus save(const PilotFileApi *file, const char *path,
                        const void *data, size_t size)
{
    assert(file && !strcmp(path, PILOT_FN_FILE) && size == sizeof(PilotFnMap));
    if (fail_write)
        return PILOT_STATUS_IO;
    memcpy(disk, data, size);
    length = size;
    return PILOT_STATUS_OK;
}

static PilotStatus load(const PilotFileApi *file, const char *path,
                        void *data, size_t capacity, size_t *size)
{
    if (!strcmp(path, PILOT_FN_LEGACY_FILE)) {
        assert(capacity >= sizeof(legacy));
        memcpy(data, legacy, sizeof(legacy));
        *size = sizeof(legacy);
        return PILOT_STATUS_OK;
    }
    assert(file && !strcmp(path, PILOT_FN_FILE));
    if (!length) return PILOT_STATUS_NOT_FOUND;
    if (length > capacity) return PILOT_STATUS_RANGE;
    memcpy(data, disk, length);
    *size = length;
    return PILOT_STATUS_OK;
}

size_t fl23_get_choice_count(void)
{
    return sizeof(choices) / sizeof(choices[0]);
}

int main(void)
{
    const PilotFileApi file = { .read_bytes = load, .write_bytes = save };
    PilotFnMap map = {0};
    const PilotFnKey custom5 = {"pilot_utils.so", 1}, custom6 = {"pilot_utils.so", 2};
    const PilotFnKey video = {"pilot_video_modes.so", 1}, stock = {0};
    legacy[0] = 5;
    legacy[1] = 6;
    legacy[2] = 7;
    legacy[3] = 8;
    legacy[12] = 9;
    assert(!pilot_fn_load(&map, &file));
    assert(pilot_fn_same(&map.slots[0], &custom5) && pilot_fn_same(&map.slots[1], &custom6));
    assert(!strcmp(map.slots[2].module, "pilot_menu_ui.so"));
    assert(!strcmp(map.slots[3].module, "pilot_canvas.so"));
    assert(pilot_fn_same(&map.slots[12], &video));
    legacy[0] = 99;
    assert(pilot_fn_load(&map, &file) == PILOT_STATUS_INVALID_ARGUMENT);
    memset(legacy, 0, sizeof(legacy));
    assert(!pilot_fn_load(&map, &file));
    PilotUiOption *opts = g_utils_options;
    const size_t count = sizeof(g_utils_options) / sizeof(g_utils_options[0]);
    for (size_t i = 2; i < count; ++i) {
        opts[i].choices = choices;
        opts[i].choice_count = fl23_get_choice_count();
    }
    PilotFnRows rows = {27, 2, {5, 6}};
    assert(pilot_fn_assign(&map, &file, 0x442, custom5) == PILOT_STATUS_INVALID_ARGUMENT);
    assert(pilot_fn_assign(&map, &file, 0x45b, custom5) == PILOT_STATUS_INVALID_ARGUMENT);
    assert(pilot_fn_assign(&map, &file, 0x443, (PilotFnKey){"bad.so", 255}) == PILOT_STATUS_INVALID_ARGUMENT);
    assert(!length);
    PilotFnGroup group = {0x020061f1, 0x13, 4, {{0x196, 14}, {0x197, 14},
                                                   {0x199, 14}, {0x19e, 14}}};
    PilotFnCandidate item;
    PilotFnList list = {.pages = 14, .count = 2, .tab_ids = {3, PILOT_FN_SETUP}};
    list.tabs[1].count = 1;
    list.tabs[1].groups[0] = (PilotFnGroup){PILOT_FN_OPERATION_TITLE, PILOT_FN_OPERATION, 1, {{0x201, 14}}};
    list.tabs[0].count = 1;
    list.tabs[0].groups[0] = group;
    assert(!pilot_fn_append_operations(&list, 29, &rows));
    list.tabs[0].groups[0].rows[1].id = 0x1f10;
    assert(!pilot_fn_append_operations(&list, 27, &rows));
    list.tabs[0].groups[0] = group;
    assert(pilot_fn_append_operations(&list, 27, &rows));
    assert(list.pages == 14 && list.count == 2 && list.tab_ids[1] == PILOT_FN_SETUP);
    assert(!memcmp(&list.tabs[0].groups[0], &group, sizeof(group)));
    assert(!pilot_fn_append_operations(&list, 27, &rows));
    assert(!pilot_fn_candidate(&group, &rows, 1, &item));
    group = list.tabs[1].groups[0];
    assert(group.count == 3 && group.rows[0].id == 0x201 && group.rows[1].page == 14 && group.rows[2].page == 14);
    assert(!pilot_fn_candidate(&group, NULL, 1, &item));
    assert(!pilot_fn_candidate(&group, &rows, SIZE_MAX, &item));
    assert(!pilot_fn_candidate(&group, &rows, 0, &item));
    assert(pilot_fn_candidate(&group, &rows, 2, &item));
    assert(item.state_id == 0x197 && item.binding == 6);
    assert(pilot_fn_bind_candidate(&map, &file, 0x443, &group, &rows, 2, 5, custom5) == PILOT_STATUS_CONFLICT);
    assert(pilot_fn_bind_candidate(&map, &file, 0x44f, &group, &rows, 1, 5, custom5) == PILOT_STATUS_INVALID_ARGUMENT);
    assert(!length);
    assert(!pilot_fn_bind_candidate(&map, &file, 0x443, &group, &rows, 1, 5, custom5));
    assert(!pilot_fn_bind_candidate(&map, &file, 0x44e, &group, &rows, 2, 6, custom6));
    assert(!pilot_fn_assign(&map, &file, 0x44f, custom5));
    assert(!pilot_fn_assign(&map, &file, 0x45a, custom6));
    assert(!pilot_fn_assign(&map, &file, 0x443, custom6));
    assert(!pilot_fn_load(&map, &file));
    assert(pilot_fn_same(&map.slots[0], &custom6) && pilot_fn_same(&map.slots[11], &custom5));
    assert(pilot_fn_same(&map.slots[12], &custom5) && pilot_fn_same(&map.slots[23], &custom6));
    PilotUiOption *c5 = &opts[2], *c6 = &opts[3];
    assert(c5->fn_id == map.slots[11].id && c6->fn_id == map.slots[0].id);
    assert(pilot_fn_supports(c5, 0) && pilot_fn_supports(c5, 1));
    PilotUiOption movie = *c6;
    movie.fn_id = video.id;
    movie.fn_modes = PILOT_FN_VIDEO_ONLY;
    assert(!pilot_fn_supports(&movie, 0) && pilot_fn_supports(&movie, 1));
    assert(!pilot_fn_assign(&map, &file, 0x450, video));
    assert(!pilot_fn_load(&map, &file) && pilot_fn_same(&map.slots[13], &video) && pilot_fn_same(&map.slots[12], &custom5));
    char caption[PILOT_FN_CAPTION_MAX + 1];
    const char *names[] = {
        "Off", "FL2", "FL3", "Astia", "富士", "Classic Chrome", "  Film   Noir ",
        "2K OpenGate (24-100p)", "6K 420 (24/50p)", "1080p (6K OS)",
        "4K OpenGate (24/25/50p)", "5.76K OpenGate (24p/25p)", "AB CD", "  ", "Format", "FocusMap"
    };
    PilotUiOption sample = *c5;
    sample.choices = names;
    sample.choice_count = sizeof(names) / sizeof(names[0]);
    const char *expected[] = {
        "OFF", "FL2", "FL3", "ASTIA", "#4", "CLS CHR", "FILM NR",
        "2K OG", "6K 420", "1080P", "4K OG", "5.76K OG", "AB CD", "#13", "FORMAT", "FOCUSMAP"
    };
    assert(sample.choice_count == sizeof(expected) / sizeof(expected[0]));
    for (size_t i = 0; i < sample.choice_count; ++i) {
        sample.value = i;
        assert(pilot_fn_caption(caption, &sample) && !strcmp(caption, expected[i]));
    }
    static const struct { const char *name, *caption; } cases[] = {
        {"123456789ABC", "12345678"}, {"Nostalgic", "NSTLGC"},
        {"Adventure", "ADVNTR"}, {"Classic Negative", "CLS NEG"},
        {"Nostalgic Negative", "NOS NEG"}, {"Film Simulation", "FILM SIM"},
        {"Soft Skin", "SFT SKIN"}, {"Velvia", "VELVIA"}, {"4K 60p", "4K 60P"},
        {"White Balance", "WB"}, {"Dynamic Range", "DR"}, {"4K Open Gate", "4K OG"},
        {"Focus Mapping", "FCS MPPN"}, {"A B C D E F G H I", "ABCDEFGH"},
    };
    sample.value = 0;
    sample.choice_count = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        sample.choices = &cases[i].name;
        assert(pilot_fn_caption(caption, &sample) && !strcmp(caption, cases[i].caption));
    }
    sample.choices = names;
    sample.choice_count = sizeof(names) / sizeof(names[0]);
    sample.fn_format = PILOT_FN_FORMAT_LANGUAGE;
    sample.value = PILOT_UI_LANG_ZH;
    assert(pilot_fn_caption(caption, &sample) && !strcmp(caption, "ZH"));
    sample.fn_format = PILOT_FN_FORMAT_MONITOR;
    assert(pilot_fn_caption(caption, &sample) && !strcmp(caption, "ON"));
    sample.value = 0;
    assert(pilot_fn_caption(caption, &sample) && !strcmp(caption, "OFF"));
    sample.value = -1;
    assert(!pilot_fn_caption(caption, &sample));
    assert(!pilot_fn_caption(caption, NULL));
    assert(pilot_apply_choice(c5, 1) && pilot_apply_choice(c6, 2));
    assert(g_desired.c5_look == 1 && g_desired.c6_look == 2);
    assert(pilot_fn_caption(caption, c6) && !strcmp(caption, "FL3"));
    assert(pilot_apply_choice(c6, 3) && !pilot_apply_choice(c6, 4));
    assert(g_desired.c5_look == 1 && g_desired.c6_look == 3);
    fail_write = 1;
    assert(pilot_fn_assign(&map, &file, 0x443, stock) == PILOT_STATUS_IO && pilot_fn_same(&map.slots[0], &custom6));
    fail_write = 0;
    assert(!pilot_fn_assign(&map, &file, 0x443, stock));
    assert(!pilot_fn_load(&map, &file) && !map.slots[0].id && pilot_fn_same(&map.slots[23], &custom6));
    memcpy(disk, &custom5, sizeof(custom5));
    assert(pilot_fn_load(&map, &file) == PILOT_STATUS_CONFLICT);
    memset(disk, 0xff, sizeof(custom5));
    assert(pilot_fn_load(&map, &file) == PILOT_STATUS_INVALID_ARGUMENT);
    ++length;
    assert(pilot_fn_load(&map, &file) == PILOT_STATUS_RANGE && !map.slots[23].id);
    return 0;
}
