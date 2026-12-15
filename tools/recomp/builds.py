import bisect
import glob
import hashlib
import json
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
CANONICAL = "USA"


BUILD_ONLY = 0x80000000


class Build:
    def __init__(self, d):
        if "release_map" in d:
            d = dict(d, **_release_map(os.path.join(HERE, d["release_map"])))
        self.name = d["name"]
        self.title_id = d["title_id"]
        self.sha256 = d["rpx_sha256"]
        self.bounds = {kind: tuple(int(a, 16) for a in d[kind + "_bounds"])
                       for kind in ("code", "data") if kind + "_bounds" in d}
        if self.name != CANONICAL and len(self.bounds) != 2:
            raise ValueError("noncanonical maps need verified code/data bounds")
        for lo, hi in self.bounds.values():
            if not 0 <= lo < hi <= 0xFFFFFFFF:
                raise ValueError("invalid address bounds")
        self._code = _Shift(d.get("code_steps", []))
        self._data = _Shift(d.get("data_steps", []))
        differing = sorted((int(a, 16), int(s1), int(b, 16), int(s2))
                           for a, s1, b, s2 in d.get("differing_functions", []))
        self._differ_starts = [a for a, _, _, _ in differing]
        self._differ_ends = [a + s for a, s, _, _ in differing]
        here = sorted((b, b + s2) for _, _, b, s2 in differing)
        self._here_starts = [b for b, _ in here]
        self._here_ends = [e for _, e in here]

    @property
    def canonical(self):
        return self.name == CANONICAL

    def code(self, canon):
        self.require_address("code", canon)
        if self.body_differs(canon) and canon not in self._differ_starts:
            raise ValueError("%08X is inside changed code; no instruction mapping" % canon)
        return self._code.apply(canon)

    def data(self, canon):
        self.require_address("data", canon)
        return self._data.apply(canon)

    def require_address(self, kind, address):
        if self.canonical:
            return
        lo, hi = self.bounds[kind]
        if not lo <= address < hi:
            raise ValueError("%08X is outside verified %s bounds" % (address, kind))

    def canon_code(self, addr):
        return self._code.unapply(addr)

    def body_differs(self, canon):
        i = bisect.bisect_right(self._differ_starts, canon) - 1
        return i >= 0 and canon < self._differ_ends[i]

    def differs_inside(self, addr):
        i = bisect.bisect_left(self._here_starts, addr) - 1
        return i >= 0 and addr < self._here_ends[i]

    def __repr__(self):
        return "<Build %s title %s>" % (self.name, self.title_id)


class _Shift:
    def __init__(self, steps):
        pairs = [(int(a, 16) if isinstance(a, str) else a, int(d)) for a, d in steps]
        if pairs != sorted(pairs) or len({a for a, _ in pairs}) != len(pairs):
            raise ValueError("address steps must be sorted and unique")
        if any(not 0 <= a <= 0xFFFFFFFF or not -0x80000000 <= d <= 0x7FFFFFFF
               or not 0 <= a + d <= 0xFFFFFFFF for a, d in pairs):
            raise ValueError("invalid address step")
        self.starts = [a for a, _ in pairs]
        self.deltas = [d for _, d in pairs]
        self.i_starts = sorted(a + d for a, d in pairs)
        self.i_deltas = [d for _, d in sorted(((a + d, d) for a, d in pairs))]

    def apply(self, a):
        i = bisect.bisect_right(self.starts, a) - 1
        return (a + self.deltas[i]) & 0xFFFFFFFF if i >= 0 else a

    def unapply(self, a):
        i = bisect.bisect_right(self.i_starts, a) - 1
        return (a - self.i_deltas[i]) & 0xFFFFFFFF if i >= 0 else a


_FIELDS = {"code": 4, "data": 4, "func": 3, "entry": 3, "site": 3}


def _release_map(path):
    steps, ends = {"code": [], "data": []}, {}
    with open(path, encoding="utf-8") as source:
        for n, line in enumerate(source, 1):
            f = line.split("#")[0].split()
            if not f:
                continue
            where = "%s:%d" % (path, n)
            if _FIELDS.get(f[0]) != len(f):
                raise ValueError("%s: malformed line" % where)
            try:
                a, b = int(f[1], 16), int(f[2], 16)
                d = int(f[3], 16) if f[0] in steps else b - a
            except ValueError:
                raise ValueError("%s: malformed number" % where) from None
            if f[0] in ("entry", "site"):
                continue
            s = steps["data" if f[0] == "data" else "code"]
            if f[0] == "func":
                ok = s and (a == ends["code"] if not s[-1][2] else a > s[-1][0])
            else:
                ok = a < b and (not s or (a == ends[f[0]] if not s[-1][2] else a > s[-1][0]))
                ends[f[0]] = b
            if not ok:
                raise ValueError("%s: range out of order or gap not covered by a func" % where)
            s.append((a, d, f[0] == "func"))
    if not steps["code"] or not steps["data"]:
        raise ValueError("%s: needs code and data lines" % path)
    if steps["code"][-1][2]:
        raise ValueError("%s: func after the last code line" % path)
    code = steps["code"]
    differing = [("%08X" % a, code[i + 1][0] - a, "%08X" % (a + d), code[i + 1][0] + code[i + 1][1] - a - d)
                 for i, (a, d, func) in enumerate(code) if func]
    return {"code_bounds": ["%08X" % code[0][0], "%08X" % ends["code"]],
            "data_bounds": ["%08X" % steps["data"][0][0], "%08X" % ends["data"]],
            "code_steps": [(a, d) for a, d, _ in code],
            "data_steps": [(a, d) for a, d, _ in steps["data"]],
            "differing_functions": differing}


def all_builds():
    builds = [canonical_build()]
    for path in sorted(glob.glob(os.path.join(glob.escape(HERE), "builds", "*.json"))):
        with open(path, encoding="utf-8") as source:
            builds.append(Build(json.load(source)))
    return builds


_CANONICAL = {
    "name": CANONICAL,
    "title_id": "000500001F600A00",
    "rpx_sha256": "0b6993a5b83e9e0a844c0fea549503ebf728399f64406cae17fd4cff27e219dc",
}


def canonical_build():
    return Build(_CANONICAL)


def by_name(name):
    for b in all_builds():
        if b.name.lower() == name.lower():
            return b
    return None


def by_sha256(digest):
    for b in all_builds():
        if b.sha256 == digest:
            return b
    return None


def file_sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def identify(rpx_path):
    return by_sha256(file_sha256(rpx_path))


_BUILDS_RE = re.compile(r"^#\s*builds:\s*(.+)$", re.I)


def read_hooks(paths, build):
    entries, skipped = [], []
    for path in paths:
        if not os.path.exists(path):
            continue
        with open(path, encoding="utf-8") as source:
            lines = source.readlines()
        for lineno, line in enumerate(lines, 1):
            m = _BUILDS_RE.match(line.strip())
            if m:
                only = [s.strip().lower() for s in re.split(r"[,\s]+", m.group(1)) if s.strip()]
                if build.name.lower() not in only:
                    skipped.append((os.path.basename(path), m.group(1).strip()))
                    break
                continue
            text = line.split("#")[0].strip()
            if not text:
                continue
            where = "%s:%d" % (os.path.basename(path), lineno)
            site = text.startswith("@")
            canon = int(text[1:] if site else text, 16)
            entries.append((site, canon, build.code(canon), where))
    return entries, skipped


def hook_files(directory=None):
    d = directory or HERE
    return [os.path.join(d, "hooks.txt")] + sorted(glob.glob(os.path.join(glob.escape(d), "hooks_*.txt")))
