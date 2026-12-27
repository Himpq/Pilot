// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "pilot_mod_util.h"
#include <link.h>

static uintptr_t appfw;

static int locate_fw(struct dl_phdr_info *info, size_t size, void *arg)
{
    (void)size;
    (void)arg;
    const char *path = info->dlpi_name;
    const char *name = path ? strrchr(path, '/') : NULL;
    if (!path || strcmp(name ? name + 1 : path, "appFw.so")) return 0;
    // ILCE-6700 2.00. Check the mailbox constructor, destructor, VDF
    // send helper and the receive call site before using any offsets.
    static const struct { uint32_t offset, words[4]; } checks[] = {
        {0x2d1aed0, {0xa9b67bfd,0x910003fd,0xa90153f3,0xaa0003f3}},
        {0x34aba6c, {0x29400c02,0x52800900,0x52800001,0x2a000060}},
        {0x34ce2cc, {0xa9025bf5,0xaa0003f5,0xaa1303e0,0xa90363f7}},
        {0x34ce520, {0xaa1303e2,0x2a1703e1,0xaa1403e0,0x12800003}},
    };
    for (size_t i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
        if (ph->p_type != PT_LOAD || (ph->p_flags & (PF_R|PF_X)) != (PF_R|PF_X) ||
            ph->p_vaddr > 0x176aee0 || ph->p_vaddr + ph->p_filesz < 0x34ce534) continue;
        for (size_t j = 0; j < sizeof checks / sizeof checks[0]; ++j)
            if (memcmp((void *)(info->dlpi_addr + checks[j].offset),
                       checks[j].words, sizeof checks[j].words)) return 1;
        appfw = info->dlpi_addr;
        break;
    }
    return 1;
}

static int receive_panel(uint32_t mailbox, uint8_t *reply)
{
    // Mirror appFw+0x34ce4e8 via its PLT, replacing the infinite wait
    // with a bounded ReceiveASync. No outstanding receiver after return.
    typedef void (*ObjectFn)(void *);
    typedef int (*Receive)(void *, uint32_t, void *, uint32_t);
    typedef int (*GetMsg)(void *, void *, uint16_t);
    uint64_t msg[64] = {0}, receiver[2] = {0};
    ((ObjectFn)(appfw + 0x176ba90))(msg);
    ((ObjectFn)(appfw + 0x176c630))(receiver);
    int rc = ((Receive)(appfw + 0x176b000))(receiver, mailbox, msg, 500);
    ((ObjectFn)(appfw + 0x176aee0))(receiver);
    if (!rc) rc = ((GetMsg)(appfw + 0x176c720))(msg, reply, 16);
    ((ObjectFn)(appfw + 0x176bef0))(msg);
    return rc;
}

static inline int vdf_exchange(const uint8_t *cmd, size_t len, uint8_t *reply)
{
    typedef void (*Create)(uint32_t *, uint32_t);
    typedef void (*Destroy)(uint32_t *);
    typedef int (*Send)(const void *, uint32_t, uint32_t, uint32_t, uint32_t);
    uint32_t box[4] = {0};
    ((Create)(appfw + 0x2d1aed0))(box, 2);
    if (!box[0]) return -1;
    int rc = ((Send)(appfw + 0x34ce2bc))(cmd, len, box[0], 0x9059000e, 0);
    if (!rc && reply) rc = receive_panel(box[0], reply);
    ((Destroy)(appfw + 0x34aba6c))(box);
    return rc;
}
