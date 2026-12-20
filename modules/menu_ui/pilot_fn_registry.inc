/* SPDX-License-Identifier: MIT */
_Static_assert(PILOT_MODULE_NAME_CAPACITY == sizeof(((PilotFnKey *)0)->module),
               "Fn keys must fit a complete module filename");
/* A handle remains reserved for the same key while a native page may reference it. */
static size_t g_fn_count;
static struct {
    const PilotRegOptEntry *owner;
    uint8_t local_id;
    PilotUiOption *option;
} g_fn_registry[PILOT_FN_LIMIT];

/* Validate the whole tree before replacing a module's previous bindings. */
static PilotStatus collect_fn_options(PilotUiOption **pending,
                                      PilotUiOption *options, size_t count, unsigned depth)
{
    if (depth > 4 || (!options && count))
        return PILOT_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0; i < count; ++i) {
        PilotUiOption *opt = &options[i];
        if (opt->kind == PILOT_UI_OPT_SUBMENU) {
            PilotStatus st = collect_fn_options(pending, opt->sub_options,
                                                opt->sub_count, depth + 1);
            if (st != PILOT_STATUS_OK) return st;
            continue;
        }
        if ((opt->kind != PILOT_UI_OPT_BOOL && opt->kind != PILOT_UI_OPT_ENUM) || !opt->fn_id)
            continue;
        uint32_t id = opt->fn_id;
        if (!pilot_fn_valid(id) || opt->fn_modes > PILOT_FN_BOTH ||
            (!pilot_fn_supports(opt, 0) && !pilot_fn_supports(opt, 1)))
            return PILOT_STATUS_INVALID_ARGUMENT;
        if (pending[id])
            return PILOT_STATUS_CONFLICT;
        pending[id] = opt;
    }
    return PILOT_STATUS_OK;
}
