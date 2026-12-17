#!/usr/bin/env python3
import argparse
import collections
import concurrent.futures
import glob
import json
import os
import re
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)

NO_GAME_STR = "paintsplash-nogame-"


def unit_specs(src):
    vdir = os.path.join(src, "tools", "verify")
    if os.path.isfile(os.path.join(vdir, "specfile.py")):
        import importlib.util
        spec = importlib.util.spec_from_file_location("decomp_specfile", os.path.join(vdir, "specfile.py"))
        specfile = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(specfile)
        udir = os.path.join(vdir, "units")
        return [(name.replace("\\", "/").replace("/", "__"), specfile.expanded_lines(os.path.join(udir, name + ".txt")))
                for name in specfile.gated_specs(udir)]
    out = []
    for f in sorted(glob.glob(os.path.join(glob.escape(vdir), "units", "*.txt"))):
        with open(f, encoding="utf-8", errors="replace") as fh:
            out.append((os.path.basename(f)[:-4], fh.read().splitlines()))
    return out


def spec_files(src):
    return [p for p in glob.glob(os.path.join(glob.escape(src), "tools", "verify", "units", "**", "*.txt"), recursive=True)]


VERIFY_ONLY = "tools/verify/units/"


FRAMEXACT = re.compile(r"^\s*framexact\s+([0-9A-Fa-f]{8})\b")


def frame_exact(src):
    return {int(m.group(1), 16) for _, lines in unit_specs(src) for line in lines
            for m in [FRAMEXACT.match(line.split("#")[0])] if m}


def read_units(src):
    units, skipped = {}, []
    for u, lines in unit_specs(src):
        srcs = []
        for line in lines:
            t = line.split("#")[0].split()
            if t and t[0] == "src":
                srcs += [x for x in t[1:] if x not in srcs]
        if not srcs:
            continue
        own = [x for x in srcs if x.replace("\\", "/").startswith(VERIFY_ONLY)]
        missing = [x for x in srcs if not os.path.isfile(os.path.join(src, x))]
        if own:
            skipped.append((u, "verify-only source %s" % " ".join(own)))
        elif missing:
            skipped.append((u, "source not in the tree: %s" % " ".join(missing)))
        else:
            units[u] = srcs
    return units, skipped


def components(units, joins=None):
    parent = {}

    def find(x):
        while parent.setdefault(x, x) != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    for u, srcs in units.items():
        find("u:" + u)
        for s in srcs:
            if joins is None or s in joins:
                parent[find("u:" + u)] = find("s:" + s)
    groups = collections.defaultdict(lambda: ([], set()))
    for u, srcs in units.items():
        g = groups[find("u:" + u)]
        g[0].append(u)
        g[1].update(srcs)
    out = {}
    for us, srcs in groups.values():
        name = min(us, key=lambda x: (len(x), x))
        out[name] = (sorted(us), sorted(srcs))
    return out


GLUE_MARKS = ("/* PAINTSPLASH glue",)


