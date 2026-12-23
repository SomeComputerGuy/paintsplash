import os
import struct
import sys

ENTRY = 0x0267B084
TEXT = ENTRY - 0x84
DATA = 0x10000000
SLOTS = 0xC0000000
IMPORTS = [("coreinit", "OSReport"), ("coreinit", "OSSleepTicks"), ("coreinit", "OSCreateThread"), ("coreinit", "OSResumeThread"),
           ("gx2", "GX2Init"), ("gx2", "GX2SwapScanBuffers")]
LIBRARIES = ["coreinit", "gx2"]
SECOND = 62156250
TITLE = "000500001F600A00"


class Code:
    def __init__(self, base):
        self.base, self.words, self.labels, self.fixes, self.calls, self.pointers = base, [], {}, [], [], []

    def here(self):
        return self.base + 4 * len(self.words)

    def label(self, name):
        self.labels[name] = self.here()

    def put(self, *words):
        self.words += [w & 0xFFFFFFFF for w in words]

    def d(self, op, rt, ra, imm):
        self.put(op << 26 | rt << 21 | ra << 16 | imm & 0xFFFF)

    def x(self, op, rt, ra, rb, xo, rc=0):
        self.put(op << 26 | rt << 21 | ra << 16 | rb << 11 | xo << 1 | rc)

    def a(self, op, ft, fa, fb, fc, xo):
        self.put(op << 26 | ft << 21 | fa << 16 | fb << 11 | fc << 6 | xo << 1)

    def li32(self, r, v):
        self.d(15, r, 0, v >> 16)
        self.d(24, r, r, v)

    def pointer(self, r, label):
        self.pointers.append((self.here(), label))
        self.li32(r, 0)

    def b(self, label, link=0):
        self.fixes.append((len(self.words), label))
        self.put(18 << 26 | link)

    def bc(self, bo, bi, label):
        self.fixes.append((len(self.words), label))
        self.put(16 << 26 | bo << 21 | bi << 16)

    def call(self, name):
        self.calls.append((self.here(), [n for _, n in IMPORTS].index(name)))
        self.put(18 << 26 | 1)

    def enter(self, saved=2):
        self.d(37, 1, 1, -32)
        self.put(0x7C0802A6)
        self.d(36, 0, 1, 36)
        for i in range(saved):
            self.d(36, 31 - i, 1, 28 - 4 * i)

    def leave(self, saved=2):
        for i in range(saved):
            self.d(32, 31 - i, 1, 28 - 4 * i)
        self.d(32, 0, 1, 36)
        self.put(0x7C0803A6)
        self.d(14, 1, 1, 32)
        self.put(0x4E800020)

    def done(self):
        for at, label in self.fixes:
            off = self.labels[label] - (self.base + 4 * at)
            self.words[at] |= off & (0x03FFFFFC if self.words[at] >> 26 == 18 else 0xFFFC)
        for at, label in self.pointers:
            i = (at - self.base) // 4
            self.words[i] |= self.labels[label] >> 16
            self.words[i + 1] |= self.labels[label] & 0xFFFF
        return b"".join(struct.pack(">I", w) for w in self.words)


strings, data = {}, bytearray()


def text(s):
    if s not in strings:
        strings[s] = DATA + len(data)
        data.extend(s.encode() + b"\0")
        data.extend(b"\0" * (-len(data) % 4))
    return strings[s]


def number(fmt, *v):
    data.extend(b"\0" * (-len(data) % 8))
    at = DATA + len(data)
    data.extend(struct.pack(">" + fmt, *v))
    return at


def report(c, s):
    c.li32(3, text(s))
    c.put(0x4CC63182)
    c.call("OSReport")


