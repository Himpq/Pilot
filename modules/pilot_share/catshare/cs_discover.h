/*
 * SPDX-FileCopyrightText: 2026 Himpq and Pilot contributors
 * SPDX-License-Identifier: GPL-3.0-only
 * Pilot: https://github.com/Himpq/Pilot
 * Research: https://github.com/Himpq/FireHydrant (see Pilot NOTICE.md)
 */
#ifndef PILOT_SHARE_CS_DISCOVER_H
#define PILOT_SHARE_CS_DISCOVER_H

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define CS_MAX_PEERS 8

extern const unsigned char _binary_cs_ble_worker_start[], _binary_cs_ble_worker_end[];

typedef struct {
    uint8_t addr[6];
    int8_t  rssi;
    uint8_t flag;
    char    name[32];
} CsPeer;

typedef struct {
    uint32_t count;
    CsPeer   peers[CS_MAX_PEERS];
    char     summary[192];
} CsPeerList;

static inline int cs_discover_peers(CsPeerList *out)
{
    if (!out) return -EINVAL;
    memset(out, 0, sizeof(*out));
    /* The boot loader creates this directory before loading any module. */
    char path[] = "/tmp_wbshd/pilot/cs_ble_XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) return -errno;
    size_t len = (size_t)(_binary_cs_ble_worker_end - _binary_cs_ble_worker_start);
    int rc = 0;
    if (write(fd, _binary_cs_ble_worker_start, len) != (ssize_t)len || fchmod(fd, 0700))
        rc = -(errno ? errno : EIO);
    close(fd);
    int pipefd[2] = { -1, -1 };
    if (!rc && pipe2(pipefd, O_CLOEXEC)) rc = -errno;
    pid_t pid = 0;
    if (!rc) {
        posix_spawn_file_actions_t a;
        if (posix_spawn_file_actions_init(&a) == 0) {
            posix_spawn_file_actions_adddup2(&a, pipefd[1], 3);
            posix_spawn_file_actions_addopen(&a, 1, "/dev/null", O_WRONLY, 0);
            posix_spawn_file_actions_adddup2(&a, 1, 2);
            char *argv[] = { path, "scan", NULL };
            char *env[] = { "LD_LIBRARY_PATH=/usr/lib:/lib", NULL };
            int sr = posix_spawn(&pid, path, &a, NULL, argv, env);
            if (sr) rc = -sr;
            posix_spawn_file_actions_destroy(&a);
        } else {
            rc = -ENOMEM;
        }
    }
    unlink(path);
    if (pipefd[1] >= 0) close(pipefd[1]);
    if (!rc) {
        struct pollfd f = { pipefd[0], POLLIN, 0 };
        int ready = poll(&f, 1, 10000);
        if (ready <= 0) rc = ready ? -errno : -ETIMEDOUT;
        else {
            ssize_t n = read(pipefd[0], out, sizeof(*out));
            int st = 0;
            (void)waitpid(pid, &st, WNOHANG);
            if (n != (ssize_t)sizeof(*out)) rc = -EIO;
            else if (out->count > CS_MAX_PEERS) out->count = CS_MAX_PEERS;
        }
    }
    if (pipefd[0] >= 0) close(pipefd[0]);
    return rc;
}

static inline int cs_discover_first_peer(CsPeer *out)
{
    if (!out) return -EINVAL;
    CsPeerList list;
    int rc = cs_discover_peers(&list);
    if (rc != 0) return rc;
    if (list.count == 0) return -ENOENT;
    *out = list.peers[0];
    return 0;
}

#endif
