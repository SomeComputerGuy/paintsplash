"""usage: check_jump_tables.py [main.rpx]
Checks that jump tables addressed through `bl $+4 ; mflr` are found, on
synthetic code and, given the Color Splash (USA) main.rpx, on its script
interpreter's five dispatch sites."""
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
from analyze import Program

LO = 0x02000000


def tables(words):
    p = Program.__new__(Program)
    p.text_lo, p.text_hi, p.words, p.code_refs = LO, LO + 4 * len(words), tuple(words), {}
    p.find_jump_tables()
    return p.jump_tables


def code(first, bound, size, table):
    return [0x60000000] * 12 + [first, 0x7FE802A6, 0x3FDF0000, 0x3BDE0024, 0x1C030000 | size, 0x7C00F214] + bound + \
        [0x7C0903A6, 0x4E800420] + table


blocks = [0x60000000, 0x4E800020] * 3
bs = [0x4800000C, 0x48000008, 0x48000004, 0x4E800020]
cases = [
    ("stride 8, cmplwi bound", code(0x48000005, [0x28030002, 0x41810000], 8, blocks), {LO + 84: (LO + 88, 3, 8)}),
    ("stride 4, cmpwi bound", code(0x48000005, [0x2C030001, 0x41810000], 4, bs), {LO + 84: (LO + 88, 2, 4)}),
    ("stride 4, run of b", code(0x48000005, [0x60000000, 0x60000000], 4, bs), {LO + 84: (LO + 88, 3, 4)}),
    ("mflr without bl $+4", code(0x60000000, [0x28030002, 0x41810000], 8, blocks), {}),
]
fails = 0
for name, words, want in cases:
    got = tables(words)
    ok = got == want
    fails += not ok
    print("%-24s %s %s" % (name, "ok" if ok else "FAIL", " ".join("%08X: %08X x%d/%d" % ((k,) + v) for k, v in got.items())))

if len(sys.argv) > 1:
    p = Program(sys.argv[1])
    p.discover()
    want = {0x02053694: (0x0205369C, 5, 4), 0x020536F4: (0x020536FC, 9, 8), 0x02053770: (0x02053778, 8, 8),
            0x02053820: (0x02053828, 8, 8), 0x020538D8: (0x020538E0, 9, 8)}
    for a, jt in want.items():
        ok = p.jump_tables.get(a) == jt
        fails += not ok
        print("main.rpx %08X %s %s" % (a, "ok" if ok else "FAIL", "%08X x%d/%d" % p.jump_tables[a] if a in p.jump_tables else None))
print("FAIL" if fails else "PASS")
sys.exit(1 if fails else 0)
