#!/usr/bin/env python3
"""Statically recompile a Wii U RPX into C.

usage: recomp.py game/code/main.rpx OUTDIR [--insns-per-file N] [--decomp-hooks FILE]

Output:
  OUTDIR/funcs.h         prototypes of every recompiled function and import
  OUTDIR/code_NNN.c      recompiled functions
  OUTDIR/table.c         guest address -> host function table
  OUTDIR/imports.c       weak default implementations of imported functions
  OUTDIR/imports.json    import slot addresses (for the runtime loader)
  OUTDIR/report.txt      statistics and unhandled instructions
"""
import bisect
import collections
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(__file__))
from analyze import Program, no_fallthrough, branch_target
from ppc2c import pass_on, translate, Unhandled
from rpx import R_PPC_ADDR16_HA, R_PPC_ADDR16_LO, R_PPC_ADDR16_HI
import crlive
import leaflocal
import rawstore

CRLIVE = pass_on("WWHD_RECOMP_CRLIVE")
LEAF = pass_on("WWHD_RECOMP_LEAF")
NONLEAF = pass_on("WWHD_RECOMP_NONLEAF")
GQR_STATIC = pass_on("WWHD_RECOMP_GQR")
RAWSTORE = pass_on("WWHD_RECOMP_RAWSTORE")
CR_CHECK = os.environ.get("WWHD_RECOMP_CR_CHECK", "0") == "1"
RPX_LIMITS = dict(file=32 << 20, section=32 << 20, inflated=64 << 20,
                  sections=128, symbols=8192, relocations=500000,
                  name=1024, name_bytes=1 << 20)
BUILDS_RE = re.compile(r"^#\s*builds:\s*(.+)$", re.I)
BUILD_BY_ENTRY = {0x0267B084: "CS-USA", 0x0267B160: "CS-EUR", 0x028EA120: "USA",
                  0x028EA9E0: "EUR", 0x028EAC00: "JPN"}


def c_ident(s):
    return re.sub(r"[^A-Za-z0-9_]", "_", s)


# imported data objects get runtime-owned storage at fixed addresses
DATA_IMPORT_BASE = 0xC1000000
DATA_IMPORT_STRIDE = 0x1000


