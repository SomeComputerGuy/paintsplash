#!/usr/bin/env python3
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at http://mozilla.org/MPL/2.0/.
"""Generate the plain recompiled oracle for one RPX and the verifier's tables.

usage: gen_oracle.py RPX OUT [--insns-per-file N] [--skip-recomp]

OUT/gen holds the plain-form recompiled C (WWHD_RECOMP_PLAIN=1: no CR-liveness,
leaf/nonleaf register-local, GQR or raw-store passes; single --ppc-nan-propagation:
PowerPC NaN propagation on) with no port hooks, no mod hooks and no decomp hooks,
produced by the bundled upstream-style translator in recomp/, identified by
--build from the registry in builds.json beside this file. OUT/gen/imports.json
lists every import slot of the RPX. OUT/verify holds image.bin (mkimage.py),
statics.tsv (mkstatics.py), livein.tsv (livein_all.py) and frames.tsv
(frames_all.py) in the layout tools/verify reads (build/gen beside build/verify).
All outputs are game-derived: keep OUT outside any repository (for example on a
RAM disk). The RPX is identified by its SHA-256 against builds.json; an unknown
RPX is refused before any output is created.
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys

sys.dont_write_bytecode = True

HERE = os.path.dirname(os.path.abspath(__file__))


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def run(cmd, env):
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, env=env, check=True)


def main():
    ap = argparse.ArgumentParser(usage=__doc__.strip().splitlines()[2].replace("usage: ", ""))
    ap.add_argument("rpx")
    ap.add_argument("out")
    ap.add_argument("--insns-per-file", type=int, default=30000)
    ap.add_argument("--skip-recomp", action="store_true",
                    help="keep an existing OUT/gen and only regenerate OUT/verify")
    a = ap.parse_args()

    rpx = os.path.abspath(a.rpx)
    out = os.path.abspath(a.out)
    gen_dir = os.path.join(out, "gen")
    verify_dir = os.path.join(out, "verify")
    digest = sha256_of(rpx)
    print("rpx sha256: %s" % digest)

    with open(os.path.join(HERE, "builds.json"), encoding="utf-8") as f:
        builds = json.load(f)
    entry = next((b for b in builds if b["rpx_sha256"] == digest), None)
    if entry is None:
        known = ", ".join("%s %s" % (b["name"], b["rpx_sha256"][:16]) for b in builds)
        sys.exit("rpx %s (SHA-256 %s) is not a known build; known: %s" % (rpx, digest[:16], known))
    if a.skip_recomp:
        if not os.path.isfile(os.path.join(gen_dir, "imports.json")):
            sys.exit("--skip-recomp given but %s does not exist" % os.path.join(gen_dir, "imports.json"))
        if not os.path.isfile(os.path.join(gen_dir, "report.txt")):
            sys.exit("--skip-recomp given but %s does not exist" % os.path.join(gen_dir, "report.txt"))
        with open(os.path.join(gen_dir, "report.txt")) as f:
            first = f.readline().strip()
        if first != "build: %s (title %s)" % (entry["name"], entry["title_id"]):
            sys.exit("--skip-recomp: existing gen is %r, not build %s (title %s); rerun without --skip-recomp"
                     % (first, entry["name"], entry["title_id"]))

    env = dict(os.environ)
    env.update({
        "WWHD_RECOMP_PLAIN": "1",
        "WWHD_RECOMP_CRLIVE": "0",
        "WWHD_RECOMP_LEAF": "0",
        "WWHD_RECOMP_NONLEAF": "0",
        "WWHD_RECOMP_GQR": "0",
        "WWHD_RECOMP_RAWSTORE": "0",
        "WWHD_RECOMP_CR_CHECK": "0",
        "WWHD_RECOMP_LEAF_POISON": "0",
        "WWHD_RECOMP_MOD_HOOKS": "0",
        "PYTHONDONTWRITEBYTECODE": "1",
    })
    os.makedirs(verify_dir, exist_ok=True)
    py = sys.executable
    if not a.skip_recomp:
        run([py, "-I", "-B", os.path.join(HERE, "recomp", "recomp.py"), rpx, gen_dir,
             "--ppc-nan-propagation", "--build", entry["name"], "--insns-per-file", str(a.insns_per_file)], env)
    run([py, "-I", "-B", os.path.join(HERE, "mkimage.py"), rpx, os.path.join(verify_dir, "image.bin")], env)
    run([py, "-I", "-B", os.path.join(HERE, "mkstatics.py"), rpx, os.path.join(verify_dir, "statics.tsv")], env)
    run([py, "-I", "-B", os.path.join(HERE, "livein_all.py"), gen_dir, os.path.join(verify_dir, "livein.tsv")], env)
    run([py, "-I", "-B", os.path.join(HERE, "frames_all.py"), gen_dir, rpx, os.path.join(verify_dir, "frames.tsv")], env)

    fails = []

    def check(label, ok, detail):
        print("%s %s %s" % ("PASS" if ok else "FAIL", label, detail))
        if not ok:
            fails.append(label)

    with open(os.path.join(gen_dir, "imports.json")) as f:
        imports = json.load(f)
    kinds = {}
    for imp in imports:
        kinds[imp["kind"]] = kinds.get(imp["kind"], 0) + 1
    sys.path.insert(0, HERE)
    from rpx import Rpx
    expected_slots = {s.value for s in Rpx(rpx).symbols if s.import_lib and s.type != 3}
    got_slots = {imp["slot"] for imp in imports}
    check("imports.json", bool(imports) and got_slots == expected_slots,
          "%d imports, kinds %s, %d RPX import slots" % (len(imports), kinds, len(expected_slots)))

    with open(os.path.join(gen_dir, "report.txt")) as f:
        report = f.read()
    print(report, end="")
    check("report: NaN propagation on", "PowerPC NaN propagation: on" in report, "")
    check("report: no leaf/nonleaf passes", "registers in locals" not in report, "")
    check("ppc_nan.h emitted", os.path.isfile(os.path.join(gen_dir, "ppc_nan.h")), "")

    code_files = sorted(f for f in os.listdir(gen_dir) if f.startswith("code_") and f.endswith(".c"))
    import re
    locals_re = re.compile(r"(?:uint32_t|uint64_t|double) [rf]\d+(?:_[01])? = c->|uint8_t cr\d+ = c->cr\[")
    crlive_re = re.compile(r"\b(?:cr_set_[suf]|cr0_rc)_m\(")
    rawstore_re = re.compile(r"\bfw\d+\b")
    locals_markers = 0
    hook_markers = 0
    crlive_markers = 0
    rawstore_markers = 0
    for name in code_files:
        with open(os.path.join(gen_dir, name)) as f:
            text = f.read()
        locals_markers += len(locals_re.findall(text))
        hook_markers += text.count("ppc_host_call(c, hook_") + text.count("ppc_host_call(c, site_")
        hook_markers += text.count("PPC_MOD_HOOK(")
        crlive_markers += len(crlive_re.findall(text))
        rawstore_markers += len(rawstore_re.findall(text))
    total = sum(os.path.getsize(os.path.join(gen_dir, f)) for f in code_files)
    check("plain form (no register locals)", locals_markers == 0,
          "%d code files, %d bytes, %d register-local declarations" % (len(code_files), total, locals_markers))
    check("no port/mod/site hooks in code", hook_markers == 0, "%d hook call sites" % hook_markers)
    check("plain form (no masked CR writers)", crlive_markers == 0, "%d masked CR writers" % crlive_markers)
    check("plain form (no raw-store fw stores)", rawstore_markers == 0, "%d raw-store fw stores" % rawstore_markers)
    funcs_path = os.path.join(gen_dir, "funcs.h")
    funcs_ok = os.path.isfile(funcs_path)
    if funcs_ok:
        with open(funcs_path) as f:
            funcs_ok = "#define PPC_GQR_STATIC_FLOAT" not in f.read()
    check("plain form (no GQR static-float define)", funcs_ok, "")

    for name in ("image.bin", "statics.tsv", "livein.tsv", "frames.tsv"):
        path = os.path.join(verify_dir, name)
        size = os.path.getsize(path) if os.path.exists(path) else -1
        lines = ""
        if name.endswith(".tsv") and size >= 0:
            with open(path) as f:
                lines = "%d lines, " % sum(1 for _ in f)
        check(name, size > 0, "%s%d bytes" % (lines, size))

    if fails:
        sys.exit("oracle checks failed: %s" % ", ".join(fails))
    print("oracle ready: %s (gen=%s, verify=%s)" % (out, gen_dir, verify_dir))


if __name__ == "__main__":
    main()
