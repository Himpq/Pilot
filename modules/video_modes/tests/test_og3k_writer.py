"""Replay A6700 MP4 writer config/stsd/PROF from the actual generated table.
ABI and call layout from a6700-open-gate-test a6700/emu_mp4_meta.py.
"""
from pathlib import Path
import re
import struct
import sys
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UcError
from unicorn import arm64_const as reg

MOD = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MOD))
from gen_og3k_tables import LIBMPR_BIN

OBJ, REQ, OUT, SP, RET = 0x10000000, 0x10001000, 0x10002000, 0x10100000, 0x10200000


def writer(image):
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(0, 0x292000)
    u.mem_write(0, bytes(image[:0x292000]))
    u.mem_map(OBJ, 0x10000)
    u.mem_map(SP-0x10000, 0x20000)
    u.mem_map(RET, 4096)
    u.reg_write(reg.UC_ARM64_REG_CPACR_EL1, 3 << 20)

    def call(pc, *args):
        for i, arg in enumerate(args):
            u.reg_write(getattr(reg, f"UC_ARM64_REG_X{i}"), arg)
        u.reg_write(reg.UC_ARM64_REG_SP, SP)
        u.reg_write(reg.UC_ARM64_REG_LR, RET)
        u.emu_start(pc, RET, count=20000)
        assert u.reg_read(reg.UC_ARM64_REG_PC) == RET
        return u.reg_read(reg.UC_ARM64_REG_W0)

    def replay(comb, code, index):
        u.mem_write(OBJ, bytes(512))
        u.mem_write(REQ, bytes(12)+struct.pack("<6I", comb,1,index,code,1,2)+bytes(28))
        rc = call(0x1ec14c, OBJ, REQ)
        cfg = OBJ+24
        h,w = struct.unpack("<HH", u.mem_read(cfg+40,4))
        u.mem_write(OUT, bytes(64))
        st = call(0x1ed6e0,0,0,cfg,0,0,OUT)
        size = struct.unpack("<HH",u.mem_read(OUT+8,4))
        u.mem_write(OUT, bytes(64))
        prof = call(0x1efa30,0,cfg,OUT)
        return rc,(w,h),st,size,prof,bytes(u.mem_read(OUT+8,4)),struct.unpack("<4H",u.mem_read(OUT+32,8))
    return replay


def main():
    stock = LIBMPR_BIN.read_bytes()
    old, new = bytearray(stock), bytearray(stock)
    table = (MOD/"al3k_tables.h").read_text().split("AL3K_LIBMPR[")[1].split("};")[0]
    rows = re.findall(r"0x([0-9a-f]+)ull, 4u, \{ ([^}]+)\}, \{ ([^}]+)\}",table)
    assert len(rows)==14
    for addr, before, after in rows:
        off=int(addr,16)
        def data(s):
            return bytes(int(v,16) for v in s.split(",")[:4])
        assert stock[off:off+4]==data(before)
        new[off:off+4]=data(after)
        if off not in (0x1ed78c,0x1efa00,0x1ef400,0x1ef828,0x1ef874):
            old[off:off+4]=data(after)
    ref,prev,fix=map(writer,(stock,old,new))
    for comb in (0,2,5,7,9):
        passed=0
        for code in (0,2):
            for index in range(2,54):
                args=(comb,code,index)
                try:
                    r=ref(*args)
                except UcError:
                    continue
                if r[1]!=(3840,2160) or r[2] or r[4]:
                    continue
                a,b=prev(*args),fix(*args)
                assert a[2]==2, (args,a)
                assert b==(r[0],(3072,2048),0,(3072,2048),0,r[5],(3072,2048,1,1)),(args,r,a,b)
                passed+=1
        print("comb",comb,"stock-valid",passed,"old stsd=2 -> fixed stsd=0")
        assert passed
if __name__=="__main__":
    main()
