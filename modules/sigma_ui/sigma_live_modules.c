/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE

#include "sigma_live_ui.h"
#include "sigma_i18n.h"
#include "sigma_font.h"

#include <ctype.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FSYS_OPEN_READ   1
#define FSYS_OPEN_CREATE 0xE

#define MOD_MGR_MAX_ITEMS    32
#define MOD_MGR_VISIBLE_ROWS 8
#define MOD_MGR_BOOT_TSV     "/tmp_wbshd/pilot/boot-modules.tsv"

#define COL_CARD_BG     0xFF111111u
#define COL_CARD_BORDER 0xFF222222u
#define COL_ROW_SEL     0xFF112233u
#define COL_ACCENT_RGB  0x2288CCu
#define COL_GOOD_RGB    0x22AA66u
#define COL_WARN_RGB    0xDDAA22u
#define COL_BAD_RGB     0xCC3333u
#define COL_TEXT_HI     0xEEF4F8u
#define COL_TEXT_MID    0xBBCCD4u
#define COL_TEXT_SUB    0x8899AAu
#define COL_TEXT_DIM    0x556677u

typedef int (*FsysOpenFn)(const char *path, void **handle_out, int flags);
typedef int (*FsysReadFn)(void *handle, void *buf, size_t len);
typedef int (*FsysWriteFn)(void *handle, const void *buf, size_t len);
typedef int (*FsysFlushFn)(void *handle);
typedef int (*FsysCloseFn)(void *handle);

typedef struct {
    char     name[65];
    int      enabled;
    int      has_timing;
    uint32_t stage_ms;
    uint32_t dlopen_ms;
    uint32_t init_ms;
    uint32_t total_ms;
} ModMgrItem;

typedef struct {
    const PilotApi *api;
    pthread_mutex_t lock;
    ModMgrItem      items[MOD_MGR_MAX_ITEMS];
    int             count;
    int             selected;
    int             scroll;
    int             drag_accum_y;
    int             has_summary;
    uint32_t        mount_ms;
    uint32_t        stage_ms;
    uint32_t        load_ms;
    uint32_t        total_ms;
    int             dirty;
    int             modified;
    char            status_msg[96];
    uint32_t        status_col;
} ModMgrState;

static ModMgrState g_mgr = {
    .lock       = PTHREAD_MUTEX_INITIALIZER,
    .status_col = COL_TEXT_SUB,
};

static int resolve_manifest_path(char *out, size_t cap)
{
    char dir[128] = "";
    if (g_mgr.api && g_mgr.api->get_module_dir &&
        g_mgr.api->get_module_dir("pilot_sigma_ui", dir, sizeof(dir)) == PILOT_STATUS_OK &&
        isalpha((unsigned char)dir[0]) && dir[1] == ':') {
        snprintf(out, cap, "%c:/pilot/modules.json", dir[0]);
        return 1;
    }
    return 0;
}

static int fsys_read_manifest(const char *path, char *buf, size_t cap, size_t *len_out)
{
    if (len_out) *len_out = 0;
    if (g_mgr.api && g_mgr.api->file && g_mgr.api->file->read_bytes) {
        size_t n = 0;
        if (g_mgr.api->file->read_bytes(g_mgr.api->file, "/pilot/modules.json",
                                        buf, cap - 1u, &n) == PILOT_STATUS_OK) {
            buf[n] = '\0';
            if (len_out) *len_out = n;
            return 1;
        }
    }

    union { void *p; FsysOpenFn f; } s_open  = { dlsym(RTLD_DEFAULT, "Fsys_Open") };
    union { void *p; FsysReadFn f; } s_read  = { dlsym(RTLD_DEFAULT, "Fsys_Read") };
    union { void *p; FsysCloseFn f; } s_close = { dlsym(RTLD_DEFAULT, "Fsys_Close") };
    if (!s_open.f || !s_read.f || !s_close.f || !path || !path[0])
        return 0;

    void *h = NULL;
    if (s_open.f(path, &h, FSYS_OPEN_READ) != 0 || !h)
        return 0;

    size_t total = 0;
    while (total + 1u < cap) {
        int r = s_read.f(h, buf + total, cap - 1u - total);
        if (r <= 0) break;
        total += (size_t)r;
    }
    (void)s_close.f(h);
    buf[total] = '\0';
    if (len_out) *len_out = total;
    return total > 0;
}

