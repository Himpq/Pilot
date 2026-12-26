/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#ifndef PILOT_SHARE_CS_TRANSFER_H
#define PILOT_SHARE_CS_TRANSFER_H

#include "cs_crypto.h"
#include "cs_p2p.h"
#include <netinet/tcp.h>
#include <openssl/err.h>
#include <openssl/sha.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern unsigned long crc32(unsigned long, const unsigned char *, unsigned);
extern int Fsys_FindFirst(const char *, uint8_t, void *);
extern int Fsys_Open(const char *, void **, int);
extern int Fsys_Read(void *, void *, size_t);
extern int Fsys_Close(void *);

typedef void (*CsProgressFn)(uint32_t sent, uint32_t total, const char *stage, void *user);

typedef struct {
    const CsSession  *session;
    const CsP2pGroup *group;
    char              file_path[264];
    char              file_name[64];
    uint32_t          file_len;
    uint32_t          sent;
    int               ws_phase;
    int               rx_status;
    int               download;
    int               offers, acks, tls_ok, assoc;
    time_t            deadline;
    CsProgressFn      on_progress;
    void             *progress_user;
    uint32_t          last_reported_sent;
    uint64_t          read_us, write_us, crc_us, max_write_us, stream_us, wait_us, tail_us;
    uint64_t          t0_us, assoc_us, dhcp_us, ws_us;
    int               sndbuf;
    int               go_freq;
    char              cipher[40];
    char              tx_rate[24];
} CsTransfer;

static inline uint64_t cs_time_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + ts.tv_nsec / 1000u;
}

static inline int cs_tx(CsTransfer *t, SSL *s, const void *data, int n)
{
    return time(NULL) < t->deadline && SSL_write(s, data, n) == n;
}

static inline int cs_rx(CsTransfer *t, SSL *s, void *data, int n)
{
    for (int i = 0; i < n; ) {
        if (time(NULL) >= t->deadline) return 0;
        int k = SSL_read(s, (char *)data + i, n - i);
        if (k <= 0) return 0;
        i += k;
    }
    return 1;
}

static inline int cs_ws_frame(CsTransfer *t, SSL *s, const char *text)
{
    int n = (int)strlen(text);
    uint8_t h[] = { 0x81, (uint8_t)(n < 126 ? n : 126), (uint8_t)(n >> 8), (uint8_t)n };
    return cs_tx(t, s, h, n < 126 ? 2 : 4) && cs_tx(t, s, text, n);
}

static inline void cs_dhcp_lease(CsTransfer *t)
{
    unsigned char p[1500];
    ssize_t n = recv(t->group->dhcp_fd, p, sizeof(p), 0);
    if (n < 244 || p[0] != 1 || p[1] != 1 || p[2] != 6 ||
        memcmp(p + 236, "\x63\x82\x53\x63", 4)) return;
    int type = 0;
    for (int i = 240; i < n; ) {
        int tag = p[i++];
        if (tag == 255) break;
        if (!tag) continue;
        if (i >= n) return;
        int len = p[i++];
        if (len > n - i) return;
        if (tag == 53 && len == 1) type = p[i];
        i += len;
    }
    if (type != 1 && type != 3) return;
    unsigned char opts[] = {
        53, 1, (unsigned char)(type == 1 ? 2 : 5),
        54, 4, 192, 168, 49, 1,
        51, 4, 0, 0, 1, 44,
        1, 4, 255, 255, 255, 0,
        3, 4, 192, 168, 49, 1,
        6, 4, 192, 168, 49, 1,
        255
    };
    memset(p + 12, 0, 16);
    uint32_t ip = inet_addr(CS_PEER_IP);
    memcpy(p + 16, &ip, 4);
    ip = inet_addr(CS_HOST_IP);
    memcpy(p + 20, &ip, 4);
    memset(p + 44, 0, 192);
    p[0] = 2; p[3] = 0;
    memset(p + 240, 0, 60);
    memcpy(p + 240, opts, sizeof(opts));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(68);
    addr.sin_addr.s_addr = INADDR_BROADCAST;
    if (sendto(t->group->dhcp_fd, p, 300, 0, (struct sockaddr *)&addr, sizeof(addr)) == 300) {
        if (type == 1) ++t->offers;
        else {
            ++t->acks;
            if (!t->dhcp_us && t->t0_us) t->dhcp_us = cs_time_us() - t->t0_us;
        }
    }
}

