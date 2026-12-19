"""Run the stock a6700 2.00 Fn list and state accessors against MenuUI's C mapping."""
import argparse
import ctypes as c
import hashlib
from pathlib import Path
import struct
import subprocess
import tempfile

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm64_const import (UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2,
                                UC_ARM64_REG_LR, UC_ARM64_REG_SP, UC_ARM64_REG_PC)


def verify(path, lookup):
    raw = path.read_bytes()
    assert hashlib.sha256(raw).hexdigest() == 'e65fd595052be5d0e98ce8000dfcb94f90a2f8309de70ef140375052009b0ef3'
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    obj, vt, out = 0x10000000, 0x10001000, 0x10004000
    u.mem_map(obj, 0x20000)
    for addr, length in [(0x22d0000, 0x15000), (0x3743000, 0x1000), (0x375a000, 0x10000),
                         (0x4e6a000, 0x1000), (0x4ea3000, 0x3000),
                         (0x4ead000, 0x1000), (0x4ed2000, 0x1000)]:
        u.mem_map(addr, length)
        offset = addr if addr < 0x4489000 else addr - 0x10000
        u.mem_write(addr, raw[offset:offset + length])

    def put(addr, fmt, *values):
        u.mem_write(addr, struct.pack('<' + fmt, *values))

    def word(addr):
        return int.from_bytes(u.mem_read(addr, 4), 'little')

    def call(pc, a, b):
        for reg, value in [(UC_ARM64_REG_X0, obj), (UC_ARM64_REG_X1, a),
                           (UC_ARM64_REG_X2, b), (UC_ARM64_REG_LR, obj + 0x200),
                           (UC_ARM64_REG_SP, obj + 0x1ff00)]:
            u.reg_write(reg, value)
        u.emu_start(pc, obj + 0x200, count=1000000)
        assert u.reg_read(UC_ARM64_REG_PC) == obj + 0x200
        return u.reg_read(UC_ARM64_REG_X0)

    # External mode, availability, 0x167 remapping and temporary map lifetime.
    put(obj, 'Q', vt)
    for slot, fn in [(0x708, 0x22d0f54), (0x6a8, 0x22e1ad4), (0x6d0, 0x22d7538),
                     (0x490, obj + 0x100), (0x968, obj + 0x110), (0x428, obj + 0x120)]:
        put(vt + slot, 'Q', fn)
    for addr in (0x22e1564, 0x22df16c):
        put(addr, 'I', 0xd65f03c0)
    put(obj + 0x100, 'II', 0x18000180, 0xd65f03c0)  # ldr w0, [pc + 0x30]
    put(obj + 0x110, 'II', 0x52800020, 0xd65f03c0)
    put(obj + 0x120, 'II', 0x2a0103e0, 0xd65f03c0)

    # One stock descriptor and cache bucket. Map only the state page containing
    # Creative Look. Unknown IDs must never get as far as the cache lookup.
    look = 0x197
    record = word(0x4e6a460) + look * 24
    u.mem_map(record & ~4095, 4096)
    u.mem_map(0x8394000, 4096)
    node, desc, bucket = obj + 0x2000, obj + 0x2100, obj + 0x2200
    put(word(0x4ed20f0) + 16, 'Q', node)
    put(node + 32, 'QQ', look, desc)
    put(desc + 0x60, 'Q', obj + 0x110)
    put(0x22de0a8, 'II', 0x52800000, 0xd65f03c0)  # descriptor context zero
    put(word(0x4eadb28), 'QQ', bucket, 1)
    put(bucket, 'Q', bucket + 8)
    put(bucket + 8, 'Q', bucket + 16)
    put(bucket + 24, 'I', look)
    accesses = []

    def trace(uc, access, addr, size, value, data):
        accesses.append((addr - record, size))

    u.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, trace,
               begin=record & ~4095, end=record | 4095)
    for mode in (27, 28):
        for context in range(10):
            put(obj + 0x130, 'I', context)
            call(0x22d1730, mode, out)
            groups = [out + 12 + i * 0xabc + j * 0xc4
                      for i in range(word(out + 4))
                      for j in range(word(out + 8 + i * 0xabc))
                      if word(out + 16 + i * 0xabc + j * 0xc4) == 19]
            assert len(groups) == 1
            group = groups[0]
            stock = word(group + 8)
            assert 1 <= stock <= (4 if mode == 27 else 5)
            buf = c.create_string_buffer(bytes(u.mem_read(out, 0x5608)))
            before = buf.raw
            for row in range(5):
                pair = (c.c_uint32 * 2)()
                assert lookup(buf, mode, row, pair)
                assert list(pair) == [look, 5 + row]
                accesses.clear()
                call(0x22e2fb8, pair[0], 0)
                assert call(0x22e37b4, pair[0], 0) == 1
                assert accesses.count((2, 1)) == 2 and all(0 <= off <= 24 - n for off, n in accesses)
            assert buf.raw == before
            assert not lookup(buf, mode, 5, pair)
    print('PASS 20 contexts, 100 Pilot rows, stock cache reads/writes confined to 0x197')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('appfw', type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        lib = Path(tmp) / 'lookup.so'
        subprocess.run(['cc', '-shared', '-fPIC', '-std=c11', '-I', str(Path(__file__).resolve().parents[1]),
                        '-x', 'c', '-', '-o', str(lib)], check=True, text=True, input='''
#include "targets/a6700.h"
#include "pilot_fn_candidates.h"
int lookup(const PilotFnList *list, uint32_t mode, size_t row, PilotFnCandidate *out)
{
    PilotFnList copy = *list;
    PilotFnRows rows = {mode, 5, {5, 6, 7, 8, 9}};
    PilotFnGroup *ops = pilot_fn_append_operations(&copy, mode, &rows);
    if (!ops || row >= rows.count || copy.count != list->count || copy.pages != list->pages ||
        memcmp(copy.tab_ids, list->tab_ids, sizeof(copy.tab_ids))) return 0;
    int found = pilot_fn_candidate(ops, &rows, ops->count - rows.count + row, out);
    const PilotFnGroup *orig = (const PilotFnGroup *)((const char *)list +
        ((const char *)ops - (const char *)&copy));
    if (ops->count != orig->count + rows.count ||
        memcmp(ops->rows, orig->rows, orig->count * sizeof(PilotFnRow))) return 0;
    *ops = *orig;
    return found && !memcmp(list, &copy, sizeof(copy));
}
''')
        lookup = c.CDLL(str(lib)).lookup
        lookup.argtypes = [c.c_void_p, c.c_uint32, c.c_size_t, c.c_void_p]
        verify(args.appfw, lookup)
