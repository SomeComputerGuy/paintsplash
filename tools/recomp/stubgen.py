#!/usr/bin/env python3
import glob
import os
import re
import sys

here = os.path.dirname(os.path.abspath(__file__))
root = os.path.normpath(os.path.join(here, "..", ".."))


def hook_lists():
    hooks, sites = set(), set()
    files = [os.path.join(here, "hooks.txt")] + sorted(glob.glob(os.path.join(glob.escape(here), "hooks_*.txt")))
    for hp in files:
        for line in open(hp):
            line = line.split("#")[0].strip()
            if line.startswith("@"):
                sites.add(int(line[1:], 16))
            elif line:
                hooks.add(int(line, 16))
    return hooks, sites


def runtime_refs():
    funcs = set()
    pat = re.compile(r"\bf_([0-9A-F]{8})(?:_orig)?\b")
    for ext in ("c", "cpp", "h", "mm"):
        for p in glob.glob(os.path.join(glob.escape(root), "runtime", "src", "**", "*." + ext), recursive=True):
            with open(p, errors="replace") as f:
                funcs.update(int(m, 16) for m in pat.findall(f.read()))
    return funcs


def main(outdir):
    os.makedirs(outdir, exist_ok=True)
    hooks, sites = hook_lists()
    funcs = sorted(runtime_refs() | hooks)
    with open(os.path.join(outdir, "funcs.h"), "w") as f:
        f.write('#pragma once\n#include "ppc.h"\n\n')
        for e in funcs:
            f.write("void f_%08X(Cpu* __restrict c);\n" % e)
        for e in sorted(hooks):
            f.write("void f_%08X_orig(Cpu* __restrict c);\nvoid hook_%08X(Cpu* c);\n" % (e, e))
        for e in sorted(sites):
            f.write("void site_%08X(Cpu* c);\n" % e)
    with open(os.path.join(outdir, "code_000.c"), "w") as f:
        f.write('#include "funcs.h"\n\n/* stub: written by tools/recomp/stubgen.py, not game code */\n')
        for e in funcs:
            if e in hooks:
                f.write("void f_%08X(Cpu* __restrict c) { ppc_host_call(c, hook_%08X); }\n" % (e, e))
                f.write("void f_%08X_orig(Cpu* __restrict c) { ppc_unimplemented(c, 0x%08Xu, 0); }\n" % (e, e))
            else:
                f.write("void f_%08X(Cpu* __restrict c) { ppc_unimplemented(c, 0x%08Xu, 0); }\n" % (e, e))
        f.write("\nvoid stubgen_sites(Cpu* c) {\n")
        for e in sorted(sites):
            f.write("    ppc_host_call(c, site_%08X);\n" % e)
        f.write("}\n")
    with open(os.path.join(outdir, "table.c"), "w") as f:
        f.write('#include "funcs.h"\n#include "recomp_table.h"\n\n')
        f.write("static const RecompEntry recomp_funcs[] = {\n")
        for e in funcs:
            f.write("    {0x%08Xu, f_%08X},\n" % (e, e))
        f.write("};\nconst RecompEntry* g_recomp_funcs = recomp_funcs;\nunsigned g_recomp_func_count = %d;\n\n" % len(funcs))
        f.write("static const RecompImport recomp_imports[] = {{0, 0, \"\", \"\", 0, 0}};\n")
        f.write("const RecompImport* g_recomp_imports = recomp_imports;\nunsigned g_recomp_import_count = 0;\n")
        f.write("uint32_t g_recomp_entry_point = 0u;\n")
    with open(os.path.join(outdir, "imports.c"), "w") as f:
        f.write('#include "funcs.h"\n')
    with open(os.path.join(outdir, "report.txt"), "w") as f:
        f.write("stub from stubgen.py: %d stub functions, %d hooks, %d sites\n" % (len(funcs), len(hooks), len(sites)))
    print("wrote %s: %d stub functions, %d hooks, %d sites" % (outdir, len(funcs), len(hooks), len(sites)))


if __name__ == "__main__":
    args = sys.argv[1:]
    if len(args) != 1:
        sys.exit("usage: stubgen.py OUTDIR")
    main(args[0])
