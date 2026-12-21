"""Execute stock selectors and register writers with synthetic panel data."""
import struct
import sys
from pathlib import Path
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC


def verify(path, snapshot=None):
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    cpu.mem_map(0x100000, 0x1300000)
    cpu.mem_write(0x108000, Path(path).read_bytes())
    cpu.mem_map(0x1900000, 0x100000)
    cpu.mem_map(0x2200000, 0x100000)
    cpu.mem_map(0xf42a7000, 4096)
    stop = 0x1300000
    source = 0x2268fa0

    def run(start, end, arg, route):
        cpu.reg_write(UC_ARM_REG_SP, stop+0x8000)
        cpu.reg_write(UC_ARM_REG_LR, stop+1)
        cpu.reg_write(UC_ARM_REG_R0, arg)
        cpu.reg_write(UC_ARM_REG_R1, route)
        cpu.emu_start(start+1, end, count=10000)
        assert cpu.reg_read(UC_ARM_REG_PC) == end

    cpu.mem_write(0x19ca308, struct.pack('<I', 1))
    cpu.mem_write(source+0x82ac, bytes([1, 1]))
    cpu.mem_write(source+0x53e6, bytes([1]))
    for idx in range(-1, 21):
        mode = idx+1 if idx < 4 else idx
        kind = 5 if idx == 4 else 1
        cpu.mem_write(0x229a7f8, struct.pack('<I', mode))
        cpu.mem_write(0x229ac6c, struct.pack('<I', kind))
        matrix = 0x54d4 if idx < 0 else 0x5738+idx*0x82
        curve = 0x552a if idx < 0 else 0x61b6+idx*0x160
        data = struct.pack('<9H', *range(501+idx,510+idx))
        cpu.mem_write(source+matrix, data)
        channels = [struct.pack('<49H', *[i*24+c+idx+1 for i in range(49)]) for c in range(3)]
        for c, values in enumerate(channels):
            cpu.mem_write(source+curve+c*0x70, values)
        run(0x54cac8, 0x54d320, 0, 0)
        stack = cpu.reg_read(UC_ARM_REG_SP)
        assert cpu.mem_read(stack+0x154,18) == data, idx
        assert cpu.mem_read(stack+0x14,294) == b''.join(channels), idx
    if snapshot:
        # Replay a CP RAM snapshot independently of the live QEMU preview.
        def restore(addr):
            blob = (snapshot / f'{addr:x}.bin').read_bytes()
            cpu.mem_write(addr, blob)
            return blob

        for addr in (0x19ca308, 0x229a7d0, 0x229ac6c, source+0x82ac, source+0x53e4):
            restore(addr)
        data = restore(source+0x54d4)
        raw = restore(source+0x552a)
        channels = [raw[c*112:c*112+98] for c in range(3)]
        run(0x54cac8, 0x54d320, 0, 0)
        stack = cpu.reg_read(UC_ARM_REG_SP)
        assert cpu.mem_read(stack+0x154,18) == data
        assert cpu.mem_read(stack+0x14,294) == b''.join(channels)
    run(0xbcb2a2, stop, stack+0x154, 1)
    run(0xbcb3a2, stop, stack+0x14, 1)
    words = struct.unpack('<5I', cpu.mem_read(0xf42a7300,20))
    matrix = [n for word in words[:4] for n in (word >> 16, word & 65535)]
    matrix.append(words[4] & 65535)
    assert tuple(matrix) == struct.unpack('<9H', data)
    for c, addr in enumerate([0xf42a7400,0xf42a7480,0xf42a7c00]):
        v = struct.unpack('<50H', cpu.mem_read(addr,100))
        assert v == struct.unpack('<49H', channels[c]) + (0,), (c, v)
    print('22 source pairs and LCD register writers passed')


if __name__ == '__main__':
    verify(sys.argv[1], Path(sys.argv[2]) if len(sys.argv) > 2 else None)
