#!/usr/bin/env python3
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Adapted from upstream mkbuildmap.py and analyze.py (MPL-2.0).
import argparse, array, bisect, collections, difflib, hashlib, os, struct, sys, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "recomp"))
from rpx import R_PPC_ADDR32, R_PPC_REL24
from analyze import Program, sext
DATA_LO, DATA_HI = 0x10000000, 0x20000000

def branch_target(a, w):
    if w >> 26 == 18:
        return (sext(w & 0x03FFFFFC, 26) + (0 if w & 2 else a)) & 0xFFFFFFFF
    return (sext(w & 0xFFFC, 16) + (0 if w & 2 else a)) & 0xFFFFFFFF

def file_sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f: h.update(f.read())
    return h.hexdigest()

def data_mapper(steps):
    starts = [s for s, _ in steps]
    deltas = [d for _, d in steps]
    def f(addr):
        return (addr + deltas[i]) & 0xFFFFFFFF if (i := bisect.bisect_right(starts, addr) - 1) >= 0 else addr
    return f

def reloc_offs(base, other, sb, so, i, j):
    lo, hi, lo2 = base.entries[i], base.ends[i], other.entries[j]
    return {a - lo for a in sb[bisect.bisect_left(sb, lo):bisect.bisect_left(sb, hi)]} | {a - lo2 for a in so[bisect.bisect_left(so, lo2):bisect.bisect_left(so, lo2 + hi - lo)]}

class Binary:
    def __init__(self, path):
        self.sha256 = file_sha256(path)
        p = Program(path)
        p.discover()
        self.text_lo, self.text_hi = p.text_lo, p.text_hi; self.words = p.words; self.entries = p.entries
        self.ends = self.entries[1:] + [self.text_hi]; self.entry_index = {a: i for i, a in enumerate(self.entries)}
        if any((a - self.text_lo) % 4 for a in self.entries): raise ValueError("unaligned entry")
        self.import_calls, self.undef_calls = set(p.import_calls), set(p.undef_calls); self.reloc_sites, self.code_pointers = set(), {}; self.reloc_target = collections.defaultdict(list)
        for sec, addr, typ, sym, add in p.rpx.relocs:
            tgt = (sym.value + add) & 0xFFFFFFFF
            if sec.name == ".text":
                self.reloc_sites.add(addr & ~3)
                if not sym.import_lib and typ != R_PPC_REL24:
                    self.reloc_target[addr & ~3].append((typ, tgt))
            elif typ == R_PPC_ADDR32 and not sym.import_lib and p.in_text(tgt):
                self.code_pointers[addr] = tgt
        norm = array.array("I")
        for i, w in enumerate(self.words):
            op = w >> 26
            norm.append(w & 0xFC000003 if op == 18 else w & 0xFFFF0003 if op == 16 else w & 0xFFFF0000 if (self.text_lo + 4 * i) in self.reloc_sites else w)
        self.bodies, self.hashes = [], []
        for i in range(len(self.entries)):
            body = norm[(self.entries[i] - self.text_lo) >> 2:(self.ends[i] - self.text_lo) >> 2]
            self.bodies.append(body); self.hashes.append(self._digest(body))
        self.branches = []
        for i in range(len(self.entries)):
            sites = []
            for a in range(self.entries[i], self.ends[i], 4):
                w = self.word_at(a); op = w >> 26
                if op not in (16, 18) or a in self.import_calls or a in self.undef_calls: continue
                t = branch_target(a, w)
                if self.in_text(t): sites.append((a - self.entries[i], t, op, w & 1))
            self.branches.append(sites)
        del p
    def _digest(self, body):
        b = array.array("I", body)
        if sys.byteorder == "little": b.byteswap()
        return hashlib.blake2b(b.tobytes(), digest_size=16).digest()
    def word_at(self, addr):
        i = (addr - self.text_lo) >> 2
        if addr < self.text_lo or addr >= self.text_hi or (addr - self.text_lo) % 4 or not 0 <= i < len(self.words): return None
        return self.words[i]
    def in_text(self, a): return self.text_lo <= a < self.text_hi

