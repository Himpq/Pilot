"""Regression: start BEFORE each CP width selector, including disabled-slot CBZ.

All execution is local Unicorn. --module verifies the same active guarded bytes
are in an independently built ARM64 .so; --cp optionally checks the stock guard.
"""
from argparse import ArgumentParser
from pathlib import Path
import re
import struct
from capstone import Cs, CS_ARCH_ARM, CS_MODE_THUMB
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
import unicorn.arm_const as R

MOD=Path(__file__).resolve().parents[1]


def guarded_sites():
    src=(MOD/'og_playback.c').read_text(encoding='utf8').split('old_b[48]')[1].split('int ok = 1;')[0]
    pat=r'\{ (0x[0-9a-f]+)u, (\d+)u,\s*\{([^}]+)\},\s*\{([^}]+)\} \}'
    result=[]
    for a,n,raw1,raw2 in re.findall(pat,src):
        orig,new=(bytes(int(y,16) for y in re.findall(r'0x([0-9a-fA-F]+)',x)) for x in (raw1,raw2))
        assert len(orig)==len(new)==int(n)
        result.append((int(a,16),orig,new))
    assert len(result)==3
    return result


def verify(module=None,cp=None):
    compiled=Path(module).read_bytes() if module else None
    firmware=Path(cp).read_bytes() if cp else None
    md=Cs(CS_ARCH_ARM,CS_MODE_THUMB)
    count=0
    for idx,(addr,orig,new) in enumerate(guarded_sites()):
        if compiled is not None: assert orig in compiled and new in compiled,(hex(addr),'source/build differ')
        if firmware is not None:assert firmware[addr-0x108000:addr-0x108000+len(orig)]==orig,hex(addr)
        src_reg=(R.UC_ARM_REG_R4,R.UC_ARM_REG_R3,R.UC_ARM_REG_R0)[idx]
        slot_reg=(R.UC_ARM_REG_R0,R.UC_ARM_REG_R0,R.UC_ARM_REG_R1)[idx]
        for raw in (orig,new):
            # A branch from outside the previously guarded 44-byte region must
            # land on the start of an instruction, never half of a Thumb-2 word.
            instr=list(md.disasm(raw,addr))
            target=int(instr[0].op_str.split('#')[-1],16)
            assert instr[0].mnemonic=='cbz' and target in {i.address for i in instr}
            uc=Uc(UC_ARCH_ARM,UC_MODE_THUMB)
            desc=0x500000
            uc.mem_map(addr & ~4095,4096);uc.mem_map(desc,4096);uc.mem_write(addr,raw)
            reads=[];writes=[]
            uc.hook_add(UC_HOOK_MEM_READ,lambda u,t,a,n,v,d: reads.append((a,n)))
            uc.hook_add(UC_HOOK_MEM_WRITE,lambda u,t,a,n,v,d: writes.append((a,n)))
            for w in (0,1152,1280,1920,2048,3071,3072,3073,3840,4096,5760):
                for valid in (0,1):
                    for nzcv in (0,4,8,15):
                        uc.reg_write(R.UC_ARM_REG_CPSR,(uc.reg_read(R.UC_ARM_REG_CPSR)&0x0fffffff)|(nzcv<<28))
                        uc.reg_write(src_reg,w if idx!=2 else desc)
                        uc.reg_write(slot_reg,valid)
                        uc.mem_write(desc+12,struct.pack('<I',w))
                        reads.clear();writes.clear()
                        uc.emu_start(addr|1,addr+len(raw),count=40)
                        expected=({1920:3,2048:4,3840:2,4096:5,**({3072:2} if raw==new else {})}.get(w,255)
                                  if valid else 255)
                        assert uc.reg_read(R.UC_ARM_REG_PC)==addr+len(raw)
                        assert uc.reg_read(R.UC_ARM_REG_R0)==expected,(hex(addr),w,valid,nzcv)
                        # Only the third enabled slot has a legitimate width load.
                        assert reads==([(desc+12,4)] if idx==2 and valid else []),(reads,idx,w,valid)
                        assert not writes
                        count+=1
    print(f'{count} selector entry cases OK; all disabled branches return 255 without data reads.')


if __name__=='__main__':
    parser=ArgumentParser(description=__doc__)
    parser.add_argument('--module');parser.add_argument('--cp')
    opt=parser.parse_args()
    verify(opt.module,opt.cp)