static inline int cs_ws_read(CsTransfer *t, SSL *s)
{
    unsigned char h[4], mask[4];
    char text[4097];
    if (!cs_rx(t, s, h, 2) || !(h[1] & 128) || (h[0] & 15) == 8) return 0;
    unsigned n = h[1] & 127;
    if (n == 127) return 0;
    if (n == 126) { if (!cs_rx(t, s, h + 2, 2)) return 0; n = h[2] * 256u + h[3]; }
    if (n > 4096 || !cs_rx(t, s, mask, 4) || !cs_rx(t, s, text, (int)n)) return 0;
    for (unsigned i = 0; i < n; ++i) text[i] ^= mask[i % 4];
    text[n] = '\0';
    if ((h[0] & 15) == 9 && n <= 125) {
        unsigned char pong[] = { 0x8a, (unsigned char)n };
        return cs_tx(t, s, pong, 2) && (!n || cs_tx(t, s, text, (int)n));
    }
    if (t->ws_phase == 1 && !strncmp(text, "ack:0:versionNegotiation", 24)) {
        char msg[512];
        snprintf(msg, sizeof(msg),
                 "action:1:sendRequest?{\"taskId\":\"%s\",\"id\":\"%s\",\"senderId\":\"%s\","
                 "\"senderName\":\"Sony A6700\",\"fileName\":\"%s\",\"mimeType\":\"image/jpeg\","
                 "\"fileCount\":1,\"totalSize\":%u}",
                 t->session->task_id, t->session->task_id, t->session->sender_id,
                 t->file_name, t->file_len);
        t->ws_phase = 2;
        if (!t->ws_us && t->t0_us) t->ws_us = cs_time_us() - t->t0_us;
        return cs_ws_frame(t, s, msg);
    }
    if (!strncmp(text, "action:", 7) && strstr(text, ":status?")) {
        char ack[64];
        snprintf(ack, sizeof(ack), "ack:%u:status", (unsigned)strtoul(text + 7, NULL, 10));
        char *tp = strstr(text, "\"type\":");
        if (tp) t->rx_status = atoi(tp + 7);
        return cs_ws_frame(t, s, ack);
    }
    return 1;
}