def out_sig(binary, i, mp, skip):
    s = set()
    for off, t, op, lk in binary.branches[i]:
        k = binary.entry_index.get(t)
        if k is not None and k in mp and mp[k] not in skip: s.add((off, op, lk, mp[k]))
    return frozenset(s)

def call_check(base, other, pairs, i, j):
    agree = disagree = incomparable = 0
    for off, t, op, _lk in base.branches[i]:
        ti = base.entry_index.get(t)
        b = other.entries[j] + off
        if ti is None or ti not in pairs:
            incomparable += 1; continue
        w2 = other.word_at(b)
        if w2 is None or (w2 >> 26) != op or (w2 & 1) != _lk or b in other.import_calls or b in other.undef_calls:
            incomparable += 1; continue
        t2 = branch_target(b, w2)
        if not other.in_text(t2):
            incomparable += 1; continue
        if other.entries[pairs[ti]] == t2: agree += 1
        else: disagree += 1
    return agree, disagree, incomparable

def align(base, other, min_ratio):
    pairs, kind, taken, pending = {}, {}, set(), []
    cb, co = collections.Counter(base.hashes), collections.Counter(other.hashes)
    sm = difflib.SequenceMatcher(None, base.hashes, other.hashes, autojunk=False)
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag == "equal":
            for k in range(i2 - i1):
                pairs[i1 + k], kind[i1 + k] = j1 + k, "exact"; taken.add(j1 + k)
            continue
        ci, oj = list(range(i1, i2)), list(range(j1, j2))
        eq = {i: [j for j in oj if base.bodies[i] == other.bodies[j]] for i in ci}
        for i in ci:
            if len(eq[i]) == 1 and sum(1 for i2_ in ci if eq[i][0] in eq[i2_]) == 1:
                pairs[i], kind[i] = eq[i][0], "exact"; taken.add(eq[i][0])
        ci = [i for i in ci if i not in pairs and not cb[base.hashes[i]] == co[base.hashes[i]] == 1]
        oj = [j for j in oj if j not in taken and not cb[other.hashes[j]] == co[other.hashes[j]] == 1]
        k = 0
        for i in ci:
            for kk in range(k, len(oj)):
                j = oj[kk]
                if (m := difflib.SequenceMatcher(None, base.bodies[i], other.bodies[j], autojunk=False)).quick_ratio() < min_ratio: continue
                if m.ratio() >= min_ratio:
                    pairs[i], kind[i] = j, "changed"; taken.add(j); k = kk + 1
                    break
        ci = [i for i in ci if i not in pairs]; oj = [j for j in oj if j not in taken]
        if ci and len(ci) == len(oj):
            pending += [(i, j, i1, i2) for i, j in zip(ci, oj)]
    return pairs, kind, pending

