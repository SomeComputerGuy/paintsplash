"""Index of the recompiled functions (build/gen) plus the argument registers each function
reads (live-in analysis over the generated C)."""
import os
import pickle
import re

FUNC_RE = re.compile(r"^void (f_[0-9A-F]{8}(?:_orig)?)\(Cpu\* __restrict c\) \{$")
CALL_RE = re.compile(r"\bf_([0-9A-F]{8})(_orig)?\(c\)")
INT_ARGS = tuple(range(3, 11))
FLT_ARGS = tuple(range(1, 9))


_LOCAL_DECL = re.compile(r"^[ \t]+(?:uint32_t|uint64_t|double) [rf]\d+(?:_[01])? = c->(?:r|f)\[\d+\][^\n]*;[ \t]*\n", re.M)
_LOCAL_R = re.compile(r"\br(\d+)\b")
_LOCAL_F = re.compile(r"\bf(\d+)_([01])\b")
_SELF_R = re.compile(r"c->r\[(\d+)\] = c->r\[\1\];[ \t]*")
_PSQ_LOAD_L = re.compile(r"psq_load_l\(c, &c->f\[(\d+)\]\.ps0, &c->f\[\1\]\.ps1, ")
_PSQ_STORE_L = re.compile(r"psq_store_l\(c, c->f\[(\d+)\]\.ps0, c->f\[\1\]\.ps1, ")
_ONE_STMT = re.compile(r"\{ ([^{};]*;) \}")
_SELF_F = re.compile(r"c->f\[(\d+)\]\.ps([01]) = c->f\[\1\]\.ps\2;[ \t]*")


def unlocalize(t):
    """a function's text in the plain register form (see above); unchanged when it keeps no register in a local"""
    if not _LOCAL_DECL.search(t):
        return t
    t = _LOCAL_DECL.sub("", t)
    t = _LOCAL_R.sub(r"c->r[\1]", t)
    t = _LOCAL_F.sub(r"c->f[\1].ps\2", t)
    t = _SELF_R.sub("", t)
    t = _SELF_F.sub("", t)
    t = _PSQ_LOAD_L.sub(r"psq_load(c, \1, ", t)
    t = _PSQ_STORE_L.sub(r"psq_store(c, \1, ", t)
    return _ONE_STMT.sub(r"\1", t)


class GenIndex:
    """address -> generated C text of that function (the game's code: f_X, or f_X_orig if hooked)"""

    def __init__(self, gen_dir, cache=None):
        self.gen_dir = gen_dir
        cache = cache or os.path.join(gen_dir, "..", "verify", "genindex.pkl")
        stamp = max(os.path.getmtime(os.path.join(gen_dir, f)) for f in os.listdir(gen_dir) if f.startswith("code_"))
        if os.path.exists(cache) and os.path.getmtime(cache) > stamp:
            self.loc = pickle.load(open(cache, "rb"))
        else:
            self.loc = {}
            for fn in sorted(os.listdir(gen_dir)):
                if not re.match(r"code_\d+\.c$", fn):
                    continue
                path = os.path.join(gen_dir, fn)
                with open(path) as f:
                    off = 0
                    start = None
                    name = None
                    for line in f:
                        m = FUNC_RE.match(line.rstrip("\n"))
                        if m:
                            start, name = off, m.group(1)
                        elif line == "}\n" and start is not None:
                            addr = int(name[2:10], 16)
                            orig = name.endswith("_orig")
                            if orig or addr not in self.loc:
                                self.loc[addr] = (fn, start, off + len(line), orig)
                            start = None
                        off += len(line)
            os.makedirs(os.path.dirname(cache), exist_ok=True)
            pickle.dump(self.loc, open(cache, "wb"))
        self.addrs = sorted(self.loc)
        self._text = {}

    def text(self, addr, keep=True):
        """the function's generated C text; keep=False reads it without adding it to the cache (2026-11-02:
        Dataflow reads the text of every function it reaches only to build its Cfg, which once kept ~177 MB of text
        alive for the whole run)"""
        t = self._text.get(addr)
        if t is None:
            fn, a, b, _ = self.loc[addr]
            with open(os.path.join(self.gen_dir, fn)) as f:
                f.seek(a)
                t = unlocalize(f.read(b - a))
            if keep:
                self._text[addr] = t
        return t

    def size(self, addr):
        import bisect
        i = bisect.bisect_right(self.addrs, addr)
        return (self.addrs[i] - addr) if i < len(self.addrs) else 0


