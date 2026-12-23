/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#ifndef PILOT_SHARE_UI_H
#define PILOT_SHARE_UI_H
#include "pilot_sigma_playback.h"
#include "catshare/cs_discover.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

_Static_assert(CS_MAX_PEERS <= SIGMA_PB_MAX_ROWS, "peer list exceeds playback capacity");
enum { PS_SCAN = 1, PS_SEND };
static struct {
    pthread_mutex_t lock;
    pthread_cond_t ready;
    atomic_int visible;
    int job, running, changed;
    enum { PS_FAIL_PHOTO, PS_FAIL_DISCOVERY, PS_FAIL_SEND } failure;
    uint32_t uid, total, sent;
    SigmaPbKind kind;
    char path[264], stage[96], result[160];
    CsPeerList peers;
    CsPeer target;
} share = { .lock = PTHREAD_MUTEX_INITIALIZER, .ready = PTHREAD_COND_INITIALIZER };

static void ps_queue_scan(void)
{
    share.job = PS_SCAN;
    share.kind = SIGMA_PB_BUSY;
    share.total = share.sent = 0;
    share.path[0] = 0;
    share.peers.count = 0;
    share.changed = 1;
    pthread_cond_signal(&share.ready);
}

static void ps_enter(uint32_t uid)
{
    pthread_mutex_lock(&share.lock);
    share.visible = 1;
    share.uid = uid;
    if (!share.running && !share.job) ps_queue_scan();
    pthread_mutex_unlock(&share.lock);
}

static void ps_leave(void)
{
    pthread_mutex_lock(&share.lock);
    share.visible = 0;
    if (share.job == PS_SCAN) share.job = 0;
    pthread_mutex_unlock(&share.lock);
}

static void ps_activate(int i)
{
    pthread_mutex_lock(&share.lock);
    if (share.visible && !share.running && !share.job && (share.kind == SIGMA_PB_LIST || share.kind == SIGMA_PB_RETRY ||
         (share.kind == SIGMA_PB_ERROR && share.failure == PS_FAIL_DISCOVERY))) {
        if (i == -1 && (!share.peers.count || share.kind != SIGMA_PB_LIST)) ps_queue_scan();
        else if (share.kind == SIGMA_PB_LIST && i >= 0 && (unsigned)i < share.peers.count) {
            share.target = share.peers.peers[i];
            share.kind = SIGMA_PB_PROGRESS;
            share.sent = 0;
            snprintf(share.stage, sizeof(share.stage), "Connecting BLE...");
            share.changed = 1;
            share.job = PS_SEND;
            pthread_cond_signal(&share.ready);
        }
    }
    pthread_mutex_unlock(&share.lock);
}

static int ps_snapshot(SigmaPbView *v, int force, int zh)
{
    pthread_mutex_lock(&share.lock);
    if (!force && !share.changed) {
        pthread_mutex_unlock(&share.lock);
        return 0;
    }
    share.changed = 0;
    memset(v, 0, sizeof(*v));
    v->kind = share.kind;
    const char *slash = strrchr(share.path, '/');
    snprintf(v->description, sizeof(v->description), "%.95s", slash ? slash + 1 : share.path);
    if (share.total) snprintf(v->meta, sizeof(v->meta), "%.1f MB", share.total / 1048576.0);
    const char *title = "", *detail = "", *hint = zh ? "MENU  返回" : "MENU  Back";
    switch (share.kind) {
    case SIGMA_PB_BUSY:
        title = zh ? "正在搜索附近设备" : "Scanning...";
        detail = zh ? "请在手机上开启互传" : "Enable sharing on your phone";
        break;
    case SIGMA_PB_RETRY: /* generated in the snapshot, not stored internally */
    case SIGMA_PB_LIST:
        v->count = (int)share.peers.count;
        title = zh ? "未找到设备" : "No device found";
        detail = zh ? "请在手机上开启互传" : "Enable Mi Share or Quick Share";
        hint = v->count ? (zh ? "确定  发送    MENU  返回" : "OK  Send    MENU  Back")
                        : (zh ? "确定  重新搜索    MENU  返回" : "OK  Rescan    MENU  Back");
        for (int i = 0; i < v->count; ++i) {
            const CsPeer *p = &share.peers.peers[i];
            SigmaPbRow *row = &v->rows[i];
            snprintf(row->label, sizeof(row->label), "%s", p->name);
            snprintf(row->detail, sizeof(row->detail), "%02X:%02X", p->addr[4], p->addr[5]);
            snprintf(row->value, sizeof(row->value), "%d dBm", (int)p->rssi);
        }
        break;
    case SIGMA_PB_PROGRESS:
        v->completed = share.sent;
        v->total = share.total;
        title = share.target.name;
        detail = share.stage;
        if (zh) {
            if (!strcmp(detail, "Connecting BLE...")) detail = "正在连接蓝牙";
            else if (!strcmp(detail, "Retrying BLE...")) detail = "正在重连蓝牙";
            else if (!strcmp(detail, "Starting Wi-Fi P2P...")) detail = "正在建立 Wi-Fi 直连";
            else if (!strcmp(detail, "Waiting for phone...")) detail = "等待手机接收";
            else if (!strcmp(detail, "Sending...")) detail = "正在发送";
        }
        hint = zh ? "MENU  后台发送" : "MENU  Send in background";
        break;
    case SIGMA_PB_DONE:
        title = zh ? "发送成功" : "Sent";
        detail = share.result;
        break;
    case SIGMA_PB_ERROR:
        if (share.failure == PS_FAIL_PHOTO)
            title = zh ? "无法读取照片" : "Cannot read photo";
        else if (share.failure == PS_FAIL_DISCOVERY)
            title = zh ? "搜索设备失败" : "Device scan failed";
        else
            title = zh ? "发送失败" : "Send failed";
        detail = share.result;
        break;
    }
    if ((share.kind == SIGMA_PB_LIST && !share.peers.count) ||
        (share.kind == SIGMA_PB_ERROR && share.failure == PS_FAIL_DISCOVERY)) {
        v->kind = SIGMA_PB_RETRY;
        hint = "";
    } else if (share.kind == SIGMA_PB_DONE) {
        hint = "";
    } else if (share.kind == SIGMA_PB_ERROR) {
        hint = zh ? "左键返回" : "Left to go back";
    }
    snprintf(v->headline, sizeof(v->headline), "%s", title);
    snprintf(v->detail, sizeof(v->detail), "%s", detail);
    snprintf(v->hint, sizeof(v->hint), "%s", hint);
    pthread_mutex_unlock(&share.lock);
    return 1;
}

static const SigmaPbTool ps_tool = {
    sizeof(SigmaPbTool), "pilot_share", "Pilot Share",
    ps_enter, ps_leave, ps_snapshot, ps_activate
};
#endif