def pair_moved(base, other, pairs, kind):
    left_b = [i for i in range(len(base.entries)) if i not in pairs]
    left_o = [j for j in range(len(other.entries)) if j not in set(pairs.values())]
    by_hash_o = collections.defaultdict(list)
    for j in left_o: by_hash_o[other.hashes[j]].append(j)
    count_b = collections.Counter(base.hashes[i] for i in left_b)
    for i in list(left_b):
        cand = by_hash_o.get(base.hashes[i], [])
        if len(cand) == 1 and count_b[base.hashes[i]] == 1 and base.bodies[i] == other.bodies[cand[0]]:
            pairs[i], kind[i] = cand[0], "moved"; by_hash_o[other.hashes[cand[0]]].remove(cand[0])
    votes, rvotes = collections.defaultdict(collections.Counter), collections.defaultdict(collections.Counter)
    taken = set(pairs.values())
    for ci, cj in pairs.items():
        if base.bodies[ci] != other.bodies[cj]: continue
        obranches = {off: t for off, t, _op, lk in other.branches[cj] if lk}
        for off, t, _op, lk in base.branches[ci]:
            ti = base.entry_index.get(t); tj = other.entry_index.get(obranches.get(off, -1), -1)
            if ti is None or tj < 0: continue
            if ti not in pairs and tj not in taken: votes[ti][tj] += 1
            elif ti in pairs and base.bodies[ti] != other.bodies[pairs[ti]]: rvotes[ti][tj] += 1
    taken_v = collections.Counter(j for v in votes.values() for j in v)
    for i, v in votes.items():
        if len(v) == 1 and taken_v[next(iter(v))] == 1: pairs[i], kind[i] = next(iter(v)), "called"
    rtaken = collections.Counter(j for v in rvotes.values() for j in v)
    while True:
        rev = {j: i for i, j in pairs.items()}; moved = False
        for i, v in rvotes.items():
            if len(v) != 1 or i not in pairs or base.bodies[i] == other.bodies[pairs[i]] or (c := next(iter(v))) == pairs[i] or rtaken[c] != 1: continue
            i2 = rev.get(c); moved = True
            if i2 is None: pairs[i], kind[i] = c, "called"
            elif base.bodies[i2] != other.bodies[c] and len(rvotes.get(i2, ())) == 1 and next(iter(rvotes[i2])) == pairs[i]:
                pairs[i], pairs[i2], kind[i], kind[i2] = c, pairs[i], "called", "called"
            else: moved = False; continue
            break
        if not moved: break
    while True:
        inv = {j: i for i, j in pairs.items()}; mp_b = {i: i for i in pairs}
        lb, lo = collections.defaultdict(list), collections.defaultdict(list)
        for i in range(len(base.entries)):
            if i not in pairs: lb[base.hashes[i]].append(i)
        for j in range(len(other.entries)):
            if j not in inv: lo[other.hashes[j]].append(j)
        done = False
        for h, ilist in lb.items():
            js = lo.get(h, [])
            if not js: continue
            bs = {}
            for i in ilist: bs.setdefault(out_sig(base, i, mp_b, ()), []).append(i)
            os_ = {}
            for j in js: os_.setdefault(out_sig(other, j, inv, ()), []).append(j)
            for s, ii in bs.items():
                if s and len(ii) == 1 and len(os_.get(s, ())) == 1 and base.bodies[ii[0]] == other.bodies[os_[s][0]]:
                    pairs[ii[0]], kind[ii[0]] = os_[s][0], "moved"; done = True
        if not done: break

def pair_positional(pairs, kind, pending):
    taken = set(pairs.values())
    for i, j, i1, i2 in pending:
        if i in pairs or j in taken: continue
        if any((a < i) != (b < j) or (a > i) != (b > j) for a, b in ((a, pairs[a]) for a in range(i1, i2) if a in pairs)): continue
        pairs[i], kind[i] = j, "positional"; taken.add(j)

def data_corroboration(base, other, pairs):
    seen = collections.defaultdict(set)
    skipped = 0
    identical = [(i, j) for i, j in pairs.items() if base.bodies[i] == other.bodies[j]]
    sb, so = sorted(base.reloc_target), sorted(other.reloc_target)
    for i, j in identical:
        for off in reloc_offs(base, other, sb, so, i, j):
            la = base.reloc_target.get(base.entries[i] + off)
            lb = other.reloc_target.get(other.entries[j] + off)
            if la and lb and len(la) == len(lb) and all(t1 == t2 for (t1, _d1), (t2, _d2) in zip(la, lb)):
                for (t1, d1), (_t2, d2) in zip(la, lb):
                    if DATA_LO <= d1 < DATA_HI:
                        seen[d1].add(d2)
            elif la or lb:
                skipped += 1
    ambiguous = {d for d, s in seen.items() if len(s) > 1}
    amb_funcs = set()
    for i, j in identical:
        for off in reloc_offs(base, other, sb, so, i, j):
            for _t, d in base.reloc_target.get(base.entries[i] + off, ()):
                if d in ambiguous: amb_funcs.add(i)
    steps, prev = [], None
    for d, s in sorted(seen.items()):
        if len(s) != 1: continue
        delta = next(iter(s)) - d
        if delta != prev: steps.append((d, delta)); prev = delta
    stats = {"data_targets": len(seen), "data_ambiguous": len(ambiguous), "skipped_sites": skipped}
    f = data_mapper(steps)
    return (lambda a: None if a in ambiguous else f(a)), stats, amb_funcs

