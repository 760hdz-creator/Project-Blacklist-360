#!/usr/bin/env python3
"""Carry PS3 Blacklist function names over to the 360 build by the strings both builds reference.

    python -I tools/name_transfer.py IMAGE FUNC_MAPPING [--fp out/ps3_fingerprints.json] [--base 0x82000000]
                                     [--out out/ps3_names.json]

IMAGE         the 360 flat image (tools/xex_dump output, loaded at --base)
FUNC_MAPPING  XenonRecomp's generated/ppc_func_mapping.cpp (function starts)
--fp          tools/ps3_fingerprints.py output

Per 360 function: decode lis/addis + addi/ori/load/store pairs (and plain li of a full address is impossible
on PPC32, so pairs are the whole story), keep targets that point at a printable NUL-terminated string in the
image. A string is an anchor when at most --max-refs PS3 functions and at most --max-refs 360 functions
reference it. Each 360 function scores PS3 candidates by the anchors they share (rarer anchors weigh more);
the best candidate is taken when it shares >= --min-shared anchors (or one anchor unique on both sides), beats
the runner-up clearly, and no other 360 function claims the same PS3 function with an equal score.

Output: {"names": {"8XXXXXXX": {"name", "ps3", "shared", "score", "confidence"}}} and a summary on stderr.
Confidence is the PS3 name's confidence (strong/medium/weak/ai) - a transferred name is never stronger than
its source. Stdlib only; the output holds game names, keep it under out/.
"""
import argparse
import bisect
import collections
import json
import math
import os
import re
import struct
import sys


def load_starts(path):
    starts = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.search(r"\{\s*0x([0-9A-Fa-f]{8}),\s*sub_", line)
            if m:
                starts.append(int(m.group(1), 16))
    return sorted(set(starts))


def cstr(img, base, addr, maxlen=512):
    o = addr - base
    if o < 0 or o >= len(img):
        return None
    end = img.find(b"\0", o, o + maxlen)
    if end <= o + 3:
        return None
    s = img[o:end]
    if any(c < 0x20 or c > 0x7E for c in s if c not in (9, 10, 13)):
        return None
    if o > 0 and img[o - 1] != 0 and not re.fullmatch(rb"[\w.]+", s):
        return None  # middle of a longer run that is not a merged tail
    return s.decode("ascii")


def scan_function(img, base, start, end):
    """Addresses built by lis/addis rD,0,hi followed by addi/ori/lwz/stw...(rD) lo. Simple per-function
    register tracking, reset at every branch target is not attempted: a pair is almost always adjacent."""
    hi = {}
    out = set()
    for a in range(start, end, 4):
        o = a - base
        if o + 4 > len(img):
            break
        w = struct.unpack_from(">I", img, o)[0]
        op = w >> 26
        rd, ra = (w >> 21) & 31, (w >> 16) & 31
        imm = w & 0xFFFF
        simm = imm - 0x10000 if imm & 0x8000 else imm
        if op == 15 and ra == 0:                       # lis rD, imm
            hi[rd] = (imm << 16) & 0xFFFFFFFF
            continue
        if op == 14 and ra and ra in hi:                      # addi rD, rA, simm
            out.add((hi[ra] + simm) & 0xFFFFFFFF)
            hi.pop(rd, None)
            continue
        if op == 24 and rd in hi:                      # ori rA, rS, imm (rS = bits 21-25)
            out.add(hi[rd] | imm)
            hi.pop(ra, None)
            continue
        if op in (32, 34, 40, 42, 36, 38, 44, 48, 50, 52, 54) and ra and ra in hi:   # loads / stores d(rA); rA=0 means absolute
            out.add((hi[ra] + simm) & 0xFFFFFFFF)
            continue
        if op == 18 or op == 16 or (op == 19 and ((w >> 1) & 0x3FF) in (16, 528)):
            hi.clear()                                 # branch: drop stale pairs
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image")
    ap.add_argument("mapping")
    ap.add_argument("--fp", default=os.path.join("out", "ps3_fingerprints.json"))
    ap.add_argument("--base", type=lambda s: int(s, 0), default=0x82000000)
    ap.add_argument("--out", default=os.path.join("out", "ps3_names.json"))
    ap.add_argument("--max-refs", type=int, default=3)
    ap.add_argument("--min-shared", type=int, default=2)
    a = ap.parse_args()

    with open(a.image, "rb") as f:
        img = f.read()
    starts = load_starts(a.mapping)
    if not starts:
        sys.exit("no function starts in " + a.mapping)
    print(f"[nt] image {len(img)} bytes at {a.base:#x}, {len(starts)} functions", file=sys.stderr)

    # 360 side: strings per function
    x_strs = {}
    for i, s in enumerate(starts):
        end = starts[i + 1] if i + 1 < len(starts) else min(s + 0x4000, a.base + len(img))
        got = set()
        for t in scan_function(img, a.base, s, min(end, s + 0x20000)):
            st = cstr(img, a.base, t)
            if st:
                got.add(st)
        if got:
            x_strs[s] = got
    x_ref = collections.Counter(st for v in x_strs.values() for st in v)

    # PS3 side
    with open(a.fp, encoding="utf-8") as f:
        fp = json.load(f)["functions"]
    p_strs = {k: set(e["strings"]) for k, e in fp.items() if e.get("strings") and e.get("name")}
    p_ref = collections.Counter(st for v in p_strs.values() for st in v)
    by_str = collections.defaultdict(list)
    for k, v in p_strs.items():
        for st in v:
            if p_ref[st] <= a.max_refs:
                by_str[st].append(k)

    # score
    cand = {}
    for xa, strs in x_strs.items():
        sc = collections.Counter()
        shared = collections.Counter()
        for st in strs:
            if x_ref[st] > a.max_refs or st not in by_str:
                continue
            w = 1.0 / (p_ref[st] * x_ref[st])
            for pk in by_str[st]:
                sc[pk] += w
                shared[pk] += 1
        if not sc:
            continue
        best = sc.most_common(2)
        pk, s1 = best[0]
        s2 = best[1][1] if len(best) > 1 else 0.0
        n = shared[pk]
        ok = n >= a.min_shared or (n == 1 and s1 >= 1.0)   # one anchor unique on both sides
        if ok and s1 >= 1.5 * s2 + 1e-9:
            cand[xa] = (pk, n, s1)
    # one PS3 function -> at most one 360 function: drop ties, keep the clear winner
    by_p = collections.defaultdict(list)
    for xa, (pk, n, s1) in cand.items():
        by_p[pk].append((s1, xa))
    names = {}
    for pk, lst in by_p.items():
        lst.sort(reverse=True)
        if len(lst) > 1 and lst[0][0] < 1.5 * lst[1][0]:
            continue
        s1, xa = lst[0]
        e = fp[pk]
        names[f"{xa:08X}"] = {"name": e["name"], "ps3": pk, "shared": cand[xa][1], "score": round(s1, 3),
                              "confidence": e.get("confidence", "weak")}
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "w", encoding="utf-8") as f:
        json.dump({"format": 1, "names": names}, f, indent=0)
    conf = collections.Counter(v["confidence"] for v in names.values())
    print(f"[nt] 360 functions with strings: {len(x_strs)}; candidates {len(cand)}; named {len(names)} "
          f"({100.0 * len(names) / len(starts):.1f}% of all) by PS3 confidence: {dict(conf)} -> {a.out}",
          file=sys.stderr)


if __name__ == "__main__":
    main()
