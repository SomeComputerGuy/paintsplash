#!/usr/bin/env python3
"""Disassemble an RPX .text: ppcdis.py ADDR [COUNT] [RPX]"""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rpx import Rpx
import capstone
_rpx = None
_rpx_path = None
def dis(addr, count=32, path=None):
    if path is None:
        raise ValueError("ppcdis.dis: an RPX path is required")
    global _rpx, _rpx_path
    if _rpx_path != path:
        _rpx = Rpx(path)
        _rpx_path = path
    t = _rpx.by_name[".text"]
    md = capstone.Cs(capstone.CS_ARCH_PPC, capstone.CS_MODE_32 | capstone.CS_MODE_BIG_ENDIAN | capstone.CS_MODE_PS)
    o = addr - t.addr
    out = []
    for k in range(count):
        chunk = t.data[o + 4*k:o + 4*k + 4]
        ins = next(md.disasm(chunk, addr + 4*k), None)
        out.append("%08x: %s  %s" % (addr + 4*k, chunk.hex(), "%s %s" % (ins.mnemonic, ins.op_str) if ins else "??"))
    return "\n".join(out)
if __name__ == "__main__":
    print(dis(int(sys.argv[1], 16), int(sys.argv[2]) if len(sys.argv) > 2 else 32,
              sys.argv[3] if len(sys.argv) > 3 else None))