def pointer_confirmed(base, other, pairs, data_map):
    confirmed = set()
    for slot, t in base.code_pointers.items():
        t2 = other.code_pointers.get(data_map(slot))
        ti = base.entry_index.get(t)
        if t2 is not None and ti is not None and ti in pairs and other.entries[pairs[ti]] == t2:
            confirmed.add(ti)
    return confirmed

def pair_through_pointers(base, other, pairs, kind, data_map):
    free = {other.entries[j]: j for j in range(len(other.entries)) if j not in set(pairs.values())}
    votes = collections.defaultdict(collections.Counter)
    for slot, t in base.code_pointers.items():
        t2 = other.code_pointers.get(data_map(slot)); ti, tj = base.entry_index.get(t), free.get(t2)
        if ti is not None and ti not in pairs and tj is not None: votes[ti][tj] += 1
    taken_v = collections.Counter(j for v in votes.values() for j in v)
    found = [i for i, v in votes.items() if len(v) == 1 and taken_v[next(iter(v))] == 1]
    for i in found: pairs[i], kind[i] = next(iter(votes[i])), "pointer"
    return bool(found)

def grade(base, other, pairs, kind, min_ratio, amb_funcs, confirmed, data_map=None):
    if data_map is None:
        data_map = data_corroboration(base, other, pairs)[0] if hasattr(base, "reloc_target") and hasattr(other, "reloc_target") else (lambda a: None)
    counts_b, counts_o = collections.Counter(base.hashes), collections.Counter(other.hashes)
    sb, so = sorted(base.reloc_target), sorted(other.reloc_target)
    groups = collections.defaultdict(list)
    for i, j in pairs.items():
        if base.bodies[i] == other.bodies[j]: groups[base.hashes[i]].append(i)
    while True:
        callers = collections.defaultdict(list)
        for a in pairs:
            for _off, t, _op, _lk in base.branches[a]: callers[base.entry_index.get(t)].append(a)
        changed = False
        for mem in sorted(groups.values(), key=lambda m: (not any(a not in m for mm in m for a in callers.get(mm, ())), m)):
            if len(mem) < 2: continue
            js = [pairs[i] for i in mem]
            scored = sorted(set(mem) | {a for m in mem for a in callers.get(m, ())})
            cur = [call_check(base, other, pairs, i, pairs[i]) for i in scored]
            if not any(c[1] for c in cur) and not any(i in amb_funcs for i in mem): continue
            memset = set(mem); inv = {j: i for i, j in pairs.items()}; mp_b = {i: i for i in pairs}
            bs = [out_sig(base, i, mp_b, memset) for i in mem]; os_ = [out_sig(other, j, inv, memset) for j in js]
            cb = collections.Counter(bs); co = collections.Counter(os_); omap = {s: j for j, s in zip(js, os_) if co[s] == 1}
            assigned = {i: omap[s] for i, s in zip(mem, bs) if s and cb[s] == 1 and s in omap}
            rest_js = [j for j in js if j not in assigned.values()]
            mpos = {a: n for n, a in enumerate(mem)}; jpos = {j: n for n, j in enumerate(js)}; Wc = [[0] * len(js) for _ in mem]
            for a in scored:
                if a in memset: continue
                b = pairs[a]
                for off, t, op, lk in base.branches[a]:
                    ti = base.entry_index.get(t)
                    if ti not in mpos: continue
                    bb = other.entries[b] + off; w2 = other.word_at(bb)
                    if w2 is None or (w2 >> 26) != op or (w2 & 1) != lk or bb in other.import_calls or bb in other.undef_calls: continue
                    t2 = branch_target(bb, w2)
                    if not other.in_text(t2): continue
                    w = other.entry_index.get(t2, -1); row = Wc[mpos[ti]]
                    for jp, c in enumerate(js): row[jp] += 1 if c == w else -1
            def score(assign):
                old = [pairs[a] for a in mem]
                for a, b in zip(mem, assign): pairs[a] = b
                calls_m = sum((r := call_check(base, other, pairs, a, pairs[a]))[0] - r[1] for a in mem)
                for a, b in zip(mem, old): pairs[a] = b
                calls_c = sum(Wc[n][jpos[assign[n]]] for n in range(len(mem)))
                data = 0; loc = {}; pd = []
                for a, b in zip(mem, assign):
                    for off in reloc_offs(base, other, sb, so, a, b):
                        la = base.reloc_target.get(base.entries[a] + off); lb = other.reloc_target.get(other.entries[b] + off)
                        if la and lb and len(la) == len(lb) and all(t1 == t2 for (t1, _d1), (t2, _d2) in zip(la, lb)):
                            for (_t1, d1), (_t2, d2) in zip(la, lb):
                                if data_map(d1) == d2: data += 1
                                pd.append((d1, d2)); loc.setdefault(d1, set()).add(d2)
                data += sum(1 for d1, d2 in pd if loc[d1] == {d2})
                return (calls_m, calls_c, data)
            it = iter(rest_js); cand = [assigned[i] if i in assigned else next(it) for i in mem]; best = score(cand)
            rest_pos = [n for n, i in enumerate(mem) if i not in assigned]
            rest_vals = [cand[p] for p in rest_pos]
            for s in range(1, len(rest_pos)):
                trial = list(cand)
                for p, v in zip(rest_pos, rest_vals[s:] + rest_vals[:s]): trial[p] = v
                if (sc := score(trial)) > best: cand, best = trial, sc
            improved = True
            while improved:
                improved = False
                for x in range(len(rest_pos)):
                    for y in range(x + 1, len(rest_pos)):
                        trial = list(cand); a, b = rest_pos[x], rest_pos[y]
                        trial[a], trial[b] = trial[b], trial[a]
                        s = score(trial)
                        if s > best: cand, best, improved = trial, s, True
            if score(cand) > score(js):
                for a, b in zip(mem, cand):
                    if b != pairs[a]: kind[a] = "moved"; changed = True
                    pairs[a] = b
        if changed: amb_funcs = data_corroboration(base, other, pairs)[2]
        labels, ratios, out_of_order, top = {}, {}, set(), -1
        for i in sorted(pairs):
            if pairs[i] < top: out_of_order.add(i)
            top = max(top, pairs[i])
        agree_n = disagree_n = incomparable_n = 0
        for i, j in pairs.items():
            if base.bodies[i] != other.bodies[j]: continue
            agree, disagree, incomparable = call_check(base, other, pairs, i, j)
            agree_n += agree; disagree_n += disagree; incomparable_n += incomparable
            if disagree or i in amb_funcs: lab = "exact-conflict"
            elif counts_b[base.hashes[i]] == 1 and counts_o[other.hashes[j]] == 1: lab = "exact-unique"
            elif agree: lab = "exact"
            else: lab = "exact-order"
            labels[i] = "moved-" + ("order" if lab == "exact-order" else lab) if i in out_of_order else lab
            ratios[i] = 1.0
        reloc_conf = set()
        for a, b in pairs.items():
            if base.bodies[a] != other.bodies[b]: continue
            for off in reloc_offs(base, other, sb, so, a, b):
                la = base.reloc_target.get(base.entries[a] + off); lb = other.reloc_target.get(other.entries[b] + off)
                if la and lb and len(la) == len(lb) and all(t1 == t2 for (t1, _), (t2, _) in zip(la, lb)):
                    for (_t1, d1), (_t2, d2) in zip(la, lb):
                        ti = base.entry_index.get(d1)
                        if ti is not None and pairs.get(ti) == other.entry_index.get(d2): reloc_conf.add(ti)
        for i, j in list(pairs.items()):
            if i in labels: continue
            ratios[i] = difflib.SequenceMatcher(None, base.bodies[i], other.bodies[j], autojunk=False).ratio()
            if ratios[i] >= min_ratio:
                labels[i] = "similar"; continue
            labels[i] = "changed-call" if kind.get(i) == "called" else "changed-pointer" if i in confirmed else "changed-reloc" if i in reloc_conf else "changed"
        doomed = [i for i, lab in labels.items() if lab == "changed"]
        if not doomed:
            break
        for i in doomed:
            del pairs[i]; kind.pop(i, None)
    return labels, ratios, (agree_n, disagree_n, incomparable_n), counts_b, counts_o