static int fsys_write_manifest(const char *path, const char *data, size_t len)
{
    union { void *p; FsysOpenFn f; } s_open   = { dlsym(RTLD_DEFAULT, "Fsys_Open") };
    union { void *p; FsysWriteFn f; } s_write = { dlsym(RTLD_DEFAULT, "Fsys_Write") };
    union { void *p; FsysFlushFn f; } s_flush = { dlsym(RTLD_DEFAULT, "Fsys_Flush") };
    union { void *p; FsysCloseFn f; } s_close = { dlsym(RTLD_DEFAULT, "Fsys_Close") };
    if (!s_open.f || !s_write.f || !s_flush.f || !s_close.f || !path || !path[0])
        return 0;

    void *h = NULL;
    if (s_open.f(path, &h, FSYS_OPEN_CREATE) != 0 || !h)
        return 0;

    size_t written = 0;
    int ok = 1;
    while (written < len) {
        int w = s_write.f(h, data + written, len - written);
        if (w <= 0) {
            ok = 0;
            break;
        }
        written += (size_t)w;
    }
    if (ok && s_flush.f(h) != 0) ok = 0;
    if (s_close.f(h) != 0) ok = 0;
    return ok;
}

typedef struct {
    const char *p;
    const char *end;
} JsonCur;

static void jskip(JsonCur *j)
{
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\r' || *j->p == '\n'))
        ++j->p;
}

static int jexpect(JsonCur *j, char c)
{
    jskip(j);
    if (j->p >= j->end || *j->p != c) return 0;
    ++j->p;
    return 1;
}

static int jstr(JsonCur *j, char *out, size_t cap)
{
    if (!jexpect(j, '"')) return 0;
    size_t n = 0;
    while (j->p < j->end && *j->p != '"') {
        unsigned char ch = (unsigned char)*j->p++;
        if (ch < 0x20 || ch == '\\' || n + 1u >= cap) return 0;
        out[n++] = (char)ch;
    }
    if (j->p >= j->end || *j->p++ != '"') return 0;
    out[n] = '\0';
    return 1;
}

static int jbool(JsonCur *j, int *out)
{
    jskip(j);
    if (j->end - j->p >= 4 && memcmp(j->p, "true", 4) == 0) {
        j->p += 4;
        *out = 1;
        return 1;
    }
    if (j->end - j->p >= 5 && memcmp(j->p, "false", 5) == 0) {
        j->p += 5;
        *out = 0;
        return 1;
    }
    return 0;
}

static int jskip_val(JsonCur *j)
{
    jskip(j);
    if (j->p >= j->end) return 0;
    if (*j->p == '"') {
        char tmp[128];
        return jstr(j, tmp, sizeof(tmp));
    }
    int b = 0;
    if (jbool(j, &b)) return 1;
    if (j->end - j->p >= 4 && memcmp(j->p, "null", 4) == 0) {
        j->p += 4;
        return 1;
    }
    while (j->p < j->end && *j->p != ',' && *j->p != '}' && *j->p != ']')
        ++j->p;
    return 1;
}

static void add_item_locked(const char *name, int enabled)
{
    if (!name || !name[0] || g_mgr.count >= MOD_MGR_MAX_ITEMS) return;
    for (int i = 0; i < g_mgr.count; ++i) {
        if (strcmp(g_mgr.items[i].name, name) == 0) return;
    }
    ModMgrItem *it = &g_mgr.items[g_mgr.count++];
    memset(it, 0, sizeof(*it));
    snprintf(it->name, sizeof(it->name), "%s", name);
    it->enabled = enabled ? 1 : 0;
}

