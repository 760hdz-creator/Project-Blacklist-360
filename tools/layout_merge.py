#!/usr/bin/env python3
"""Merge the two discs' _dvd.layout files, so the game's file table lists the disc 2 files too.

    python -I tools/layout_merge.py DISC1_LAYOUT DISC2_LAYOUT OUT

_dvd.layout is the game's file table: line 1 "sku:<sku>|count:<entries>,<total bytes>", then "path,size" per
file (CRLF), last "_dvd.layout,0" (not counted). The engine's file manager only opens files listed there and
returns a null reader for others: with disc 1's layout alone every disc 2 map (S_DET, S_QOD, ...) crashed in
UGameEngine::vf155 (sub_8280A100, null reader after the vtable+16 open; boot82/83). tools/disc_merge.py keeps
disc 1's copy of the layout (assets/game/_dvd.layout) and puts disc 2's in disc_merge_conflicts/disc2/.
OUT = disc 1's entries in order, then disc 2's entries disc 1 lacks (path compared case-insensitively),
header count/total recomputed. Both discs must have the same sku.
"""
import sys


def read(path):
    lines = open(path, "rb").read().decode("ascii").split("\r\n")
    head = lines[0]
    entries = [l for l in lines[1:] if l and l.lower() != "_dvd.layout,0"]
    return head, entries


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    h1, e1 = read(sys.argv[1])
    h2, e2 = read(sys.argv[2])
    sku1, sku2 = h1.split("|")[0], h2.split("|")[0]
    if sku1 != sku2:
        sys.exit(f"sku differs: {sku1} / {sku2}")
    seen = {e.rsplit(",", 1)[0].lower() for e in e1}
    added = [e for e in e2 if e.rsplit(",", 1)[0].lower() not in seen]
    out = e1 + added
    total = sum(int(e.rsplit(",", 1)[1]) for e in out)
    text = f"{sku1}|count:{len(out)},{total}\r\n" + "".join(e + "\r\n" for e in out) + "_dvd.layout,0\r\n"
    open(sys.argv[3], "wb").write(text.encode("ascii"))
    print(f"{len(e1)} disc 1 + {len(added)} disc 2 entries -> {sys.argv[3]} ({total} bytes listed)")


if __name__ == "__main__":
    main()