def build_lines(base_name, other_name, base, other, pairs, kind, labels, ratios, gstats, counts_b, counts_o, dstats):
    anchors = [h for h in counts_b if counts_b[h] == 1 and counts_o.get(h) == 1]
    ib = {h: i for i, h in enumerate(base.hashes)}; io = {h: j for j, h in enumerate(other.hashes)}
    moved, top = 0, -1
    for h in sorted(anchors, key=lambda h: ib[h]):
        if io[h] < top: moved += 1
        top = max(top, io[h])
    label_counts = collections.Counter(labels.values())
    kind_counts = collections.Counter(kind.get(i, "?") for i in pairs)
    lines = []; lines.append("# buildmap.py: function address map %s -> %s" % (base_name, other_name))
    lines.append("# base-sha256 %s" % base.sha256)
    lines.append("# other-sha256 %s" % other.sha256)
    lines.append("# .text base %08X-%08X other %08X-%08X" % (base.text_lo, base.text_hi, other.text_lo, other.text_hi))
    lines.append("# format: BASE OTHER CONFIDENCE BASE_SIZE OTHER_SIZE SIMILARITY")
    lines.append("# unmatched base functions: BASE - unmatched BASE_SIZE 0 0.000")
    lines.append("# other-only functions (after the base list): # - OTHER inserted 0 OTHER_SIZE 0.000")
    lines.append("# confidences: exact-unique (identical body, unique in both builds), exact (identical, duplicate, branches agree), exact-order (identical, duplicate, order only), exact-conflict (identical, branch/data disagreement), moved-* (out of order),")
    lines.append("#   similar (different body, similarity >= threshold), changed-call/changed-pointer/changed-reloc (below threshold, call/slot/reloc evidence); no-evidence pairs unmatched")
    lines.append("# functions: base %d, other %d, matched %d, unmatched %d, other-only %d" % (len(base.entries), len(other.entries), len(pairs), len(base.entries) - len(pairs), len(other.entries) - len(pairs)))
    lines.append("# unique-body anchors %d, anchors out of order %d" % (len(anchors), moved))
    lines.append("# identical-function branches agree %d disagree %d incomparable %d" % gstats)
    lines.append("# relocated data targets from identical functions: %d distinct (%d ambiguous), skipped sites %d" % (dstats["data_targets"], dstats["data_ambiguous"], dstats["skipped_sites"]))
    for lab in ("exact-unique", "exact", "exact-order", "exact-conflict", "moved-exact-unique", "moved-exact", "moved-order", "moved-exact-conflict", "similar", "changed-call", "changed-pointer", "changed-reloc"):
        if label_counts.get(lab):
            lines.append("# matched %-16s %d" % (lab, label_counts[lab]))
    for k in ("moved", "positional"):
        if kind_counts.get(k):
            lines.append("# paired by %-10s %d" % (k, kind_counts[k]))
    for i in range(len(base.entries)):
        bs = base.ends[i] - base.entries[i]
        if i in pairs:
            j = pairs[i]
            lines.append("%08X %08X %s %d %d %.3f" % (base.entries[i], other.entries[j], labels[i], bs, other.ends[j] - other.entries[j], ratios[i]))
        else:
            lines.append("%08X - unmatched %d 0 0.000" % (base.entries[i], bs))
    taken = set(pairs.values())
    extra = [j for j in range(len(other.entries)) if j not in taken]
    if extra:
        lines.append("# other-only functions:")
        for j in extra:
            lines.append("# - %08X inserted 0 %d 0.000" % (other.entries[j], other.ends[j] - other.entries[j]))
    print("functions: base %d, other %d; matched %d (%.2f%%), unmatched %d, other-only %d" % (len(base.entries), len(other.entries), len(pairs), 100.0 * len(pairs) / max(1, len(base.entries)), len(base.entries) - len(pairs), len(other.entries) - len(pairs)), file=sys.stderr)
    for lab in sorted(label_counts): print("  %-16s %d" % (lab, label_counts[lab]), file=sys.stderr)
    print("anchors %d, anchors out of order %d; identical-function branches agree %d disagree %d incomparable %d data targets %d ambiguous %d skipped %d" % (len(anchors), moved, gstats[0], gstats[1], gstats[2], dstats["data_targets"], dstats["data_ambiguous"], dstats["skipped_sites"]), file=sys.stderr)
    return lines, len(anchors), moved

