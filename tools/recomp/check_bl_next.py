"""usage: check_bl_next.py [main.rpx]
A call to the next instruction (`bl $+4`) branches there itself: the
recompiled code must hand over once, not call the target and then also fall
through into it. Checked on synthetic code and, given the Color Splash (USA)
main.rpx, on the script interpreter's trampoline."""
import collections
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))
from recomp import Recompiler

LO = 0x02000000


class Fake:
    import_calls = {}
    undef_calls = frozenset()
    jump_tables = {}
    imm_override = {}

    def __init__(self, words):
        self.words = tuple(words)
        self.text_lo = LO
        self.text_hi = LO + 4 * len(self.words)

    def word(self, a):
        return self.words[(a - self.text_lo) >> 2]

    def in_text(self, a):
        return self.text_lo <= a < self.text_hi


def emit(words, entries):
    r = Recompiler.__new__(Recompiler)
    r.p = Fake(words)
    r.entries = set(entries)
    r.hooks = set()
    r.sites = set()
    r.imports = {}
    r.imm_override = {}
    r.used_imports = set()
    r.unhandled = collections.Counter()
    r.cr_stats = [0, 0]
    r.raw_stores = 0
    r.single_stores = 0
    r.leaf_count = 0
    r.nonleaf_count = 0
    r._bounds()
    return r.emit_function(LO)[0]


cases = [
    ("bl $+4 ends the function", [0x7C0802A6, 0x48000005, 0x60000000], [LO, LO + 8],
     lambda t: t.count("f_02000008(c);") == 1 and "MUSTTAIL return f_02000008(c);" in t and "fell off end of text" not in t),
    ("bl $+4 inside the function", [0x48000005, 0x60000000], [LO],
     lambda t: t.count("f_02000004(c);") == 0 and "c->lr = 0x02000004u;" in t),
    ("bl elsewhere ends the function", [0x60000000, 0x48000015, 0x60000000], [LO, LO + 8, LO + 0x18],
     lambda t: "f_02000018(c);" in t and "MUSTTAIL return f_02000008(c);" in t),
    ("bcl $+4 ends the function", [0x40800005, 0x60000000, 0x60000000], [LO, LO + 4],
     lambda t: t.count("f_02000004(c);") == 1 and "c->lr = 0x02000004u;" in t),
]
fails = 0
for name, words, entries, want in cases:
    t = emit(words, entries)
    ok = want(t)
    fails += not ok
    print("%-32s %s" % (name, "ok" if ok else "FAIL"))

if len(sys.argv) > 1:
    t = Recompiler(sys.argv[1]).emit_function(0x0205363C)[0]
    ok = t.count("f_02053650(c);") == 1 and "MUSTTAIL return f_02053650(c);" in t
    fails += not ok
    print("%-32s %s" % ("main.rpx 0205363C", "ok" if ok else "FAIL"))
print("FAIL" if fails else "PASS")
sys.exit(1 if fails else 0)