STMT_SPLIT = re.compile(r"/\* ([0-9A-F]{8}): [0-9A-F]{8} \*/$")
REG_RE = re.compile(r"c->(r|f)\[(\d+)\](\.ps[01])?(\s*=(?!=))?")
ARGS = {("r", i) for i in INT_ARGS} | {("f", i) for i in FLT_ARGS}
VOLATILE = {("r", i) for i in [0] + list(range(3, 13))} | {("f", i) for i in range(0, 14)}


_INTERN = {}


def _intern(x):
    return _INTERN.setdefault(x, x)


class Cfg:
    """Instructions of one generated function: own register uses/defs, calls, successors,
    reachability from the entry. use/defs entries are (shared) frozensets, succ/calls entries (shared) tuples."""

    def __init__(self, text):
        insns, labels = [], {}
        for ln in text.split("\n"):
            m = STMT_SPLIT.search(ln)
            if m:
                insns.append((int(m.group(1), 16), ln[:m.start()].strip()))
            elif ln.startswith("L_"):
                labels[int(ln[2:10], 16)] = len(insns)
            elif "MUSTTAIL return " in ln:
                insns.append((insns[-1][0] + 4 if insns else 0, ln.strip()))
        self.insns = insns
        n = len(insns)
        self.use, self.defs, self.succ, self.calls, self.indirect = [], [], [], [], []
        for k, (a, s) in enumerate(insns):
            u, d = set(), set()
            for piece in s.split(";"):
                pd = set()
                for m in REG_RE.finditer(piece):
                    reg = (m.group(1), int(m.group(2)))
                    if m.group(4):
                        pd.add(reg)
                    elif reg not in d and m.group(3) != ".ps1":
                        u.add(reg)
                for m in re.finditer(r"psq_store\(c, (\d+),", piece):
                    if ("f", int(m.group(1))) not in d:
                        u.add(("f", int(m.group(1))))
                for m in re.finditer(r"psq_load\(c, (\d+),", piece):
                    pd.add(("f", int(m.group(1))))
                d |= pd
            self.calls.append([int(cm.group(1), 16) for cm in CALL_RE.finditer(s)])
            self.indirect.append("ppc_dispatch(c)" in s or bool(re.search(r"\bimp_\w+\(c\)", s)))
            nx = []
            for gm in re.finditer(r"goto L_([0-9A-F]{8})", s):
                t = int(gm.group(1), 16)
                if t in labels:
                    nx.append(labels[t])
            term = s.startswith(("return;", "MUSTTAIL return", "goto ", "switch", "PPC_LOOP_HEAD(); ")) or (s.startswith("c->pc =") and "MUSTTAIL" in s)
            if not term and k + 1 < n:
                nx.append(k + 1)
            self.use.append(u)
            self.defs.append(d)
            self.succ.append(nx)
        spill = re.compile(r"^(?:\{ uint32_t ea = c->r\[1\] \+ 0x[0-9A-F]+u; stf64\(ea, c->f\[(\d)\]\.ps0\); \}|st32\(c->r\[1\] \+ 0x[0-9A-F]+u, c->r\[(\d+)\]\);)$")
        spilled = {}
        for k, (a, s) in enumerate(insns[:40]):
            m = spill.match(s)
            if m:
                reg = ("f", int(m.group(1))) if m.group(1) else ("r", int(m.group(2)))
                if reg in ARGS:
                    spilled[k] = reg
        self.varargs = len({r for r in spilled.values() if r[0] == "r"}) >= 6
        if self.varargs:
            for k, reg in spilled.items():
                self.use[k].discard(reg)
        self.use = [_intern(frozenset(u)) for u in self.use]
        self.defs = [_intern(frozenset(d)) for d in self.defs]
        self.succ = [_intern(tuple(x)) for x in self.succ]
        self.calls = [_intern(tuple(x)) for x in self.calls]
        self.reach = set()
        st = [0] if n else []
        while st:
            k = st.pop()
            if k in self.reach:
                continue
            self.reach.add(k)
            st.extend(self.succ[k])