static void parse_manifest_locked(const char *buf, size_t len)
{
    JsonCur j = { buf, buf + len };
    char key[32];
    if (!jexpect(&j, '{') || !jstr(&j, key, sizeof(key)) ||
        strcmp(key, "modules") != 0 || !jexpect(&j, ':'))
        return;

    jskip(&j);
    if (j.p >= j.end) return;

    if (*j.p == '[') {
        ++j.p;
        jskip(&j);
        while (j.p < j.end && *j.p != ']') {
            char name[65] = "";
            int enabled = 1;
            if (*j.p == '"') {
                if (!jstr(&j, name, sizeof(name))) break;
            } else if (*j.p == '{') {
                ++j.p;
                jskip(&j);
                while (j.p < j.end && *j.p != '}') {
                    char fk[32];
                    if (!jstr(&j, fk, sizeof(fk)) || !jexpect(&j, ':')) break;
                    if (strcmp(fk, "name") == 0) {
                        if (!jstr(&j, name, sizeof(name))) break;
                    } else if (strcmp(fk, "enabled") == 0) {
                        if (!jbool(&j, &enabled)) break;
                    } else {
                        if (!jskip_val(&j)) break;
                    }
                    jskip(&j);
                    if (j.p < j.end && *j.p == ',') { ++j.p; jskip(&j); }
                }
                if (!jexpect(&j, '}')) break;
            } else {
                break;
            }
            if (name[0]) add_item_locked(name, enabled);
            jskip(&j);
            if (j.p < j.end && *j.p == ',') { ++j.p; jskip(&j); }
        }
    } else if (*j.p == '{') {
        ++j.p;
        jskip(&j);
        while (j.p < j.end && *j.p != '}') {
            char name[65] = "";
            int enabled = 0;
            if (!jstr(&j, name, sizeof(name)) || !jexpect(&j, ':') || !jbool(&j, &enabled))
                break;
            add_item_locked(name, enabled);
            jskip(&j);
            if (j.p < j.end && *j.p == ',') { ++j.p; jskip(&j); }
        }
    }
}

static void load_boot_tsv_locked(void)
{
    FILE *fp = fopen(MOD_MGR_BOOT_TSV, "r");
    if (!fp) return;

    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "# summary ", 10) == 0) {
            unsigned long long m = 0, s = 0, l = 0, t = 0;
            if (sscanf(line + 10, "mount_ms=%llu stage_ms=%llu load_ms=%llu total_ms=%llu",
                       &m, &s, &l, &t) == 4) {
                g_mgr.has_summary = 1;
                g_mgr.mount_ms = (uint32_t)m;
                g_mgr.stage_ms = (uint32_t)s;
                g_mgr.load_ms  = (uint32_t)l;
                g_mgr.total_ms = (uint32_t)t;
            }
            continue;
        }
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\0')
            continue;
        char name[65];
        unsigned st = 0, dl = 0, in = 0, tot = 0;
        if (sscanf(line, "%64[^\t\r\n]\t%u\t%u\t%u\t%u", name, &st, &dl, &in, &tot) == 5) {
            int found = -1;
            for (int i = 0; i < g_mgr.count; ++i) {
                if (strcmp(g_mgr.items[i].name, name) == 0) {
                    found = i;
                    break;
                }
            }
            if (found < 0 && g_mgr.count < MOD_MGR_MAX_ITEMS) {
                found = g_mgr.count;
                add_item_locked(name, 1);
            }
            if (found >= 0) {
                g_mgr.items[found].has_timing = 1;
                g_mgr.items[found].stage_ms  = st;
                g_mgr.items[found].dlopen_ms = dl;
                g_mgr.items[found].init_ms   = in;
                g_mgr.items[found].total_ms  = tot;
            }
        }
    }
    fclose(fp);
}

static void reload_state(void)
{
    char path[96] = "";
    char buf[8192];
    size_t len = 0;
    int has_path = resolve_manifest_path(path, sizeof(path));
    int ok = fsys_read_manifest(has_path ? path : NULL, buf, sizeof(buf), &len);

    pthread_mutex_lock(&g_mgr.lock);
    g_mgr.count = 0;
    g_mgr.has_summary = 0;
    if (ok && len > 0)
        parse_manifest_locked(buf, len);
    load_boot_tsv_locked();
    if (g_mgr.selected >= g_mgr.count)
        g_mgr.selected = g_mgr.count > 0 ? g_mgr.count - 1 : 0;
    if (g_mgr.scroll > g_mgr.selected)
        g_mgr.scroll = g_mgr.selected;
    if (!g_mgr.modified) {
        g_mgr.status_msg[0] = '\0';
        g_mgr.status_col = COL_TEXT_SUB;
    }
    g_mgr.dirty = 1;
    pthread_mutex_unlock(&g_mgr.lock);
}

