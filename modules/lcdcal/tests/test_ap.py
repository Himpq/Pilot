"""Run the unstripped Zig module with appFw ELF headers and mock IPC/libc."""
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import UC_ARM64_REG_X0, UC_ARM64_REG_PC, UC_ARM64_REG_LR, UC_ARM64_REG_SP
from elftools.elf.elffile import ELFFile
import struct
from pathlib import Path
import argparse

def verify(module, firmware):
    e = ELFFile(module.open('rb'))
    f = ELFFile(firmware.open('rb'))
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    base = 0x10000000
    for elf, B in [(e, 0), (f, base)]:
        for p in elf.iter_segments():
            if p['p_type'] != 'PT_LOAD' or p['p_vaddr'] > 0x4400000:
                continue
            addr = p['p_vaddr'] + B
            u.mem_map(addr & ~0xfff, (addr % 0x1000 + p['p_memsz'] + 0xfff) // 0x1000 * 0x1000)
            u.mem_write(addr, p.data())
    sym = {s.name: s['st_value'] for s in e.get_section_by_name('.symtab').iter_symbols()}
    u.mem_map(0x100000, 0x100000)

    def put(x, v):
        u.mem_write(x, struct.pack('<Q', v))

    def get(x):
        return int.from_bytes(u.mem_read(x, 8), 'little')

    def string(x):
        return bytes(u.mem_read(x, 128)).split(b'\x00')[0]
    stubs = {}
    for sec in ['.rela.dyn', '.rela.plt']:
        for i, r in enumerate(e.get_section_by_name(sec).iter_relocations()):
            if r['r_info_type'] == 0x403:
                put(r['r_offset'], r['r_addend'])
            else:
                x = 0x110000 + len(stubs) * 4
                stubs[x] = e.get_section_by_name('.dynsym').get_symbol(r['r_info_sym']).name
                put(r['r_offset'], x)
    for i, n in [(0x2d1aed0, 'box'), (0x34aba6c, 'close'), (0x34ce2bc, 'send'), (0x176ba90, 'init'), (0x176c630, 'init'), (0x176b000, 'receive'), (0x176aee0, 'close'), (0x176c720, 'getmsg'), (0x176bef0, 'close')]:
        stubs[base + i] = n
    u.mem_write(0x120000, struct.pack('<QQQH', base, 0x121000, base + f['e_phoff'], f['e_phnum']))
    u.mem_write(0x121000, b'/lib/appFw.so\x00')
    lcd = 8
    writes = []

    def hook(u, pc, sz, arg):
        nonlocal lcd
        name = stubs[pc]
        a, b, c, d, z = [u.reg_read(UC_ARM64_REG_X0 + i) for i in range(5)]
        result = 0
        if name == 'strrchr':
            result = a + string(a).rindex(bytes([b]))
        elif name == 'strcmp':
            result = int(string(a) != string(b))
        elif name == 'box':
            put(a, 42)
        elif name == 'send':
            assert (c, d, z) == (42, 0x9059000e, 0)
            cmd = bytes(u.mem_read(a, b))
            if b == 12:
                assert cmd == bytes([1, 32, 4, 1, 12, 0, 1, 0, 1, cmd[9], 0, 0])
                lcd = cmd[9]
                writes.append(lcd)
            else:
                assert cmd == bytes([1, 32, 9, 1, 8, 0, 1, 0])
        elif name == 'receive':
            assert b == 42 and d == 500
        elif name == 'getmsg':
            assert c == 16
            u.mem_write(b, bytes([1, 32, 9, 17, 16, 0, 1, 0, lcd, 12, 0, 0, 0, 0, 0, 0]))
        else:
            assert name in ['close', 'init', 'pthread_mutex_lock', 'pthread_mutex_unlock', 'snprintf', 'dlsym', 'memchr'], name
        u.reg_write(UC_ARM64_REG_X0, result)
        u.reg_write(UC_ARM64_REG_PC, u.reg_read(UC_ARM64_REG_LR))
    for pc in stubs:
        u.hook_add(UC_HOOK_CODE, hook, begin=pc, end=pc)

    def call(fn, x=0):
        u.reg_write(UC_ARM64_REG_SP, 0x1f0000)
        u.reg_write(UC_ARM64_REG_LR, 0x1ff000)
        u.reg_write(UC_ARM64_REG_X0, x)
        u.emu_start(sym[fn], 0x1ff000, count=0xc350)
        assert u.reg_read(UC_ARM64_REG_PC) == 0x1ff000
    call('locate_fw', 0x120000)
    assert get(sym['appfw']) == base
    for i in [-1, 0, 5, 15, -2]:
        u.mem_write(sym['request'], struct.pack('<i', i))
        call('apply')
        print(i, lcd)
    assert writes == [0, 5, 15, 8]

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("module", type=Path)
    parser.add_argument("firmware", type=Path)
    args = parser.parse_args()
    verify(args.module, args.firmware)