class Recompiler:
    def __init__(self, path, decomp_hooks=None):
        self.p = Program(path, rpx_limits=RPX_LIMITS)
        self.cr_stats = [0, 0]
        self.raw_stores = 0
        self.single_stores = 0
        self.leaf_count = 0
        self.nonleaf_count = 0
        self.p.discover()
        self.entries = set(self.p.entries)
        self.imports = {}  # slot address -> (lib, name, kind)
        self.data_import_addr = {}  # slot address -> runtime storage address
        for sym in self.p.rpx.symbols:
            if sym.import_lib and sym.type != 3:  # skip section symbols
                self.imports[sym.value] = (sym.import_lib, sym.name, sym.import_kind)
        for i, slot in enumerate(sorted(s for s, v in self.imports.items() if v[2] == "d")):
            self.data_import_addr[slot] = DATA_IMPORT_BASE + i * DATA_IMPORT_STRIDE
        self._imm_overrides()
        # game functions replaced by runtime hooks (tools/recomp/hooks.txt: one hex address per line)
        # plus optional extra lists (hooks_*.txt, e.g. debug probes)
        import glob
        here = os.path.dirname(os.path.abspath(__file__))
        self.hooks = set()
        # "@ADDR": instruction-level hook; site_ADDR(c) runs just before the instruction at ADDR
        # (also when ADDR is reached by a branch), so it can adjust what that instruction uses
        self.sites = set()
        for hp in [os.path.join(here, "hooks.txt")] + sorted(glob.glob(os.path.join(here, "hooks_*.txt"))):
            if not os.path.exists(hp):
                continue
            build = BUILD_BY_ENTRY.get(self.p.entry, "USA")
            for line in open(hp):
                m = BUILDS_RE.match(line.strip())
                if m:
                    only = [s.strip().lower() for s in re.split(r"[,\s]+", m.group(1)) if s.strip()]
                    if build.lower() not in only:
                        break
                    continue
                text = line.split("#")[0].strip()
                if text.startswith("@"):
                    self.sites.add(int(text[1:], 16))
                elif text:
                    self.hooks.add(int(text, 16))
        self._fixpoint()
        self.decomp_hooks_file = decomp_hooks
        self.decomp, self.decomp_kept = set(), []
        if decomp_hooks:
            self._decomp_hooks(decomp_hooks)

    def _decomp_hooks(self, path):
        for raw in open(path, encoding="utf-8"):
            line = raw.strip()
            if not line:
                continue
            if line.startswith("#"):
                if "moved-site" in line or "hooked-body" in line:
                    raise SystemExit("%s: %s is not supported by this recompiler (plain decomp mode only)" % (path, line))
                continue
            token = line.split()[0]
            if token.startswith("@"):
                raise SystemExit("%s: instruction-level entries are not allowed in a decomp hook list" % path)
            addr = int(token, 16)
            if addr in self.hooks:
                raise SystemExit("%s: %08X is already a runtime hook" % (path, addr))
            if addr not in self.entries:
                self.decomp_kept.append((addr, "not a function entry"))
                continue
            sites = sorted(s for s in self.sites if addr <= s < self.func_end(addr))
            if sites:
                self.decomp_kept.append((addr, "contains instruction hook @%08X" % sites[0]))
                continue
            self.decomp.add(addr)
        if not self.decomp and not self.decomp_kept:
            raise SystemExit("--decomp-hooks: %s lists no functions" % path)
        self.hooks |= self.decomp

    def _imm_overrides(self):
        """Resolve the immediates of instructions referencing imported symbols."""
        self.imm_override = {}
        for sec, addr, typ, sym, add in self.p.rpx.relocs:
            if not sym.import_lib or sec.name != ".text":
                continue
            s = (self.data_import_addr.get(sym.value, sym.value) + add) & 0xFFFFFFFF
            v = {R_PPC_ADDR16_HA: ((s + 0x8000) >> 16) & 0xFFFF,
                 R_PPC_ADDR16_LO: s & 0xFFFF,
                 R_PPC_ADDR16_HI: s >> 16}.get(typ)
            if v is not None:
                self.imm_override[addr & ~3] = v

    def _bounds(self):
        self.sorted_entries = sorted(self.entries)

    def func_of(self, a):
        i = bisect.bisect_right(self.sorted_entries, a) - 1
        return self.sorted_entries[i] if i >= 0 else None

    def func_end(self, start):
        i = bisect.bisect_right(self.sorted_entries, start)
        return self.sorted_entries[i] if i < len(self.sorted_entries) else self.p.text_hi

    def _fixpoint(self):
        """Branch targets that land inside another function become entries."""
        rounds = 0
        while True:
            self._bounds()
            new = set()
            for i, w in enumerate(self.p.words):
                a = self.p.text_lo + 4 * i
                t = branch_target(a, w)
                if t is None or not self.p.in_text(t) or t in self.entries:
                    continue
                if self.func_of(t) != self.func_of(a):
                    new.add(t)
            rounds += 1
            if not new:
                break
            self.entries |= new
        self.fixpoint_rounds = rounds
        self._bounds()

    # --- callbacks used by ppc2c.translate ---
    def branch(self, addr, tgt):
        if addr in self.p.import_calls:  # tail call into an imported function
            lib, name, slot = self.p.import_calls[addr]
            self.used_imports.add(slot)
            return "MUSTTAIL return %s(c);" % self.imp_name(slot)
        if addr in self.p.undef_calls:
            return "ppc_undef_call(c, 0x%08Xu); return;" % addr
        if tgt in self.p.data_words:
            return ""
        if self.cur_start <= tgt < self.cur_end:
            self.labels.add(tgt)
            if tgt <= addr:
                self.loop_heads.add(tgt)
            return "goto L_%08X;" % tgt
        if tgt in self.entries:
            return "MUSTTAIL return f_%08X(c);" % tgt
        return "c->pc = 0x%08Xu; MUSTTAIL return ppc_dispatch(c);" % tgt

    def call(self, addr, tgt):
        if addr in self.p.import_calls:
            lib, name, slot = self.p.import_calls[addr]
            self.used_imports.add(slot)
            return "%s(c);" % self.imp_name(slot)
        if addr in self.p.undef_calls:
            return "ppc_undef_call(c, 0x%08Xu);" % addr
        if tgt == addr + 4:
            if self.p.word(addr) >> 26 == 18 and tgt == self.cur_end:
                self.terminated = True
                if tgt in self.entries:
                    return "MUSTTAIL return f_%08X(c);" % tgt
                return "c->pc = 0x%08Xu; MUSTTAIL return ppc_dispatch(c);" % tgt
            return ""
        if tgt in self.entries:
            return "f_%08X(c);" % tgt
        return "c->pc = 0x%08Xu; ppc_dispatch(c);" % tgt

    def ret(self):
        return "return;"

    def indirect_jump(self, addr):
        jt = self.p.jump_tables.get(addr)
        if jt:
            base, count, size = jt
            cases = []
            for i in range(count):
                slot = base + size * i
                if self.cur_start <= slot < self.cur_end:
                    self.labels.add(slot)
                    if slot <= addr:
                        self.loop_heads.add(slot)
                    cases.append("case 0x%08Xu: goto L_%08X;" % (slot, slot))
            return "switch (c->ctr) { %s } c->pc = c->ctr; MUSTTAIL return ppc_dispatch(c);" % " ".join(cases)
        return "c->pc = c->ctr; MUSTTAIL return ppc_dispatch(c);"

    def imp_name(self, slot):
        lib, name, kind = self.imports[slot]
        return "imp_%s_%s" % (c_ident(lib.replace(".rpl", "")), c_ident(name))

    # --- emission ---
    def emit_function(self, start):
        self.cur_start, self.cur_end = start, self.func_end(start)
        self.labels = set()
        self.terminated = False
        self.loop_heads = set()  # targets of backward branches
        body = []
        for a in range(start, self.cur_end, 4):
            if a in self.p.data_words:
                continue
            w = self.p.word(a)
            try:
                s = translate(a, w, self)
            except Unhandled as e:
                self.unhandled[str(e)] += 1
                s = "ppc_unimplemented(c, 0x%08Xu, 0x%08Xu);" % (a, w)
            body.append((a, w, s))
        # restrict: guest memory never aliases the register file, so the compiler may keep
        # registers in host registers across guest loads/stores
        hooked = start in self.hooks
        plain = hooked or any(a in self.sites for a, _, _ in body)
        if CRLIVE and not plain:
            live_after, fields = crlive.analyze(body, self.cur_start, self.cur_end, self.p.jump_tables, branch_target, self.sites)
            body = [(a, w, crlive.rewrite(s, fields[i], live_after[i], CR_CHECK, a)) for i, (a, w, s) in enumerate(body)]
            self.cr_stats[0] += sum(1 for f in fields if f is not None)
            self.cr_stats[1] += sum(1 for i, f in enumerate(fields) if f is not None and (live_after[i] >> (4 * f)) & 0xF == 0)
        elif CRLIVE and CR_CHECK:
            body = [(a, w, crlive.rewrite(s, None, 0, True, a)) for a, w, s in body]
        raws = set()
        if RAWSTORE:
            body, raws = rawstore.transform(body, self.labels, self.sites)
            self.raw_stores += sum(1 for _, _, s in body if "st32(ea, fw" in s)
            self.single_stores += sum(1 for _, _, s in body if "st32(ea, f32_as_u32((float)" in s)
        fname = "f_%08X_orig" % start if hooked else "f_%08X" % start
        out = []
        if hooked:
            # runtime hook: callers reach hook_X, which may call the original code (f_X_orig)
            out.append("void f_%08X(Cpu* __restrict c) { hook_%08X(c); }\n" % (start, start))
        out += ["void %s(Cpu* __restrict c) {" % fname, "    PPC_ENTER(0x%08Xu);" % start]
        if raws:
            out.append("    uint32_t %s;" % ", ".join("fw%d" % n for n in sorted(raws)))
        tail_wb = ""
        stmts = [s for _, _, s in body]
        if LEAF and not plain and leaflocal.eligible(stmts):
            prologue, stmts, tail_wb = leaflocal.transform(stmts)
            body = [(a, w, s) for (a, w, _), s in zip(body, stmts)]
            out += ["    %s" % p for p in prologue]
            self.leaf_count += 1
        elif NONLEAF and not plain:
            done = leaflocal.transform_nonleaf(stmts, [a for a, _, _ in body])
            if done:
                prologue, stmts, tail_wb = done
                body = [(a, w, s) for (a, w, _), s in zip(body, stmts)]
                out += ["    %s" % p for p in prologue]
                self.nonleaf_count += 1
        for a, w, s in body:
            if a in self.loop_heads:
                # guest loops may wait for another core's store (spin locks, flags): without this the
                # C compiler is free to load once and spin forever
                out.append("L_%08X: PPC_LOOP_HEAD();" % a)
            elif a in self.labels:
                out.append("L_%08X: ;" % a)
            if a in self.sites:
                out.append("    site_%08X(c);" % a)
            out.append("    %s /* %08X: %08X */" % (s, a, w))
        # fall through into the next function
        if self.cur_end < self.p.text_hi and not self.terminated:
            # code falling into a hooked function continues with its original code
            nxt = "f_%08X_orig" % self.cur_end if self.cur_end in self.hooks else "f_%08X" % self.cur_end
            out.append("    %sMUSTTAIL return %s(c);" % (tail_wb + " " if tail_wb else "", nxt))
        elif not self.terminated and not (body and no_fallthrough(body[-1][1])):
            out.append("    ppc_unimplemented(c, 0x%08Xu, 0); /* fell off end of text */" % self.cur_end)
        out.append("}")
        return "\n".join(out), len(body)

    def run(self, outdir, per_file):
        os.makedirs(outdir, exist_ok=True)
        self.unhandled = collections.Counter()
        self.used_imports = set()
        self.imm_override = self.imm_override
        files, cur, n = [], [], 0
        for start in self.sorted_entries:
            src, count = self.emit_function(start)
            cur.append(src)
            n += count
            if n >= per_file:
                files.append(cur)
                cur, n = [], 0
        if cur:
            files.append(cur)
        for i, funcs in enumerate(files):
            with open(os.path.join(outdir, "code_%03d.c" % i), "w") as f:
                f.write('#include "funcs.h"\n\n')
                f.write("\n\n".join(funcs))
                f.write("\n")
        self.write_headers(outdir)
        self.write_report(outdir, len(files))

    def static_float_gqrs(self):
        written = set()
        for a in range(self.p.text_lo, self.p.text_hi, 4):
            w = self.p.word(a)
            if w >> 26 == 31 and (w >> 1) & 0x3FF == 467:
                spr = ((w >> 16) & 31) | (((w >> 11) & 31) << 5)
                if 912 <= spr <= 919 or 896 <= spr <= 903:
                    written.add((spr - 912) if spr >= 912 else (spr - 896))
        return sum(1 << n for n in (0, 1) if n not in written)

    def write_headers(self, outdir):
        func_slots = sorted(s for s, (lib, name, kind) in self.imports.items() if kind == "f")
        with open(os.path.join(outdir, "funcs.h"), "w") as f:
            gqr = ("#define PPC_GQR_STATIC_FLOAT 0x%02X\n" % self.static_float_gqrs()
                   if GQR_STATIC else "")
            f.write('#pragma once\n%s%s#include "ppc.h"\n\n' % ("#define PPC_CR_CHECK 1\n" if CR_CHECK else "", gqr))
            for e in self.sorted_entries:
                f.write("void f_%08X(Cpu* __restrict c);\n" % e)
            f.write("\n/* hooked functions: hook_X is implemented in the runtime, f_X_orig is the game's code */\n")
            for e in sorted(self.hooks):
                f.write("void f_%08X_orig(Cpu* __restrict c);\nvoid hook_%08X(Cpu* c);\n" % (e, e))
            if self.decomp_kept:
                for a, _ in self.decomp_kept:
                    f.write("void f_%08X_orig(Cpu* __restrict c);\n" % a)
            f.write("\n/* instruction-level hooks (\"@ADDR\" in hooks.txt), run before the instruction at ADDR */\n")
            for e in sorted(self.sites):
                f.write("void site_%08X(Cpu* c);\n" % e)
            f.write("\n/* imported functions */\n")
            for s in func_slots:
                f.write("void %s(Cpu* c);\n" % self.imp_name(s))
        with open(os.path.join(outdir, "table.c"), "w") as f:
            f.write('#include "funcs.h"\n#include "recomp_table.h"\n\n')
            f.write("static const RecompEntry funcs[] = {\n")
            for e in self.sorted_entries:
                f.write("    {0x%08Xu, f_%08X},\n" % (e, e))
            f.write("};\nconst RecompEntry* g_recomp_funcs = funcs;\nunsigned g_recomp_func_count = %d;\n\n" % len(self.sorted_entries))
            f.write("static const RecompImport imports[] = {\n")
            for s, (lib, name, kind) in sorted(self.imports.items()):
                fn = self.imp_name(s) if kind == "f" else "0"
                addr = self.data_import_addr.get(s, s)
                f.write('    {0x%08Xu, 0x%08Xu, "%s", "%s", %d, %s},\n' % (s, addr, lib, name, kind == "f", fn))
            f.write("};\nconst RecompImport* g_recomp_imports = imports;\nunsigned g_recomp_import_count = %d;\n" % len(self.imports))
            f.write("uint32_t g_recomp_entry_point = 0x%08Xu;\n" % self.p.entry)
            self.write_decomp(f, outdir)
        with open(os.path.join(outdir, "imports.c"), "w") as f:
            f.write('#include "funcs.h"\n\nvoid hle_unimplemented(Cpu* c, const char* lib, const char* name);\n\n')
            for s in func_slots:
                lib, name, _ = self.imports[s]
                f.write('__attribute__((weak)) void %s(Cpu* c) { hle_unimplemented(c, "%s", "%s"); }\n' % (
                    self.imp_name(s), lib, name))
        with open(os.path.join(outdir, "imports.json"), "w") as f:
            json.dump([{"slot": s, "lib": l, "name": n, "kind": k} for s, (l, n, k) in sorted(self.imports.items())], f, indent=1)

    def write_decomp(self, f, outdir):
        for a, why in sorted(self.decomp_kept):
            if a in self.entries:
                f.write("void f_%08X_orig(Cpu* __restrict c) { f_%08X(c); }\n" % (a, a))
            else:
                f.write("void f_%08X_orig(Cpu* __restrict c) { ppc_unimplemented(c, 0x%08Xu, 0); }\n" % (a, a))
        kept = sorted(a for a, _ in self.decomp_kept)
        f.write("const uint32_t g_recomp_decomp_kept[] = {%s};\n" % (", ".join("0x%08Xu" % a for a in kept) or "0u"))
        f.write("const unsigned g_recomp_decomp_kept_count = %d;\n" % len(kept))
        calls = sorted((a, slot) for a, (_, _, slot) in self.p.import_calls.items())
        f.write("const uint32_t g_recomp_decomp_import_calls[][2] = {%s};\n" % (
            ", ".join("{0x%08Xu, 0x%08Xu}" % c for c in calls) or "{0u, 0u}"))
        f.write("const unsigned g_recomp_decomp_import_call_count = %d;\n" % len(calls))
        if self.decomp_hooks_file:
            import shutil
            shutil.copyfile(self.decomp_hooks_file, os.path.join(outdir, "decomp_hooks.txt"))

    def write_report(self, outdir, nfiles):
        with open(os.path.join(outdir, "report.txt"), "w") as f:
            f.write("functions: %d\nfiles: %d\nfixpoint rounds: %d\n" % (len(self.sorted_entries), nfiles, self.fixpoint_rounds))
            f.write("imports used: %d of %d\n" % (len(self.used_imports), len(self.imports)))
            f.write("CR writers masked: %d, dead stores dropped: %d\n" % (self.cr_stats[0], self.cr_stats[1]))
            f.write("raw lfs->stfs copies (rawstore.py): %d, stores of single results: %d\n" % (self.raw_stores, self.single_stores))
            f.write("register locals: %d leaf, %d non-leaf functions\n" % (self.leaf_count, self.nonleaf_count))
            if self.decomp_hooks_file:
                f.write("decomp build: %d functions decompiled, %d kept\n" % (len(self.decomp), len(self.decomp_kept)))
                for a, why in sorted(self.decomp_kept):
                    f.write("  kept %08X: %s\n" % (a, why))
            f.write("embedded data words skipped: %d\n" % len(self.p.data_words))
            f.write("unhandled instruction kinds:\n")
            for k, v in self.unhandled.most_common():
                f.write("  %6d  %s\n" % (v, k))
        print(open(os.path.join(outdir, "report.txt")).read())


if __name__ == "__main__":
    per = 30000
    if "--insns-per-file" in sys.argv:
        per = int(sys.argv[sys.argv.index("--insns-per-file") + 1])
    decomp_hooks = None
    if "--decomp-hooks" in sys.argv:
        decomp_hooks = sys.argv[sys.argv.index("--decomp-hooks") + 1]
    positional = []
    skip = False
    for a in sys.argv[1:]:
        if skip:
            skip = False
        elif a in ("--insns-per-file", "--decomp-hooks"):
            skip = True
        elif not a.startswith("--"):
            positional.append(a)
    Recompiler(positional[0], decomp_hooks=decomp_hooks).run(positional[1], per)