static int save_manifest_locked(void)
{
    char path[96] = "";
    if (!resolve_manifest_path(path, sizeof(path)))
        return 0;

    char out[8192];
    size_t pos = 0;
    int n = snprintf(out, sizeof(out), "{\n  \"modules\": [\n");
    if (n <= 0 || (size_t)n >= sizeof(out)) return 0;
    pos = (size_t)n;

    for (int i = 0; i < g_mgr.count; ++i) {
        n = snprintf(out + pos, sizeof(out) - pos,
                     "    {\"name\": \"%s\", \"enabled\": %s}%s\n",
                     g_mgr.items[i].name,
                     g_mgr.items[i].enabled ? "true" : "false",
                     (i + 1 < g_mgr.count) ? "," : "");
        if (n <= 0 || pos + (size_t)n >= sizeof(out)) return 0;
        pos += (size_t)n;
    }
    n = snprintf(out + pos, sizeof(out) - pos, "  ]\n}\n");
    if (n <= 0 || pos + (size_t)n >= sizeof(out)) return 0;
    pos += (size_t)n;

    return fsys_write_manifest(path, out, pos);
}

static void toggle_index_locked(int idx)
{
    if (idx < 0 || idx >= g_mgr.count) return;
    if (strcmp(g_mgr.items[idx].name, "pilot_sigma_ui.so") == 0 && g_mgr.items[idx].enabled) {
        snprintf(g_mgr.status_msg, sizeof(g_mgr.status_msg), "%s",
                 sigma_tr("Cannot disable SigmaUI itself", "不可在此关闭 SigmaUI 自身"));
        g_mgr.status_col = COL_WARN_RGB;
        g_mgr.dirty = 1;
        return;
    }
    g_mgr.items[idx].enabled = !g_mgr.items[idx].enabled;
    if (save_manifest_locked()) {
        g_mgr.modified = 1;
        snprintf(g_mgr.status_msg, sizeof(g_mgr.status_msg), "%s",
                 sigma_tr("Saved · Reboot to apply", "已保存 modules.json · 重启生效"));
        g_mgr.status_col = COL_GOOD_RGB;
    } else {
        g_mgr.items[idx].enabled = !g_mgr.items[idx].enabled;
        snprintf(g_mgr.status_msg, sizeof(g_mgr.status_msg), "%s",
                 sigma_tr("Failed to write modules.json", "写入 modules.json 失败"));
        g_mgr.status_col = COL_BAD_RGB;
    }
    g_mgr.dirty = 1;
}

static void adjust_scroll_locked(void)
{
    if (g_mgr.count <= MOD_MGR_VISIBLE_ROWS) {
        g_mgr.scroll = 0;
        return;
    }
    if (g_mgr.selected < g_mgr.scroll)
        g_mgr.scroll = g_mgr.selected;
    else if (g_mgr.selected >= g_mgr.scroll + MOD_MGR_VISIBLE_ROWS)
        g_mgr.scroll = g_mgr.selected - MOD_MGR_VISIBLE_ROWS + 1;
    int max_scroll = g_mgr.count - MOD_MGR_VISIBLE_ROWS;
    if (g_mgr.scroll < 0) g_mgr.scroll = 0;
    if (g_mgr.scroll > max_scroll) g_mgr.scroll = max_scroll;
}

static void mod_mgr_on_enter(void *user)
{
    (void)user;
    reload_state();
}

static void mod_mgr_on_leave(void *user)
{
    (void)user;
}

static int mod_mgr_needs_redraw(void *user)
{
    (void)user;
    pthread_mutex_lock(&g_mgr.lock);
    int d = g_mgr.dirty;
    pthread_mutex_unlock(&g_mgr.lock);
    return d;
}

static void display_short_name(const char *full, char *out, size_t cap)
{
    const char *s = full;
    if (strncmp(s, "pilot_", 6) == 0) s += 6;
    size_t len = strlen(s);
    if (len > 3 && strcmp(s + len - 3, ".so") == 0) len -= 3;
    if (len >= cap) len = cap - 1u;
    memcpy(out, s, len);
    out[len] = '\0';
}