class Dataflow:
    """Interprocedural register facts, memoised per function.

    livein(f): argument registers (r3-r10, f1-f8) f may read before writing them. A direct call
    reads the callee's live-in set; indirect calls and imports are assumed to read all argument
    registers.
    maydef(f): volatile registers (r0, r3-r12, f0-f13) f may write, transitively. GHS allocates
    registers across calls (interprocedural): a caller may keep a value in a volatile register
    across a call to a callee known not to touch it, so a mocked callee must only write
    registers the real callee may write.

    Both are least fixed points over the call graph: a call cycle contributes through its
    back edge (a depth-first recursion order cannot see that), so the functions reachable
    from one query are collected and swept in call post-order until nothing changes."""

    def __init__(self, gen, unknown_reads_args=True, cfgs=None):
        """cfgs: a Cfg cache to share with another Dataflow on the same GenIndex (a Cfg does not depend on
        unknown_reads_args; mkunit's two Dataflows used to build every Cfg twice)"""
        import sys
        sys.setrecursionlimit(100000)
        self.gen = gen
        self.unknown_reads_args = unknown_reads_args
        self.cfgs = {} if cfgs is None else cfgs
        self.li, self.md = {}, {}

    def cfg(self, addr):
        if addr not in self.cfgs:
            self.cfgs[addr] = Cfg(self.gen.text(addr, keep=False))
        return self.cfgs[addr]

    def _targets(self, addr):
        g = self.cfg(addr)
        ts = []
        for k in g.reach:
            for t in g.calls[k]:
                if t not in ts:
                    ts.append(t)
        return ts

    def maydef(self, addr):
        if addr in self.md:
            return self.md[addr]
        if addr not in self.gen.loc:
            return set(VOLATILE)
        self._solve(addr)
        return self.md[addr]

    def livein(self, addr):
        if addr in self.li:
            return self.li[addr]
        if addr not in self.gen.loc:
            return set()
        self._solve(addr)
        return self.li[addr]

    def _solve(self, root):
        todo, seen = [root], set()
        while todo:
            a = todo.pop()
            if a in seen:
                continue
            seen.add(a)
            for t in self._targets(a):
                if t in self.gen.loc and t not in self.md:
                    todo.append(t)
        targets = {a: self._targets(a) for a in seen}
        order, visited = [], set()
        for start in sorted(seen, reverse=True):
            if start in visited:
                continue
            visited.add(start)
            stack = [(start, iter(targets[start]))]
            while stack:
                a, it = stack[-1]
                t = next(it, None)
                if t is None:
                    order.append(a)
                    stack.pop()
                elif t in seen and t not in visited:
                    visited.add(t)
                    stack.append((t, iter(targets[t])))
        local = {}
        for a in seen:
            g = self.cfg(a)
            r = set()
            for k in g.reach:
                r |= g.defs[k]
                if g.indirect[k]:
                    r |= VOLATILE
            local[a] = r & VOLATILE
        md = {a: set(local[a]) for a in seen}
        while True:
            changed = False
            for a in order:
                r = set(local[a])
                for t in targets[a]:
                    r |= md[t] if t in md else self.md.get(t, VOLATILE)
                if r != md[a]:
                    md[a] = r
                    changed = True
            if not changed:
                break
        self.md.update(md)
        li = {a: set() for a in seen}
        while True:
            changed = False
            for a in order:
                new = self._entry_live(a, li)
                if new != li[a]:
                    li[a] = new
                    changed = True
            if not changed:
                break
        self.li.update(li)

    def _entry_live(self, addr, li):
        g = self.cfg(addr)
        n = len(g.insns)
        use, defs = [], []
        for k in range(n):
            u, d = set(g.use[k]), set(g.defs[k])
            if k in g.reach:
                for t in g.calls[k]:
                    cl = self.li[t] if t in self.li else li.get(t, set())
                    u |= cl - d
                    d |= self.md.get(t, VOLATILE)
                if g.indirect[k]:
                    if self.unknown_reads_args:
                        u |= ARGS - d
                    d |= VOLATILE
            use.append(u)
            defs.append(d)
        live = [set() for _ in range(n)]
        changed = True
        while changed:
            changed = False
            for k in range(n - 1, -1, -1):
                out = set()
                for j in g.succ[k]:
                    out |= live[j]
                new = use[k] | (out - defs[k])
                if new != live[k]:
                    live[k] = new
                    changed = True
        return (live[0] & ARGS) if n else set()
