"""Run the built playback classifier and patched firmware paths in Unicorn."""
from pathlib import Path
import os
import re
import sys
from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
import unicorn.arm64_const as reg

mod = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(mod))
from gen_og3k_tables import AVCAM_BIN, LIBMPR_BIN

av = bytearray(AVCAM_BIN.read_bytes()[:0x400000])
header = (mod / 'a6700_avdec8k_sites.h').read_text()
rows = header.split('ad_code[] = {')[1].split('};')[0]
rows = rows.replace('#include "og3k_avdec_sites.inc"', (mod / 'og3k_avdec_sites.inc').read_text())
for line in rows.splitlines():
    if not line.strip().startswith('{ 0x'):
        continue
    off, *values = [int(x, 16) for x in re.findall(r'0x([a-fA-F0-9]+)', line)]
    i = len(values) // 2
    assert av[off:off+4] == bytes(values[:4]), hex(off)
    av[off:off+4] = bytes(values[i:i+4])

ap = bytearray(LIBMPR_BIN.read_bytes()[:0x300000])
with Path(os.environ.get('VMOD_TEST_SO', mod / '../../build/pilot_video_modes.so')).open('rb') as f:
    elf = ELFFile(f)
    sym = elf.get_section_by_name('.symtab').get_symbol_by_name('pb_uhd_dimensions')[0]
    f.seek(next(elf.address_offsets(sym['st_value'])))
    helper = f.read(sym['st_size'])
src = (mod / 'og_playback.c').read_text(encoding='utf8')
def init(name):
    body = src.split(name + '[16] = {')[1].split('}')[0]
    return bytes(int(x, 0) for x in body.split(','))
assert ap[0x15e4e0:0x15e4f0] == init('expected')
ap[0x15e4e0:0x15e4f0] = init('thunk') + (0x300000).to_bytes(8, 'little')

def cpu(blob):
    u = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    u.mem_map(0, 0x400000)
    u.mem_write(0, bytes(blob))
    return u

a, b = cpu(ap), cpu(av)
a.mem_write(0x300000, helper)
def run(u, pc, end, reject, result, **args):
    for key, value in args.items():
        u.reg_write(getattr(reg, 'UC_ARM64_REG_' + key), value)
    for _ in range(80):
        if pc == end:
            return u.reg_read(result)
        if pc == reject:
            return None
        u.emu_start(pc, 0, count=1)
        pc = u.reg_read(reg.UC_ARM64_REG_PC)
    raise AssertionError(hex(pc))

for w, h, accepted, code, aspect in [
    (3072,2048,1,23,2), (3840,2560,1,23,2), (3840,2160,1,23,2),
    (4096,2160,0,21,5), (1920,1280,0,26,2), (1920,1080,0,26,2),
    (3072,2047,0,None,None), (3072,2049,0,None,None),
    (3071,2048,0,None,None), (3840,2048,0,None,None), (3072,2160,0,None,None)
]:
    got = (run(a,0x15e494,0x380000,None,reg.UC_ARM64_REG_W0,W1=h<<16|w,W2=1,LR=0x380000),
           run(b,0x115d34,0x115e44,0x1160e0,reg.UC_ARM64_REG_W8,W4=w,W24=h,W22=0),
           run(b,0x23e504,0x23e630,0x23e5e8,reg.UC_ARM64_REG_W0,W2=h,W19=w))
    assert got == (accepted, code, aspect), (w,h,got)
print('OG playback paths OK')