def build(frames):
    c = Code(TEXT)
    c.label("fib")
    c.enter()
    c.d(11, 0, 3, 2)
    c.bc(12, 0, "fib_out")
    c.x(31, 3, 31, 3, 444)
    c.d(14, 3, 3, -1)
    c.b("fib", 1)
    c.x(31, 3, 30, 3, 444)
    c.d(14, 3, 31, -2)
    c.b("fib", 1)
    c.x(31, 3, 3, 30, 266)
    c.label("fib_out")
    c.leave()
    while c.here() < ENTRY:
        c.put(0x60000000)
    c.enter()
    report(c, "test game: hello")
    c.d(14, 3, 0, 20)
    c.b("fib", 1)
    c.x(31, 3, 4, 3, 444)
    report(c, "test game: fib %d")
    c.b("numbers", 1)
    c.pointer(12, "sum")
    c.put(0x7D8903A6)
    c.d(14, 3, 0, 1000)
    c.put(0x4E800421)
    c.x(31, 3, 4, 3, 444)
    report(c, "test game: sum %d")
    c.b("play", 1)
    c.leave()

    c.label("numbers")
    c.enter()
    c.li32(9, number("4f", 1.5, -2.25, 3.0, 0.1))
    c.d(48, 1, 9, 0)
    c.d(48, 2, 9, 4)
    c.d(48, 3, 9, 8)
    c.d(48, 4, 9, 12)
    c.a(59, 5, 1, 2, 3, 29)
    c.a(59, 6, 5, 4, 0, 18)
    c.d(52, 6, 1, 8)
    c.d(32, 4, 1, 8)
    c.put(56 << 26 | 7 << 21 | 9 << 16 | 0)
    c.put(56 << 26 | 8 << 21 | 9 << 16 | 8)
    c.a(4, 9, 7, 8, 8, 29)
    c.put(60 << 26 | 9 << 21 | 1 << 16 | 8)
    c.d(32, 5, 1, 8)
    c.d(32, 6, 1, 12)
    c.li32(7, 0x12345678)
    c.d(14, 8, 0, -77)
    c.x(31, 7, 7, 8, 235)
    c.put(21 << 26 | 7 << 21 | 7 << 16 | 7 << 11 | 3 << 6 | 28 << 1)
    report(c, "test game: numbers %08X %08X %08X %08X")
    c.leave()

    c.label("sum")
    c.d(15, 0, 0, 0)
    c.put(0x7C6903A6)
    c.label("sum_more")
    c.x(31, 0, 0, 3, 266)
    c.d(14, 3, 3, -1)
    c.bc(16, 0, "sum_more")
    c.x(31, 0, 3, 0, 444)
    c.put(0x4E800020)

    c.label("play")
    c.enter()
    if frames:
        c.li32(3, 0)
        c.call("GX2Init")
        data.extend(b"\0" * (-len(data) % 32))
        thread = DATA + len(data)
        data.extend(b"\0" * 0x9000)
        c.li32(3, thread)
        c.pointer(4, "second")
        c.li32(5, 0)
        c.li32(6, 0)
        c.li32(7, thread + 0x9000)
        c.li32(8, 0x8000)
        c.li32(9, 16)
        c.li32(10, 2)
        c.call("OSCreateThread")
        c.li32(3, thread)
        c.call("OSResumeThread")
    c.d(14, 31, 0, 0)
    c.label("play_more")
    if frames:
        c.call("GX2SwapScanBuffers")
        c.d(14, 3, 0, 0)
        c.li32(4, SECOND // 30)
        c.call("OSSleepTicks")
    else:
        c.li32(3, SECOND // 4)
        c.b("wait", 1)
    c.d(14, 31, 31, 1)
    c.x(31, 31, 4, 31, 444)
    report(c, "test game: alive %d")
    c.b("play_more")

    c.label("wait")
    c.enter()
    c.x(31, 3, 4, 3, 444)
    c.d(14, 3, 0, 0)
    c.call("OSSleepTicks")
    c.leave()
    c.label("wait_deeper")
    c.enter()
    c.b("wait", 1)
    c.leave()

    c.label("second")
    c.enter()
    c.d(14, 31, 0, 0)
    c.label("second_more")
    c.li32(3, SECOND // 10)
    c.d(11, 0, 31, 50)
    c.bc(4, 0, "second_deeper")
    c.b("wait", 1)
    c.b("second_on")
    c.label("second_deeper")
    c.b("wait_deeper", 1)
    c.label("second_on")
    c.d(14, 31, 31, 1)
    c.x(31, 31, 4, 31, 444)
    report(c, "test game: second %d")
    c.b("second_more")
    return c


def single(v):
    return struct.unpack(">f", struct.pack(">f", v))[0]


def expected():
    bits = lambda v: struct.unpack(">I", struct.pack(">f", v))[0]
    tenth = single(0.1)
    first = bits(single(single(1.5 * 3.0 - 2.25) / tenth))
    pair = [bits(single(1.5 * 3.0 + 3.0)), bits(single(-2.25 * tenth + tenth))]
    product = 0x12345678 * -77 & 0xFFFFFFFF
    turned = (product << 7 | product >> 25) & 0x1FFFFFF8
    return first, pair, turned


def rpx(c):
    code = c.done()
    names = [b"", b".text", b".rodata", *[b".fimport_" + n.encode() for n in LIBRARIES], b".symtab", b".strtab", b".rela.text", b".shstrtab", b".rplcrcs", b".rplfileinfo"]
    shstr, at = bytearray(), []
    for n in names:
        at.append(len(shstr))
        shstr += n + b"\0"
    strtab, symtab = bytearray(b"\0"), bytearray(16)
    for i, (library, n) in enumerate(IMPORTS):
        symtab += struct.pack(">IIIBBH", len(strtab), SLOTS + 0x1000 * LIBRARIES.index(library) + 8 + 8 * i, 0, 0x12, 0, 3 + LIBRARIES.index(library))
        strtab += n.encode() + b"\0"
    rela = b"".join(struct.pack(">IIi", a, (i + 1) << 8 | 10, 0) for a, i in c.calls)
    for a, label in c.pointers:
        rela += struct.pack(">IIiIIi", a + 2, len(symtab) // 16 << 8 | 5, 0, a + 6, len(symtab) // 16 << 8 | 4, 0)
        symtab += struct.pack(">IIIBBH", len(strtab), c.labels[label], 0, 0x12, 0, 1)
        strtab += label.encode() + b"\0"
    slots = bytes(8 + 8 * len(IMPORTS))
    info = bytearray(0x60)
    struct.pack_into(">I", info, 0, 0xCAFE0402)
    struct.pack_into(">II", info, 0x24, DATA + 0x8000, DATA + 0x8000)
    struct.pack_into(">I", info, 0x2C, 0x100000)
    text_at = 3 + len(LIBRARIES)
    sections = [(0, 0, 0, b"", 0, 0, 0), (1, 6, TEXT, code, 0, 0, 0), (1, 2, DATA, bytes(data), 0, 0, 0)] + [(0x80000002, 6, SLOTS + 0x1000 * i, slots, 0, 0, 0) for i in range(len(LIBRARIES))] + [
                (2, 0, 0, bytes(symtab), text_at + 1, 1, 16), (3, 0, 0, bytes(strtab), 0, 0, 0), (4, 0, 0, rela, text_at, 1, 12), (3, 0, 0, bytes(shstr), 0, 0, 0),
                (0x80000003, 0, 0, bytes(40), 0, 0, 4), (0x80000004, 0, 0, bytes(info), 0, 0, 0)]
    out = bytearray(0x40 + 40 * len(sections))
    out[:0x34] = struct.pack(">4sBBBBB7xHHIIIIIHHHHHH", b"\x7fELF", 1, 2, 1, 0xCA, 0xFE, 0xFE01, 20, 1, ENTRY, 0, 0x40, 0, 0x34, 0, 0, 40, len(sections), names.index(b".shstrtab"))
    for i, (kind, flags, addr, body, link, more, size) in enumerate(sections):
        out += bytes(-len(out) % 0x40)
        struct.pack_into(">10I", out, 0x40 + 40 * i, at[i], kind, flags, addr, len(out) if body else 0, len(body), link, more, 32, size)
        out += body
    return bytes(out)


def main(folder, frames):
    for d in ("code", "content", "meta"):
        os.makedirs(os.path.join(folder, d), exist_ok=True)
    c = build(frames)
    with open(os.path.join(folder, "code", "test.rpx"), "wb") as f:
        f.write(rpx(c))
    with open(os.path.join(folder, "meta", "meta.xml"), "w") as f:
        f.write('<?xml version="1.0" encoding="utf-8"?>\n<menu><title_id type="hexBinary" length="8">%s</title_id></menu>\n' % TITLE)
    first, pair, turned = expected()
    print("test game: hello\ntest game: fib 6765\ntest game: numbers %08X %08X %08X %08X\ntest game: sum 500500" % (first, pair[0], pair[1], turned))


if __name__ == "__main__":
    main(sys.argv[1], "--frames" in sys.argv)