def main():
    ap = argparse.ArgumentParser(description="Per-function address map between two RPX builds: entries from the entry point, link-branch targets and address-taken relocations (a function reachable only by a tail branch is not an entry), matched by normalised bodies, then graded by uniqueness, similarity, branch/data agreement and data slots. Pairs with no evidence are left unmatched. Object-layout field shifts are not modelled.")
    ap.add_argument("base", help="base (canonical) RPX file")
    ap.add_argument("other", help="other regional RPX file")
    ap.add_argument("-o", "--out", help="write the map here instead of stdout")
    ap.add_argument("--base-name", default="BASE")
    ap.add_argument("--other-name", default="OTHER")
    ap.add_argument("--min-ratio", type=float, default=0.6, help="lowest body word similarity for a `similar` pairing without other evidence (default 0.6)")
    args = ap.parse_args()
    if not 0.0 <= args.min_ratio <= 1.0: ap.error("--min-ratio must be between 0 and 1")
    try:
        base, other = Binary(args.base), Binary(args.other)
    except (OSError, ValueError, struct.error, IndexError, KeyError, zlib.error) as e:
        print("buildmap.py: %s" % e, file=sys.stderr)
        return 2
    try:
        pairs, kind, pending = align(base, other, args.min_ratio)
        pair_moved(base, other, pairs, kind)
        pair_through_pointers(base, other, pairs, kind, data_corroboration(base, other, pairs)[0])
        pair_positional(pairs, kind, pending)
        data_map, dstats, amb_funcs = data_corroboration(base, other, pairs)
        confirmed = pointer_confirmed(base, other, pairs, data_map)
        labels, ratios, gstats, counts_b, counts_o = grade(base, other, pairs, kind, args.min_ratio, amb_funcs, confirmed, data_map)
    except (ValueError, IndexError, KeyError) as e:
        print("buildmap.py: %s" % e, file=sys.stderr)
        return 2
    lines, anchors, anchors_moved = build_lines(args.base_name, args.other_name, base, other, pairs, kind, labels, ratios, gstats, counts_b, counts_o, dstats)
    if anchors < len(base.entries) // 8:
        print("buildmap.py: only %d of %d functions have a body unique to both builds: too few to tie the two together" % (anchors, len(base.entries)), file=sys.stderr)
        return 2
    try:
        out = open(args.out, "w") if args.out else sys.stdout
        out.write("\n".join(lines) + "\n")
        if out is not sys.stdout:
            out.close()
    except OSError as e:
        print("buildmap.py: %s" % e, file=sys.stderr)
        return 2
    if anchors_moved > 0: print("WARNING: %d of %d unique-body anchors are out of order (anchors %d, n/8 %d); the pairing may be wrong" % (anchors_moved, anchors, anchors, len(base.entries) // 8), file=sys.stderr)
    return 0

if __name__ == "__main__":
    sys.exit(main())
