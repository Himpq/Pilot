"""Run the 2.00 CP command handlers. Stub device access and transport only."""
import hashlib
import struct
import argparse
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3
from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_PC, UC_ARM_REG_LR

def verify(firmware):
    fw = firmware.read_bytes()
    assert hashlib.sha256(fw).hexdigest() == '61b7fe5c0ce227ea865d799b81fe77ae359b7c5dcd39d13c9c2241d9cad23559'
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    cpu.mem_map(0x100000, 0x1200000)
    cpu.mem_write(0x108000, fw)
    cpu.mem_map(0x2000000, 0x10000)
    msg, packet, dev, table, stop = (0x2000000 + i*0x1000 for i in range(5))
    cpu.mem_write(msg, struct.pack('<5I', 0xd06b34, packet, 0, 1, dev))
    cpu.mem_write(dev, struct.pack('<I', table))
    cpu.mem_write(packet+4, struct.pack('<I', 1))
    panel = {1: 7, 2: 11}
    writes = []
    responses = []


    def intercept(u, pc, size, unused):
        a, b, c, d = [u.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)]
        if pc == table + 0x130:
            u.reg_write(UC_ARM_REG_R0, panel[b])
        elif pc == table + 0x134:
            writes.append((b, c))
            panel[b] = c
        elif pc == table + 0x2c:
            responses.append(bytes(u.mem_read(c, d)))
        elif pc == 0x1fe7b4:
            assert b == 1 and bytes(u.mem_read(c+8, 2)) == bytes([1, panel[1]])
        elif pc == 0x612934:
            u.mem_write(a, bytes(b))
        elif pc == 0x612240:
            u.mem_write(a, bytes(u.mem_read(b, c)))
        else:
            assert pc == table + 0x13c or pc == table + 0x18
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))


    for offset in (0x130, 0x134, 0x13c, 0x18, 0x2c):
        cpu.mem_write(table+offset, struct.pack('<I', table+offset+1))
    for addr in (table+0x130, table+0x134, table+0x13c, table+0x18, table+0x2c, 0x1fe7b4, 0x612934, 0x612240):
        cpu.hook_add(UC_HOOK_CODE, intercept, begin=addr, end=addr)


    def run(addr, cmd):
        cpu.mem_write(packet+0x18, cmd)
        for r, v in [(UC_ARM_REG_R1, msg), (UC_ARM_REG_R2, dev), (UC_ARM_REG_SP, stop+0xb000),
                     (UC_ARM_REG_LR, stop+1)]:
            cpu.reg_write(r, v)
        cpu.emu_start(addr+1, stop, count=2000)
        assert cpu.reg_read(UC_ARM_REG_PC) == stop and cpu.reg_read(UC_ARM_REG_R0) == 0


    for i in range(16):
        cmd = bytes([1,32,4,1,12,0,1,0,1,i,0,0])
        run(0x6b3c8e, cmd)
        run(0x6b3cc0, cmd)
        run(0x6b26b6, bytes([1,32,9,1,8,0,1,0]))
        assert responses[-1][:10] == bytes([1,32,9,17,16,0,1,0,i,11])
        assert responses[-1][12:] == bytes(4)
    assert writes == [(1, i) for i in range(16)]

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("firmware", type=Path)
    verify(parser.parse_args().firmware)