static inline int cs_ws_upgrade(CsTransfer *t, SSL *s, char *headers)
{
    char *key = strcasestr(headers, "\r\nSec-WebSocket-Key:");
    if (!key) return 0;
    key += 20;
    while (*key == ' ') ++key;
    if (strcspn(key, "\r\n") != 24) return 0;
    char buf[256];
    unsigned char digest[20], answer[32];
    int n = snprintf(buf, sizeof(buf), "%.24s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", key);
    if (!SHA1((unsigned char *)buf, (size_t)n, digest)) return 0;
    EVP_EncodeBlock(answer, digest, 20);
    n = snprintf(buf, sizeof(buf),
                 "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                 "Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", answer);
    t->ws_phase = 1;
    return cs_tx(t, s, buf, n) &&
           cs_ws_frame(t, s, "action:0:versionNegotiation?{\"version\":1,\"versions\":[1]}");
}

static inline void cs_put32(unsigned char *p, uint32_t v) { memcpy(p, &v, 4); }

enum { CS_ZIP_PAYLOAD = 65536 - 5, CS_ZIP_SLOTS = 2 };

typedef struct {
    unsigned char *buf[CS_ZIP_SLOTS];
    unsigned       len[CS_ZIP_SLOTS];
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    int             head, tail, count;
    int             eof, err, abort;
    void           *fp;
    uint32_t        file_len;
    uint32_t        crc;
    uint64_t        read_us, crc_us;
} CsZipPipe;

static void *cs_zip_reader(void *arg)
{
    CsZipPipe *p = (CsZipPipe *)arg;
    uint32_t done = 0;
    while (done < p->file_len) {
        pthread_mutex_lock(&p->mu);
        while (!p->abort && p->count == CS_ZIP_SLOTS)
            pthread_cond_wait(&p->cv, &p->mu);
        if (p->abort) { pthread_mutex_unlock(&p->mu); break; }
        int idx = p->tail;
        pthread_mutex_unlock(&p->mu);

        unsigned want = p->file_len - done;
        if (want > CS_ZIP_PAYLOAD) want = CS_ZIP_PAYLOAD;
        unsigned char *data = p->buf[idx] + 16;
        unsigned char *block = data - 5;
        block[0] = (uint8_t)(done + want == p->file_len);
        block[1] = (uint8_t)want;
        block[2] = (uint8_t)(want >> 8);
        block[3] = (uint8_t)~want;
        block[4] = (uint8_t)((~want) >> 8);

        uint64_t t0 = cs_time_us();
        int n = Fsys_Read(p->fp, data, want);
        uint64_t t1 = cs_time_us();
        p->read_us += t1 - t0;
        if (n != (int)want) {
            pthread_mutex_lock(&p->mu);
            p->err = 1;
            pthread_cond_signal(&p->cv);
            pthread_mutex_unlock(&p->mu);
            break;
        }
        p->crc = (uint32_t)crc32(p->crc, data, (unsigned)n);
        p->crc_us += cs_time_us() - t1;
        p->len[idx] = (unsigned)n;
        done += (unsigned)n;

        pthread_mutex_lock(&p->mu);
        p->tail = (p->tail + 1) % CS_ZIP_SLOTS;
        ++p->count;
        pthread_cond_signal(&p->cv);
        pthread_mutex_unlock(&p->mu);
    }
    pthread_mutex_lock(&p->mu);
    p->eof = 1;
    pthread_cond_signal(&p->cv);
    pthread_mutex_unlock(&p->mu);
    return NULL;
}

static inline int cs_stream_zip(CsTransfer *t, SSL *s)
{
    char name[80], header[256];
    int z = snprintf(name, sizeof(name), "0/%s", t->file_name);
    unsigned char local[30] = { 80,75,3,4,20,0,8,8,8,0,0,0,33,0 };
    unsigned char desc[16] = { 80,75,7,8 };
    unsigned char central[46] = { 80,75,1,2,20,0 };
    unsigned char end[22] = { 80,75,5,6,0,0,0,0,1,0,1,0 };
    local[26] = (unsigned char)z;
    uint32_t blocks = t->file_len / CS_ZIP_PAYLOAD + (t->file_len % CS_ZIP_PAYLOAD != 0);
    uint32_t compressed = t->file_len + 5u * blocks;
    uint32_t cd = 30u + (uint32_t)z + compressed + 16u;
    uint32_t total = cd + 46u + (uint32_t)z + 22u;
    int hn = snprintf(header, sizeof(header),
                      "HTTP/1.1 200 OK\r\nContent-Type: application/zip\r\n"
                      "Content-Length: %u\r\nConnection: close\r\n\r\n", total);
    void *f = NULL;
    if (Fsys_Open(t->file_path, &f, 1) || !f) return 0;

    CsZipPipe pipe;
    memset(&pipe, 0, sizeof(pipe));
    pipe.fp = f;
    pipe.file_len = t->file_len;
    pthread_mutex_init(&pipe.mu, NULL);
    pthread_cond_init(&pipe.cv, NULL);
    pipe.buf[0] = (unsigned char *)malloc(CS_ZIP_PAYLOAD + 16);
    pipe.buf[1] = (unsigned char *)malloc(CS_ZIP_PAYLOAD + 16);

    int ok = pipe.buf[0] && pipe.buf[1] &&
             cs_tx(t, s, header, hn) && cs_tx(t, s, local, 30) && cs_tx(t, s, name, z);
    pthread_t rtid;
    int rstarted = ok && (pthread_create(&rtid, NULL, cs_zip_reader, &pipe) == 0);
    if (!rstarted) ok = 0;

    while (ok && t->sent < t->file_len) {
        pthread_mutex_lock(&pipe.mu);
        while (pipe.count == 0 && !pipe.eof && !pipe.err)
            pthread_cond_wait(&pipe.cv, &pipe.mu);
        if (pipe.count == 0) {
            ok = 0;
            pthread_mutex_unlock(&pipe.mu);
            break;
        }
        int idx = pipe.head;
        unsigned n = pipe.len[idx];
        pthread_mutex_unlock(&pipe.mu);

        uint64_t w0 = cs_time_us();
        ok = cs_tx(t, s, pipe.buf[idx] + 11, (int)(n + 5u));
        uint64_t w_us = cs_time_us() - w0;
        t->write_us += w_us;
        if (w_us > t->max_write_us) t->max_write_us = w_us;

        pthread_mutex_lock(&pipe.mu);
        pipe.head = (pipe.head + 1) % CS_ZIP_SLOTS;
        --pipe.count;
        if (!ok) pipe.abort = 1;
        pthread_cond_signal(&pipe.cv);
        pthread_mutex_unlock(&pipe.mu);

        if (!ok) break;
        t->sent += n;
        if (t->on_progress && (t->sent == t->file_len || t->sent - t->last_reported_sent >= 262144u)) {
            t->last_reported_sent = t->sent;
            t->on_progress(t->sent, t->file_len, "Sending...", t->progress_user);
        }
    }

    if (rstarted) {
        pthread_mutex_lock(&pipe.mu);
        pipe.abort = 1;
        pthread_cond_signal(&pipe.cv);
        pthread_mutex_unlock(&pipe.mu);
        pthread_join(rtid, NULL);
    }
    t->read_us = pipe.read_us;
    t->crc_us = pipe.crc_us;
    uint32_t crc = pipe.crc;
    if (pipe.err) ok = 0;

    free(pipe.buf[0]);
    free(pipe.buf[1]);
    pthread_cond_destroy(&pipe.cv);
    pthread_mutex_destroy(&pipe.mu);
    Fsys_Close(f);

    cs_put32(desc + 4, crc); cs_put32(desc + 8, compressed); cs_put32(desc + 12, t->file_len);
    memcpy(central + 6, local + 4, 26);
    memcpy(central + 16, desc + 4, 12);
    cs_put32(end + 12, 46u + (uint32_t)z); cs_put32(end + 16, cd);
    return ok && cs_tx(t, s, desc, 16) && cs_tx(t, s, central, 46) &&
           cs_tx(t, s, name, z) && cs_tx(t, s, end, 22);
}

static inline void cs_ssl_finish(SSL *s)
{
    int fd = SSL_get_fd(s);
    SSL_shutdown(s);
    SSL_free(s);
    close(fd);
}

static inline SSL *cs_accept_client(CsTransfer *t, SSL *ws)
{
    struct sockaddr_in peer;
    socklen_t sz = sizeof(peer);
    int fd = accept(t->group->listen_fd, (struct sockaddr *)&peer, &sz);
    if (fd < 0) return ws;
    if (peer.sin_addr.s_addr != inet_addr(CS_PEER_IP)) { close(fd); return ws; }
    struct timeval tv = { 4, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int nodelay = 1, sndbuf = 512 * 1024;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));
    socklen_t sblen = sizeof(t->sndbuf);
    (void)getsockopt(fd, SOL_SOCKET, SO_SNDBUF, &t->sndbuf, &sblen);
    SSL *s = SSL_new(t->session->ssl_ctx);
    if (!s) { close(fd); return ws; }
    ERR_clear_error();
    if (SSL_set_fd(s, fd) != 1 || SSL_accept(s) != 1) {
        SSL_free(s); close(fd); return ws;
    }
    ++t->tls_ok;
    char hdr[8192], req_path[96];
    snprintf(req_path, sizeof(req_path), "GET /download?taskId=%s ", t->session->task_id);
    for (size_t i = 0; i < sizeof(hdr) - 1; ++i) {
        if (!cs_rx(t, s, hdr + i, 1)) break;
        if (i < 3 || memcmp(hdr + i - 3, "\r\n\r\n", 4)) continue;
        hdr[i + 1] = '\0';
        if (!ws && !strncmp(hdr, "GET /websocket ", 15) && cs_ws_upgrade(t, s, hdr)) return s;
        if (ws && t->ws_phase == 2 && !t->sent && !strncmp(hdr, req_path, strlen(req_path))) {
            const char *cname = SSL_get_cipher_name(s);
            snprintf(t->cipher, sizeof(t->cipher), "%s", cname ? cname : "?");
            char p2p_path[128], p2p_buf[1024];
            snprintf(p2p_path, sizeof(p2p_path), "%s/%s", PILOT_WIFI_DEFAULT_CTRL_DIR, t->group->ifname);
            if (pilot_wifi_wpa_request(p2p_path, "STATUS", p2p_buf, sizeof(p2p_buf))) {
                char fstr[16] = {0};
                if (cs_p2p_get_field(p2p_buf, "freq=", fstr, sizeof(fstr)))
                    t->go_freq = atoi(fstr);
            }
            if (pilot_wifi_wpa_request(p2p_path, "STA-FIRST", p2p_buf, sizeof(p2p_buf))) {
                if (!cs_p2p_get_field(p2p_buf, "tx_rate_info=", t->tx_rate, sizeof(t->tx_rate)))
                    (void)cs_p2p_get_field(p2p_buf, "signal=", t->tx_rate, sizeof(t->tx_rate));
            }
            t->deadline = time(NULL) + 45;
            uint64_t start = cs_time_us();
            t->wait_us = start - t->wait_us;
            t->download = cs_stream_zip(t, s) ? 1 : -1;
            t->tail_us = cs_time_us();
            t->stream_us = t->tail_us - start;
            t->deadline = time(NULL) + 8;
        }
        break;
    }
    cs_ssl_finish(s);
    return ws;
}