def verify_marks_text(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    marks = [(m.start(), int(m.group(1), 16), m.group(2).strip())
             for m in re.finditer(r"\bVERIFY\(\s*(0x[0-9A-Fa-f]+)\s*,\s*([^)]*)\)", text)]
    marks += [(m.start(), int(m.group(1), 16), m.group(2))
              for m in re.finditer(r'\bVERIFY_NAMED\(\s*(0x[0-9A-Fa-f]+)\s*,.*?,\s*"((?:[^"\\]|\\.)*)"\s*\)\s*;', text)]
    return [(a, n) for _, a, n in sorted(marks)]


FILE_SCOPE_VIEW = re.compile(r"^((?:const\s+)?[A-Za-z_][^\n=;]*?(?:&\s*(\w+)|\(&(\w+)\)(?:\[\d+\])+)\s*=\s*"
                             r"gabi::(?:object_at|local_static)<)", re.M)
EXT_STUB = re.compile(r"^(?!static\b|inline\b)(\S[^\n]*/\* other unit \(ext\) \*/)$", re.M)
EXTERN_NAME = re.compile(r"\bextern\s+[^;{]*?(\w+)\s*\)?\s*(?:\[[^\]]*\]\s*)*;")
STATIC_DECL = re.compile(r"^static\s+[^;(=\n]*?\b(\w+)\s*(?:\[[^\]\n]*\]\s*)*[;=({]", re.M)
LEAN_CALL = re.compile(r"\bgabi::call<(.+?)>\(0x([0-9A-Fa-f]{8})(\s*,\s*|\s*\))")


def lean_call(m):
    """gabi::call<R>(0xADDR, args) -> gabi::lcall<0xADDR, R>(args)"""
    return "gabi::lcall<0x%s, %s>(%s" % (m.group(2), m.group(1), "" if "," in m.group(3) else ")")


class Glue:

    def __init__(self, src, out, rpx, no_game=False):
        self.src, self.out, self.rpx, self.no_game = src, out, rpx, no_game
        self.image = os.path.join(out, "verify", "image.bin")
        self.include = os.path.join(out, "include")
        self.mods = None

    def load(self):
        if self.mods:
            return self.mods
        if self.no_game:
            return self.load_no_game()
        if not self.rpx or not os.path.isfile(self.rpx):
            sys.exit("gen.py: the decompilation's GameCube-style sources need your own copy of the game (model "
                     "data, string and table glue): no game code at %s (CMake: -DPAINTSPLASH_DECOMP_GAME=<game "
                     "folder with code/main.rpx>)" % (self.rpx or "(none given; --game)"))
        if not os.path.exists(self.image) or os.path.getmtime(self.image) < os.path.getmtime(self.rpx):
            os.makedirs(os.path.dirname(self.image), exist_ok=True)
            env = dict(os.environ, PYTHONPATH=os.pathsep.join(
                [os.path.join(ROOT, "tools")] + ([os.environ["PYTHONPATH"]] if os.environ.get("PYTHONPATH") else [])))
            boot = ("import os, runpy, sys; "
                    "sys.path[:0] = [p for p in os.environ['PYTHONPATH'].split(os.pathsep) if p]; "
                    "sys.argv = sys.argv[1:]; runpy.run_path(sys.argv[0], run_name='__main__')")
            r = subprocess.run([sys.executable, "-X", "utf8", "-c", boot, os.path.join(self.src, "tools", "verify", "mkimage.py"),
                                self.rpx, self.image + ".tmp"], env=env, capture_output=True, text=True)
            if r.returncode:
                sys.exit("gen.py: mkimage.py failed:\n%s%s" % (r.stdout, r.stderr))
            os.replace(self.image + ".tmp", self.image)
        sys.path.insert(0, os.path.join(self.src, "tools", "verify"))
        if os.path.join(ROOT, "tools") not in sys.path:
            sys.path.append(os.path.join(ROOT, "tools"))
        assets = None
        if os.path.isfile(os.path.join(self.src, "tools", "verify", "assets.py")):
            import assets
        import autoglue
        with open(self.image, "rb") as fh:
            d = fh.read()
        regs, i = [], 0
        while i < len(d):
            a, n = struct.unpack_from("<II", d, i)
            i += 8
            regs.append((a, d[i:i + n]))
            i += n
        if assets:
            assets.IMAGE, assets.OUT, assets._image = self.image, os.path.join(self.include, "assets"), regs
            assets.RPX = self.rpx
        autoglue._image = regs
        if hasattr(autoglue, "bss_ranges"):
            from rpx import Rpx, SHT_NOBITS
            autoglue._bss = [(s.addr, s.file_size) for s in Rpx(self.rpx).sections
                             if s.type == SHT_NOBITS and s.addr]
        self.mods = (assets, autoglue)
        return self.mods

    def load_no_game(self):
        sys.path.insert(0, os.path.join(self.src, "tools", "verify"))
        if os.path.join(ROOT, "tools") not in sys.path:
            sys.path.append(os.path.join(ROOT, "tools"))
        assets = None
        if os.path.isfile(os.path.join(self.src, "tools", "verify", "assets.py")):
            import assets
            assets.OUT = os.path.join(self.include, "assets")
            assets.img_read = lambda a, n: bytes(n)
            assets.stale = lambda path: True
        import autoglue
        same_text, source_spelling = autoglue.same_text, autoglue.source_spelling

        def standin(content):
            return isinstance(content, str) and content.startswith(NO_GAME_STR)
        autoglue._image, autoglue._bss = [], []
        autoglue.img_read = lambda a, n: bytes(n)
        autoglue.img_cstr = lambda a: "%s%08X" % (NO_GAME_STR, a)
        autoglue.same_text = lambda host, content: standin(content) or same_text(host, content)
        autoglue.source_spelling = lambda text, pos, content: (content if standin(content)
                                                               else source_spelling(text, pos, content))
        autoglue.assert_text_use = lambda *a, **k: False
        autoglue.check_table = lambda *a, **k: (0, 0)
        self.mods = (assets, autoglue)
        return self.mods

    def assets(self):
        assets, _ = self.load()
        if not assets:
            return 0
        try:
            man = assets.manifest()
            for h in man:
                assets.generate(h, man)
        except assets.AssetError as e:
            sys.exit("gen.py: assets: %s" % e)
        return len(man)

    def transform(self, rel):
        _, autoglue = self.load()
        with open(os.path.join(self.src, rel), encoding="utf-8", errors="replace") as fh:
            text = fh.read()
        try:
            res = autoglue.transform(text, rel)
        except autoglue.GlueError as e:
            sys.exit("gen.py: autoglue: %s" % e)
        headers = [text] + [t for _, t in autoglue.include_closure(text, rel)]
        externs = set()
        for t in headers:
            externs.update(EXTERN_NAME.findall(t))

        def weak_stub(m):
            name = re.match(r"[^(]*?((?:\w+::)*~?\w+)\s*\(", m.group(1))
            if name and "::" not in name.group(1):
                decl = re.compile(r"\bstatic\b[^;{}]*\b%s\s*\(" % re.escape(name.group(1)))
                if any(decl.search(t) for t in headers):
                    return m.group(1)
            return "__attribute__((weak)) " + m.group(1)
        res = EXT_STUB.sub(weak_stub, res)
        res = EXT_STUB.sub(lambda m: LEAN_CALL.sub(lean_call, m.group(0)), res)
        return res, set(STATIC_DECL.findall(text)), externs


def link_statics(text, statics):
    return FILE_SCOPE_VIEW.sub(lambda m: ("static " if (m.group(2) or m.group(3)) in statics else "") + m.group(1), text)


_worker_glue = None


def _glue_worker_init(src, out, rpx, no_game=False):
    global _worker_glue
    _worker_glue = Glue(src, out, rpx, no_game)


def _glue_worker(rel):
    return _worker_glue.transform(rel)


def runtime_hooks():
    out = set()
    d = os.path.join(ROOT, "tools", "recomp")
    for hp in sorted(glob.glob(os.path.join(d, "hooks*.txt"))):
        for line in open(hp):
            line = line.split("#")[0].strip()
            if line and not line.startswith("@"):
                out.add(int(line, 16))
    return out


def write_if_changed(path, text, errors=None):
    try:
        with open(path, encoding="utf-8", errors=errors) as fh:
            if fh.read() == text:
                return
    except (OSError, UnicodeDecodeError):
        pass
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n", errors=errors) as fh:
        fh.write(text)
    os.replace(tmp, path)


def c_string(s):
    return '"%s"' % s.replace("\\", "\\\\").replace('"', '\\"')


def cmake_path(p):
    return p.replace("\\", "/")


def decomp_revision(src):
    try:
        r = subprocess.run(["git", "-C", src, "rev-parse", "HEAD"], capture_output=True, text=True, timeout=30)
        return r.stdout.strip() if r.returncode == 0 else ""
    except (OSError, subprocess.SubprocessError):
        return ""


def hidden(name):
    return name.startswith(".") or name == "__pycache__"


def inputs_stamp(argv, src, out, game):
    import hashlib
    h = hashlib.sha256(b"gen-1\n")
    h.update(("%r\n%s\n%s\n%s\n%s\n" % (argv, src, out, os.environ.get("PYTHONPATH", ""), sys.version)).encode())
    h.update((decomp_revision(src) + "\n").encode())
    files = []
    for top in (os.path.join(src, "cs_src"), os.path.join(src, "tools", "verify")):
        lt = top
        for dp, ds, fs in os.walk(lt):
            ds[:] = sorted(d for d in ds if not hidden(d))
            below = os.path.relpath(dp, lt)
            files += [os.path.join(top, f) if below == "." else os.path.join(top, below, f)
                      for f in sorted(fs) if not hidden(f)]
    for d in (HERE, os.path.join(ROOT, "tools", "recomp")):
        files += [os.path.join(d, f) for f in sorted(os.listdir(d)) if os.path.isfile(os.path.join(d, f)) and not hidden(f)]
    files += [os.path.join(ROOT, "tools", "rpx.py")] + ([game] if game else [])
    for p in files:
        h.update(p.encode() + b"\0")
        try:
            with open(p, "rb") as fh:
                for chunk in iter(lambda: fh.read(1 << 20), b""):
                    h.update(chunk)
        except OSError:
            h.update(b"-")
        h.update(b"\n")
    return h.hexdigest()


HOOK_SHARD = re.compile(r"hooks_(\d+)\.cpp$")


def write_hooks(out, head, entries, shard):
    files = [os.path.join(out, "hooks.cpp")]
    if shard <= 0:
        write_if_changed(files[0], "\n".join(head + entries + ["}", ""]))
        n = 0
    else:
        write_if_changed(files[0], "\n".join(head + ["}", ""]))
        n = (len(entries) + shard - 1) // shard
        for k in range(n):
            files.append(os.path.join(out, "hooks_%d.cpp" % (k + 1)))
            write_if_changed(files[-1], "\n".join(["// generated by tools/decomp_build/gen.py", '#include "decomp/decomp.h"',
                                                   "", 'extern "C" {'] + entries[k * shard:(k + 1) * shard] + ["}", ""]))
    for f in os.listdir(out):
        m = HOOK_SHARD.match(f)
        if m and int(m.group(1)) > n:
            os.remove(os.path.join(out, f))
    return files


STAMPED = ("decomp_hooks.txt", "hooks.cpp", "units.cmake", "units.json", "functions.tsv", "excluded.txt", "skipped.txt")


def main():
    import io
    argv = sys.argv[1:]
    pos = [x for x in argv if not x.startswith("-")]
    stamp = None
    if len(pos) >= 2 and "-h" not in argv and "--help" not in argv:
        src, out = os.path.abspath(pos[0]), os.path.abspath(pos[1])
        game = argv[argv.index("--game") + 1] if "--game" in argv[:-1] else None
        stamp = os.path.join(out, "gen.inputs.sha256")
        said = os.path.join(out, "gen.stdout")
        key = inputs_stamp(argv, src, out, os.path.abspath(game) if game else None)
        try:
            same = open(stamp).read().strip() == key and all(os.path.isfile(os.path.join(out, f)) for f in STAMPED)
            if same:
                uj = json.load(open(os.path.join(out, "units.json")))
                expected = [u["glue"] for u in uj["units"]]
                expected += [s["path"] for u in uj["units"] for s in u["sources"]]
                expected.append(os.path.join(out, "frame_exact.txt"))
                cm = open(os.path.join(out, "units.cmake")).read()
                expected += re.findall(r'"([^"]*hooks_\d+\.cpp)"', cm)
                same = all(os.path.isfile(p) for p in expected)
        except (OSError, ValueError, KeyError, TypeError):
            same = False
        if same:
            with open(said, encoding="utf-8") as fh:
                sys.stdout.write(fh.read())
            return
        if os.path.exists(stamp):
            os.remove(stamp)

    class Tee(io.StringIO):
        def write(self, x):
            sys.__stdout__.write(x)
            return super().write(x)
    tee = Tee()
    old, sys.stdout = sys.stdout, tee
    try:
        _main()
    finally:
        sys.stdout = old
    if stamp:
        write_if_changed(said, tee.getvalue())
        write_if_changed(stamp, key + "\n")


def _main():
    ap = argparse.ArgumentParser(usage="gen.py DECOMP_DIR OUT_DIR [--game RPX | --no-game] [--jobs N] [--hook-shard N]")
    ap.add_argument("src")
    ap.add_argument("out")
    ap.add_argument("--game", help="main.rpx of your own copy of the game (USA)")
    ap.add_argument("--no-game", action="store_true",
                    help="compile checks only: no game; the glue reads stand-in strings "
                         "and zeros, the checks against the game are skipped; the result must not be built into a game")
    ap.add_argument("--jobs", type=int, default=min(8, os.cpu_count() or 1), help="parallel autoglue processes")
    ap.add_argument("--hook-shard", type=int, default=0, metavar="N",
                    help="hook_X entry points in files of N (hooks_1.cpp, ...; hooks.cpp keeps the tables); 0: all in "
                         "hooks.cpp")
    a = ap.parse_args()
    if a.no_game and a.game:
        sys.exit("gen.py: --no-game and --game exclude each other")
    src = os.path.abspath(a.src)
    out = os.path.abspath(a.out)
    for need in ("cs_src", "tools/verify/include/gabi.h", "tools/verify/units"):
        if not os.path.exists(os.path.join(src, need)):
            sys.exit("gen.py: %s has no %s (give a paintsplash-decomp checkout; CMake: -DPAINTSPLASH_DECOMP_DIR=<dir>)" % (src, need))
    os.makedirs(os.path.join(out, "glue"), exist_ok=True)

    units, skipped = read_units(src)
    write_if_changed(os.path.join(out, "skipped.txt"), "".join("%-40s %s\n" % x for x in skipped))
    hooks = runtime_hooks()
    gluer = Glue(src, out, os.path.abspath(a.game) if a.game else None, a.no_game)
    texts = {}
    glued = {}
    n_assets = 0
    to_glue = []
    for s in sorted({s for srcs in units.values() for s in srcs}):
        with open(os.path.join(src, s), encoding="utf-8", errors="replace") as fh:
            texts[s] = fh.read()
        if any(m in texts[s] for m in GLUE_MARKS):
            to_glue.append(s)
    if to_glue:
        n_assets = gluer.assets()
        with concurrent.futures.ProcessPoolExecutor(max_workers=max(1, a.jobs), initializer=_glue_worker_init,
                                                    initargs=(src, out, gluer.rpx, a.no_game)) as ex:
            for s, (text, statics, externs) in zip(to_glue, ex.map(_glue_worker, to_glue, chunksize=8)):
                texts[s] = text
                glued[s] = (statics, externs)
    marked = {s for s, t in texts.items() if verify_marks_text(t)}
    comps = components(units, marked)
    alias = {u: c for c, (us, _) in comps.items() for u in us}
    unit_externs = collections.defaultdict(set)
    for c, (_, srcs) in comps.items():
        for t in srcs:
            if t in glued:
                unit_externs[c] |= glued[t][1]
    in_units = collections.defaultdict(list)
    for c, (_, srcs) in comps.items():
        for t in srcs:
            in_units[t].append(c)
    for s, (statics, _) in glued.items():
        keep = statics - set().union(*(unit_externs[c] for c in in_units[s]))
        if keep:
            texts[s] = link_statics(texts[s], keep)
    rewritten = set(glued)
    compiled = {}
    for s in texts:
        if s in rewritten:
            compiled[s] = os.path.join(out, "glued", s)
            os.makedirs(os.path.dirname(compiled[s]), exist_ok=True)
            write_if_changed(compiled[s], texts[s])
        else:
            compiled[s] = os.path.join(src, s)
    n_glued = len(glued)

    owner = {}
    excluded = []
    for c in sorted(comps):
        for s in comps[c][1]:
            for addr, name in verify_marks_text(texts[s]):
                if addr in owner:
                    if owner[addr][0] != c:
                        excluded.append((addr, c, name, "also verified in %s (kept there)" % owner[addr][0]))
                    continue
                if addr in hooks:
                    excluded.append((addr, c, name, "already a runtime hook"))
                    owner[addr] = (c, name, False)
                else:
                    owner[addr] = (c, name, True)
    listed = sorted(x for x, v in owner.items() if v[2])
    units_used = sorted({owner[x][0] for x in listed})
    uidx = {u: i for i, u in enumerate(units_used)}
    rev = decomp_revision(src)

    lines = ["# generated by tools/decomp_build/gen.py: the decompiled functions of the decomp build",
             "# (addresses; recomp.py --decomp-hooks)%s" % (" from decomp %s" % rev if rev else "")]
    lines += ["%08X  # %s %s" % (x, owner[x][0], owner[x][1]) for x in listed]
    write_if_changed(os.path.join(out, "decomp_hooks.txt"), "\n".join(lines) + "\n")
    write_if_changed(os.path.join(out, "excluded.txt"), "".join(
        "%08X %-28s %-40s %s\n" % e for e in sorted(excluded)))
    write_if_changed(os.path.join(out, "functions.tsv"), "".join(
        "%08X\t%s\t%s\n" % (x, owner[x][0], owner[x][1]) for x in listed))

    h = ["// generated by tools/decomp_build/gen.py", '#include "decomp/decomp.h"', "", 'extern "C" {']
    h += ["void f_%08X_orig(Cpu*);" % x for x in listed]
    h += ["}", "", "namespace decomp {", "static const char* const kUnitsArr[] = {"]
    h += ["    %s," % c_string(u) for u in units_used] or ["    \"\","]
    h += ["};", "static const UnitAlias kAliasesArr[] = {"]
    al = sorted((u, c) for u, c in alias.items() if c in uidx)
    h += ["    {%s, %d}," % (c_string(u), uidx[c]) for u, c in al] or ["    {\"\", 0},"]
    h += ["};", "static Slot g_slotsArr[] = {"]
    for x in listed:
        orig = "f_%08X_orig" % x
        h += ["    {0x%08Xu, %d, %s, %s}," % (x, uidx[owner[x][0]], c_string(owner[x][1]), orig)]
    if not listed:
        h += ["    {0u, 0, \"\", nullptr},"]
    h += ["};"]
    fx = sorted(frame_exact(src) & set(listed))
    write_if_changed(os.path.join(out, "frame_exact.txt"), "".join("%08X  # %s %s\n" % (x, owner[x][0], owner[x][1]) for x in fx))
    h += ["static const uint32_t kFrameExactArr[] = {%s};" % ", ".join(["0x%08Xu" % x for x in fx] or ["0u"])]
    h += ["const char* const* kUnits = kUnitsArr;", "unsigned kNumUnits = %d;" % len(units_used),
          "const UnitAlias* kAliases = kAliasesArr;", "unsigned kNumAliases = %d;" % len(al),
          "Slot* g_slots = g_slotsArr;", "unsigned kNumSlots = %d;" % len(listed),
          "const uint32_t* kFrameExact = kFrameExactArr;", "unsigned kNumFrameExact = %d;" % len(fx),
          "}  // namespace decomp", "", 'extern "C" {']
    entries = ["void hook_%08X(Cpu* c) { decomp::call(c, %d); }" % (x, i) for i, x in enumerate(listed)]
    hook_sources = write_hooks(out, h, entries, a.hook_shard)

    glue = cmake_path(os.path.join(HERE, "glue.cpp"))
    cm = ["# generated by tools/decomp_build/gen.py", "set(PAINTSPLASH_DECOMP_UNIT_COUNT %d)" % len(units_used)]
    deps, quoted = set(), set()
    uj = []
    for i, u in enumerate(units_used):
        uj.append({"name": u, "glue": os.path.join(out, "glue", "%d.cpp" % i), "sources": [
            {"path": compiled[s], "quote": os.path.dirname(os.path.join(src, s))
             if compiled[s] != os.path.join(src, s) else None} for s in comps[u][1]]})
        gp = os.path.join(out, "glue", "%d.cpp" % i)
        write_if_changed(gp, "// generated by tools/decomp_build/gen.py\n#define DECOMP_UNIT %s\n%s#include \"%s\"\n"
                         % (c_string(u), "#define GABI_TLS_OWNER 1\n" if i == 0 else "", glue))
        srcs = [cmake_path(compiled[s]) for s in comps[u][1]]
        deps.update(cmake_path(os.path.join(src, s)) for s in comps[u][1])
        cm.append('set(PAINTSPLASH_DECOMP_UNIT_%d_NAME "%s")' % (i, u))
        cm.append("set(PAINTSPLASH_DECOMP_UNIT_%d_SOURCES\n  %s)" % (i, "\n  ".join('"%s"' % s for s in srcs)))
        for s in comps[u][1]:
            if compiled[s] != os.path.join(src, s) and s not in quoted:
                quoted.add(s)
                cm.append('set_property(SOURCE "%s" APPEND PROPERTY COMPILE_OPTIONS -iquote "%s")' % (
                    cmake_path(compiled[s]), cmake_path(os.path.dirname(os.path.join(src, s)))))
    deps.update(cmake_path(p) for p in spec_files(src))
    if os.path.isfile(os.path.join(src, "tools", "verify", "specfile.py")):
        deps.add(cmake_path(os.path.join(src, "tools", "verify", "specfile.py")))
    deps.update(cmake_path(p) for p in sorted(glob.glob(os.path.join(ROOT, "tools", "recomp", "hooks*.txt"))))
    deps.add(cmake_path(os.path.abspath(__file__)))
    if n_glued:
        deps.update(cmake_path(os.path.join(src, "tools", "verify", f)) for f in ("autoglue.py", "assets.py", "assets.txt")
                    if os.path.isfile(os.path.join(src, "tools", "verify", f)))
        if gluer.rpx:
            deps.add(cmake_path(gluer.rpx))
    cm.append("set(PAINTSPLASH_DECOMP_GEN_DEPENDS\n  %s)" % "\n  ".join('"%s"' % d for d in sorted(deps)))
    cm.append("set(PAINTSPLASH_DECOMP_HOOK_SOURCES\n  %s)" % "\n  ".join('"%s"' % cmake_path(p) for p in hook_sources))
    write_if_changed(os.path.join(out, "units.cmake"), "\n".join(cm) + "\n")
    write_if_changed(os.path.join(out, "units.json"), json.dumps(
        {"revision": rev, "functions": len(listed), "units": uj}, indent=1) + "\n")
    print("decomp: %d game units, %d functions decompiled, %d excluded (%s); %d of %d sources glued, %d model "
          "data headers" % (len(units_used), len(listed), len(excluded), os.path.join(out, "excluded.txt"),
                            n_glued, len(compiled), n_assets))
    if skipped:
        print("decomp: %d verify units skipped (not game code: %s)" % (len(skipped), os.path.join(out, "skipped.txt")))


if __name__ == "__main__":
    main()
