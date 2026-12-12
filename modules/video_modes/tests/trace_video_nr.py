"""Replay A6700 2.00 YC and CamNrv decisions from a stock CP image, offline."""
import hashlib
import itertools
import re
import sys
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R9,
                               UC_ARM_REG_R10, UC_ARM_REG_PC, UC_ARM_REG_SP)

BASE = 0x108000
OBJ = 0x2000000
SHA = "61b7fe5c0ce227ea865d799b81fe77ae359b7c5dcd39d13c9c2241d9cad23559"


def replay(path, off=False, spatial=False):
    raw = path.read_bytes()
    if hashlib.sha256(raw).hexdigest() != SHA:
        raise ValueError("Unexpected CP image")
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    cpu.mem_map(BASE, (len(raw) + 4095) & ~4095)
    cpu.mem_write(BASE, raw)
    cpu.mem_map(OBJ, 0x10000)
    header = (Path(__file__).resolve().parents[1] / "video_nr.h").read_text("ascii")
    sites = re.findall(r"{(0x[0-9a-f]+), (\d+), (0x[0-9a-f]+), {([^}]+)}", header)
    assert len(sites) == 3
    for enabled, (base, offset, value, stock) in zip((off, spatial, spatial), sites):
        addr = int(base, 16)
        window = bytes(int(v, 16) for v in stock.split(","))
        assert len(window) == 24 and cpu.mem_read(addr, 24) == window
        if enabled:
            cpu.mem_write(addr + int(offset), bytes([int(value, 16)]))

    def run(start, stops):
        cpu.reg_write(UC_ARM_REG_SP, OBJ + 0xf000)
        pc = start
        for _ in range(80):
            cpu.emu_start(pc | 1, 0, count=1)
            pc = cpu.reg_read(UC_ARM_REG_PC)
            if pc in stops:
                return pc
        raise RuntimeError(hex(pc))

    for flag in range(4):
        cpu.reg_write(UC_ARM_REG_R9, OBJ)
        cpu.reg_write(UC_ARM_REG_R10, OBJ)
        cpu.mem_write(OBJ + 0x179, bytes([flag]))
        cpu.mem_write(OBJ + 0x3b55, bytes([flag]))
        calc = run(0x380d92, {0x380dea, 0x380d9a, 0x380db4})
        job = run(0x38270a, {0x38272e, 0x38286a, 0x38271e})
        print(f"CamNrOnOff={flag} calc={calc:x} job={job:x}")
        if spatial:
            assert calc == 0x380d9a
            assert job == (0x38286a if flag < 3 else 0x38271e)
            continue
        assert calc == (0x380dea, 0x380d9a, 0x380dea, 0x380db4)[flag]
        assert job == (0x38272e, 0x38286a, 0x38272e, 0x38271e)[flag]

    for bits in itertools.product(range(2), repeat=3):
        cpu.reg_write(UC_ARM_REG_R0, OBJ)
        cpu.reg_write(UC_ARM_REG_R1, int.from_bytes(bytes(bits), "little"))
        end = run(0x76cee0, {0x76cf4c, 0x76cf72})
        mode = None
        if end == 0x76cf72:
            mode = int.from_bytes(cpu.mem_read(OBJ + 0x20, 4), "little")
            assert cpu.mem_read(OBJ + 0x25, 3) == bytes(bits)
        print(f"acm,dnr2,dnr3={bits} mode={mode}")
        assert mode == (1, 6, None, 6, None, 6, 4, 6)[int("".join(map(str, bits)), 2)]

    # SetNrvFunc, GetNrvFunc, InitNrvRef, SetDnrEn in both CamCore vtables.
    for va in (0xd33394, 0xd33a98):
        assert raw[va-BASE:va-BASE+16] == b"".join(
            x.to_bytes(4, "little") for x in (0x765c6b, 0x765ca3, 0x765cc5, 0x765cd1))

    core = OBJ + 0x100
    cpu.mem_write(core + 0x28, OBJ.to_bytes(4, "little"))
    cpu.mem_write(OBJ + 4, OBJ.to_bytes(4, "little"))
    for mode, enable in itertools.product((1, 4, 6), (0, 1)):
        cpu.mem_write(OBJ + 0x20, mode.to_bytes(4, "little"))
        cpu.reg_write(UC_ARM_REG_R0, core)
        cpu.reg_write(UC_ARM_REG_R1, enable)
        run(0x765cd0, {0x765cd8})
        cpu.reg_write(UC_ARM_REG_R0, core)
        run(0x765cc4, {0x765cce})
        values = []
        for _ in range(2):
            cpu.mem_write(OBJ + 0xd840, bytes([255])*4)
            cpu.reg_write(UC_ARM_REG_R0, OBJ)
            run(0x76cdd4, {0x76ce16})
            values.append(int.from_bytes(cpu.mem_read(OBJ + 0xd840, 4), "little"))
        print(f"mode={mode} enable={enable} D840={values}")
        assert values == ([0, 0 if off else enable] if mode in (4, 6) else [0xffffffff]*2)
        assert cpu.mem_read(OBJ + 0x24, 1)[0] == enable


if __name__ == "__main__":
    for off, spatial in itertools.product((False, True), repeat=2):
        print("temporal_off", off, "spatial_off", spatial)
        replay(Path(sys.argv[1]), off, spatial)
