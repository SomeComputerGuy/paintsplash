"""Wii U RPX/RPL container: sections, symbols, relocations."""
import struct
import zlib

SHT_SYMTAB, SHT_RELA, SHT_NOBITS = 2, 4, 8
SHT_RPL_IMPORTS = 0x80000002
SHF_RPL_ZLIB = 0x08000000

R_PPC_ADDR32, R_PPC_ADDR16_LO, R_PPC_ADDR16_HI, R_PPC_ADDR16_HA, R_PPC_REL24 = 1, 4, 5, 6, 10
SHF_ALLOC = 2


class Section:
    pass


class Symbol:
    pass


class Rpx:
    def __init__(self, path):
        with open(path, "rb") as stream:
            d = stream.read()
        self.entry, = struct.unpack_from(">I", d, 0x18)
        shoff, = struct.unpack_from(">I", d, 0x20)
        shentsize, shnum, shstrndx = struct.unpack_from(">HHH", d, 0x2E)
        self.sections = []
        for i in range(shnum):
            s = Section()
            (s.name_off, s.type, s.flags, s.addr, s.offset, s.file_size,
             s.link, s.info, s.align, s.entsize) = struct.unpack_from(">10I", d, shoff + i * shentsize)
            s.index = i
            if s.type == SHT_NOBITS or s.file_size == 0:
                s.data = b""
                s.size = s.file_size
            else:
                raw = d[s.offset:s.offset + s.file_size]
                if s.flags & SHF_RPL_ZLIB:
                    raw = zlib.decompress(raw[4:])
                s.data = raw
                s.size = len(raw)
            self.sections.append(s)
        shstr = self.sections[shstrndx].data
        for s in self.sections:
            s.name = _cstr(shstr, s.name_off)
        self.by_name = {s.name: s for s in self.sections}
        self._load_symbols()
        self._load_relocs()

    def _load_symbols(self):
        self.symbols = []
        for s in self.sections:
            if s.type != SHT_SYMTAB:
                continue
            strtab = self.sections[s.link].data
            for j in range(len(s.data) // 16):
                sym = Symbol()
                name, sym.value, sym.size, info, _other, sym.shndx = struct.unpack_from(">IIIBBH", s.data, j * 16)
                sym.name = _cstr(strtab, name)
                sym.type, sym.bind = info & 0xF, info >> 4
                sym.section = self.sections[sym.shndx] if 0 < sym.shndx < len(self.sections) else None
                sym.import_lib = None
                if sym.section is not None and sym.section.type == SHT_RPL_IMPORTS:
                    sym.import_lib = sym.section.name.split("_", 1)[1]
                    sym.import_kind = sym.section.name[1]
                self.symbols.append(sym)

    def _load_relocs(self):
        """list of (target section, offset-address, type, symbol, addend)"""
        self.relocs = []
        for s in self.sections:
            if s.type != SHT_RELA:
                continue
            target = self.sections[s.info]
            for k in range(len(s.data) // 12):
                off, info, addend = struct.unpack_from(">IIi", s.data, k * 12)
                self.relocs.append((target, off, info & 0xFF, self.symbols[info >> 8], addend))


    def apply_internal_relocations(self):
        """Write what the system loader writes for relocations to the module's own (defined, not imported)
        symbols: R_PPC_ADDR32 and R_PPC_ADDR16_LO/HI/HA into allocated sections. The game is linked at its load
        address, so for an unmodified RPX the section bytes already hold these values. A randomizer of the upstream port's game
        redirects function-table entries and data pointers by editing only the relocation addends, so its
        section bytes keep the vanilla pointers (issue #383). The runtime loader (runtime/src/core.cpp
        load_rpx) does the same. Returns {address: (old bytes, new bytes)} of every place that changed."""
        changed = {}
        buffers = {}
        for sec, off, typ, sym, addend in self.relocs:
            if typ not in (R_PPC_ADDR32, R_PPC_ADDR16_LO, R_PPC_ADDR16_HI, R_PPC_ADDR16_HA):
                continue
            if sym.import_lib or sym.shndx == 0 or sym.section is None:
                continue
            if not sec.flags & SHF_ALLOC or sec.type == SHT_NOBITS or not sec.data:
                continue
            value = (sym.value + addend) & 0xFFFFFFFF
            if typ == R_PPC_ADDR32:
                new, n = struct.pack(">I", value), 4
            else:
                n = 2
                new = struct.pack(">H", {R_PPC_ADDR16_LO: value & 0xFFFF, R_PPC_ADDR16_HI: value >> 16,
                                         R_PPC_ADDR16_HA: ((value + 0x8000) >> 16) & 0xFFFF}[typ])
            pos = off - sec.addr
            if pos < 0 or pos + n > len(sec.data):
                raise ValueError("RPX relocation at %08X lies outside section %s" % (off, sec.name))
            buf = buffers.get(sec.index)
            old = bytes(buf[pos:pos + n]) if buf is not None else sec.data[pos:pos + n]
            if old == new:
                continue
            if buf is None:
                buf = buffers[sec.index] = bytearray(sec.data)
            buf[pos:pos + n] = new
            changed[off] = (changed.get(off, (old,))[0], new)
        for index, buf in buffers.items():
            self.sections[index].data = bytes(buf)
        return changed


def _cstr(buf, off):
    return buf[off:buf.index(b"\0", off)].decode("utf-8", "replace")