static void mod_mgr_on_render(const SigmaUiDrawCtx *ctx, const SigmaUiDrawOps *draw, void *user)
{
    (void)draw;
    (void)user;
    if (!ctx || !ctx->fb) return;

    ModMgrState snap;
    pthread_mutex_lock(&g_mgr.lock);
    g_mgr.dirty = 0;
    snap = g_mgr;
    pthread_mutex_unlock(&g_mgr.lock);

    uint32_t *fb = ctx->fb;
    int fw = ctx->fb_w;
    int fh = ctx->fb_h;
    int ix = ctx->x + 12;
    int iw = ctx->w - 24;

    /* Row 0: Boot timing summary bar */
    int hdr_y = ctx->y + 8;
    int hdr_h = 38;
    sigma_argb_fill_rect(fb, fw, fh, ix, hdr_y, iw, hdr_h, COL_CARD_BG);
    sigma_argb_stroke_rect(fb, fw, fh, ix, hdr_y, iw, hdr_h, 1, COL_CARD_BORDER);

    int enabled_cnt = 0;
    for (int i = 0; i < snap.count; ++i)
        if (snap.items[i].enabled) ++enabled_cnt;

    char sum[96];
    if (snap.has_summary) {
        snprintf(sum, sizeof(sum),
                 sigma_tr("Boot %.2fs · Mount %.2fs · Load %.2fs",
                          "开机 %.2fs · 挂卡 %.2fs · 加载 %.2fs"),
                 snap.total_ms / 1000.0, snap.mount_ms / 1000.0, snap.load_ms / 1000.0);
    } else {
        snprintf(sum, sizeof(sum), "%s",
                 sigma_tr("Boot timing unavailable", "暂无本次开机耗时数据"));
    }
    sigma_argb_draw_text_aa(fb, fw, fh, ix + 10, hdr_y + 25,
                            sum, &g_sigma_font_18, 0, COL_TEXT_HI);

    char cnt_str[24];
    snprintf(cnt_str, sizeof(cnt_str), "%d/%d ON", enabled_cnt, snap.count);
    int cw = sigma_text_width_aa(cnt_str, &g_sigma_font_18, 0);
    sigma_argb_draw_text_aa(fb, fw, fh, ix + iw - 10 - cw, hdr_y + 25,
                            cnt_str, &g_sigma_font_18, 0, COL_ACCENT_RGB);

    /* Module list area */
    int list_y = hdr_y + hdr_h + 8;
    int row_h  = 39;
    int list_w = iw - (snap.count > MOD_MGR_VISIBLE_ROWS ? 8 : 0);

    if (snap.count == 0) {
        sigma_argb_draw_text_aa(fb, fw, fh, ix + 12, list_y + 40,
                                sigma_tr("No modules found in modules.json",
                                         "未在 modules.json 中找到模块"),
                                &g_sigma_font_18, 0, COL_TEXT_SUB);
    } else {
        int end = snap.scroll + MOD_MGR_VISIBLE_ROWS;
        if (end > snap.count) end = snap.count;

        for (int i = snap.scroll; i < end; ++i) {
            int vis = i - snap.scroll;
            int ry  = list_y + vis * row_h;
            const ModMgrItem *it = &snap.items[i];
            int sel = (i == snap.selected);

            if (sel) {
                sigma_argb_fill_rect(fb, fw, fh, ix, ry, list_w, row_h - 2, COL_ROW_SEL);
                sigma_argb_fill_rect(fb, fw, fh, ix, ry + 3, 4, row_h - 8, 0xFF000000u | COL_ACCENT_RGB);
            } else {
                sigma_argb_fill_rect(fb, fw, fh, ix, ry, list_w, row_h - 2, 0xFF0D0D0Du);
                sigma_argb_fill_rect(fb, fw, fh, ix + 6, ry + row_h - 2, list_w - 12, 1, 0xFF1A1A1Au);
            }

            /* Module short name */
            char short_name[48];
            display_short_name(it->name, short_name, sizeof(short_name));
            uint32_t name_col = it->enabled ? (sel ? 0xFFFFFFu : COL_TEXT_HI) : COL_TEXT_DIM;
            sigma_argb_draw_text_aa(fb, fw, fh, ix + 14, ry + 25,
                                    short_name, &g_sigma_font_18, 0, name_col);

            /* Toggle pill on the right */
            int pill_w = 54, pill_h = 24;
            int pill_x = ix + list_w - pill_w - 8;
            int pill_y = ry + (row_h - 2 - pill_h) / 2;
            uint32_t pill_bg = it->enabled ? 0x1D5C3Bu : 0x262A30u;
            uint32_t pill_fg = it->enabled ? 0xFFFFFFu : COL_TEXT_SUB;
            const char *plbl = it->enabled ? "ON" : "OFF";
            sigma_argb_draw_pill_aa(fb, fw, fh, pill_x, pill_y, pill_w, pill_h, pill_bg);
            int pw = sigma_text_width_aa(plbl, &g_sigma_font_18, 0);
            sigma_argb_draw_text_aa(fb, fw, fh, pill_x + (pill_w - pw) / 2, pill_y + 18,
                                    plbl, &g_sigma_font_18, 0, pill_fg);

            /* Boot timing next to pill */
            char tstr[24];
            uint32_t tcol = COL_TEXT_DIM;
            if (it->has_timing) {
                uint32_t ms = it->total_ms + it->stage_ms;
                snprintf(tstr, sizeof(tstr), "%ums", (unsigned)ms);
                if (ms >= 150u)      tcol = COL_BAD_RGB;
                else if (ms >= 50u)  tcol = COL_WARN_RGB;
                else                 tcol = COL_TEXT_MID;
            } else {
                snprintf(tstr, sizeof(tstr), "--");
            }
            int tw = sigma_text_width_aa(tstr, &g_sigma_font_18, 0);
            sigma_argb_draw_text_aa(fb, fw, fh, pill_x - 12 - tw, ry + 25,
                                    tstr, &g_sigma_font_18, 0, tcol);
        }

        /* Scrollbar */
        if (snap.count > MOD_MGR_VISIBLE_ROWS) {
            int track_h = MOD_MGR_VISIBLE_ROWS * row_h - 4;
            int thumb_h = track_h * MOD_MGR_VISIBLE_ROWS / snap.count;
            if (thumb_h < 20) thumb_h = 20;
            int max_scroll = snap.count - MOD_MGR_VISIBLE_ROWS;
            int thumb_y = list_y + (max_scroll > 0 ? snap.scroll * (track_h - thumb_h) / max_scroll : 0);
            sigma_argb_fill_rect(fb, fw, fh, ix + iw - 4, list_y, 3, track_h, 0xFF1F2429u);
            sigma_argb_fill_rect(fb, fw, fh, ix + iw - 4, thumb_y, 3, thumb_h, 0xFF556677u);
        }
    }

    /* Footer: status message or selected module breakdown */
    int foot_y = ctx->y + ctx->h - 14;
    if (snap.status_msg[0]) {
        sigma_argb_draw_text_aa(fb, fw, fh, ix + 4, foot_y,
                                snap.status_msg, &g_sigma_font_18, 0, snap.status_col);
    } else if (snap.count > 0 && snap.selected >= 0 && snap.selected < snap.count &&
               snap.items[snap.selected].has_timing) {
        const ModMgrItem *it = &snap.items[snap.selected];
        char det[128];
        snprintf(det, sizeof(det),
                 sigma_tr("Stage %ums · dlopen %ums · init %ums   (OK: toggle)",
                          "拷贝 %ums · dlopen %ums · init %ums   (OK 切换)"),
                 (unsigned)it->stage_ms, (unsigned)it->dlopen_ms, (unsigned)it->init_ms);
        sigma_argb_draw_text_aa(fb, fw, fh, ix + 4, foot_y,
                                det, &g_sigma_font_18, 0, COL_TEXT_SUB);
    } else {
        sigma_argb_draw_text_aa(fb, fw, fh, ix + 4, foot_y,
                                sigma_tr("Dial/Up/Down: scroll   OK/Tap: toggle   Left: back",
                                         "拨轮/上下滚动   OK/触屏切换开关   左键返回"),
                                &g_sigma_font_18, 0, COL_TEXT_SUB);
    }
}