static inline int cs_serve_transfer(CsTransfer *t, char *out, size_t cap)
{
    SSL *ws = NULL;
    t->rx_status = -1;
    t->t0_us = cs_time_us();
    t->wait_us = t->t0_us;
    t->deadline = time(NULL) + 25;
    uint64_t last_sta_check = 0;
    while (time(NULL) < t->deadline && t->rx_status < 0) {
        struct pollfd f[] = {
            { t->group->dhcp_fd, POLLIN, 0 },
            { t->group->listen_fd, POLLIN, 0 },
            { ws ? SSL_get_fd(ws) : -1, POLLIN, 0 },
        };
        if (poll(f, 3, 50) < 0 && errno != EINTR) break;
        if (f[0].revents & POLLIN) cs_dhcp_lease(t);
        if (!t->assoc_us) {
            uint64_t now_us = cs_time_us();
            if (now_us - last_sta_check >= 200000u) {
                last_sta_check = now_us;
                char path[128], buf[1024];
                snprintf(path, sizeof(path), "%s/%s", PILOT_WIFI_DEFAULT_CTRL_DIR, t->group->ifname);
                if (pilot_wifi_wpa_request(path, "STA-FIRST", buf, sizeof(buf)) && strstr(buf, "[AUTHORIZED]")) {
                    ++t->assoc;
                    t->assoc_us = now_us - t->t0_us;
                }
            }
        }
        if (f[1].revents & POLLIN) ws = cs_accept_client(t, ws);
        if (ws && (f[2].revents || SSL_pending(ws)) && !cs_ws_read(t, ws)) break;
    }
    if (ws) cs_ssl_finish(ws);
    if (out) {
        uint64_t now = cs_time_us();
        unsigned wait = (unsigned)((t->download ? t->wait_us : now - t->wait_us) / 1000);
        snprintf(out, cap, "sent=%u/%u %.2fMB/s st=%u rd=%u wr=%u mwr=%u crc=%u w=%u(a=%u,d=%u,ws=%u) f=%d sb=%d c=%s r=%s ok=%d",
                 t->sent, t->file_len, t->stream_us ? (double)t->sent / t->stream_us : 0.0,
                 (unsigned)(t->stream_us / 1000), (unsigned)(t->read_us / 1000),
                 (unsigned)(t->write_us / 1000), (unsigned)(t->max_write_us / 1000),
                 (unsigned)(t->crc_us / 1000), wait,
                 (unsigned)(t->assoc_us / 1000), (unsigned)(t->dhcp_us / 1000),
                 (unsigned)(t->ws_us / 1000), t->go_freq, t->sndbuf,
                 t->cipher[0] ? t->cipher : "-", t->tx_rate[0] ? t->tx_rate : "-", t->rx_status);
    }
    return (t->rx_status == 1 && t->sent == t->file_len) ? 0 : -1;
}

#endif