static int mod_mgr_on_event(const SigmaUiEvent *ev, void *user)
{
    (void)user;
    if (!ev) return 0;

    pthread_mutex_lock(&g_mgr.lock);
    int handled = 0;

    switch (ev->action) {
    case SIGMA_UI_ACT_UP:
        if (g_mgr.count > 0) {
            g_mgr.selected = (g_mgr.selected > 0) ? (g_mgr.selected - 1) : (g_mgr.count - 1);
            adjust_scroll_locked();
            g_mgr.dirty = 1;
            handled = 1;
        }
        break;
    case SIGMA_UI_ACT_DOWN:
        if (g_mgr.count > 0) {
            g_mgr.selected = (g_mgr.selected + 1 < g_mgr.count) ? (g_mgr.selected + 1) : 0;
            adjust_scroll_locked();
            g_mgr.dirty = 1;
            handled = 1;
        }
        break;
    case SIGMA_UI_ACT_DIAL_NAV:
        if (g_mgr.count > 0 && ev->delta != 0) {
            int next = g_mgr.selected + (ev->delta > 0 ? 1 : -1);
            if (next < 0) next = g_mgr.count - 1;
            if (next >= g_mgr.count) next = 0;
            g_mgr.selected = next;
            adjust_scroll_locked();
            g_mgr.dirty = 1;
            handled = 1;
        }
        break;
    case SIGMA_UI_ACT_OK:
    case SIGMA_UI_ACT_DIAL_VAL:
        if (g_mgr.count > 0) {
            toggle_index_locked(g_mgr.selected);
            handled = 1;
        }
        break;
    case SIGMA_UI_ACT_TOUCH_MOVE: {
        if (g_mgr.count > MOD_MGR_VISIBLE_ROWS && ev->delta != 0) {
            g_mgr.drag_accum_y += ev->delta;
            const int row_h = 39;
            int max_scroll = g_mgr.count - MOD_MGR_VISIBLE_ROWS;
            int moved = 0;
            while (g_mgr.drag_accum_y <= -row_h) {
                g_mgr.drag_accum_y += row_h;
                if (g_mgr.scroll < max_scroll) { ++g_mgr.scroll; moved = 1; }
            }
            while (g_mgr.drag_accum_y >= row_h) {
                g_mgr.drag_accum_y -= row_h;
                if (g_mgr.scroll > 0) { --g_mgr.scroll; moved = 1; }
            }
            if (moved) {
                if (g_mgr.selected < g_mgr.scroll)
                    g_mgr.selected = g_mgr.scroll;
                else if (g_mgr.selected >= g_mgr.scroll + MOD_MGR_VISIBLE_ROWS)
                    g_mgr.selected = g_mgr.scroll + MOD_MGR_VISIBLE_ROWS - 1;
                g_mgr.dirty = 1;
                handled = 1;
            }
        }
        break;
    }
    case SIGMA_UI_ACT_TOUCH_UP: {
        g_mgr.drag_accum_y = 0;
        int list_y = SIGMA_CONTENT_Y + 8 + 38 + 8;
        int row_h  = 39;
        if (ev->x >= SIGMA_CONTENT_X + 12 && ev->x < 640 - 12 &&
            ev->y >= list_y && ev->y < list_y + MOD_MGR_VISIBLE_ROWS * row_h) {
            int idx = g_mgr.scroll + (ev->y - list_y) / row_h;
            if (idx >= 0 && idx < g_mgr.count) {
                g_mgr.selected = idx;
                toggle_index_locked(idx);
                handled = 1;
            }
        }
        break;
    }
    case SIGMA_UI_ACT_LEFT:
    case SIGMA_UI_ACT_BACK:
        handled = 0; /* let SigmaUI host return focus to left rail */
        break;
    default:
        break;
    }

    pthread_mutex_unlock(&g_mgr.lock);
    return handled;
}

static const SigmaUiPageV2 k_module_mgr_page = {
    .struct_size  = sizeof(SigmaUiPageV2),
    .id           = "module_mgr",
    .title        = "Modules",
    .subtitle     = "Boot & Toggle",
    .on_enter     = mod_mgr_on_enter,
    .on_leave     = mod_mgr_on_leave,
    .on_render    = mod_mgr_on_render,
    .on_event     = mod_mgr_on_event,
    .needs_redraw = mod_mgr_needs_redraw,
    .user         = NULL,
};

void sigma_live_modules_init(const PilotApi *api)
{
    pthread_mutex_lock(&g_mgr.lock);
    g_mgr.api = api;
    pthread_mutex_unlock(&g_mgr.lock);
    (void)sigma_ui_register_page_v2(&k_module_mgr_page);
}
