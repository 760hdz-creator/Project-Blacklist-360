#!/usr/bin/env python3
"""Rewrite guest function addresses in any text (profiler output, Tracy CSV export, crash log) into names.

    python -I tools/guest_names.py [--names out/ps3_names.json ...] < in.txt > out.txt
    python -I tools/guest_names.py FILE [FILE ...]

Every `sub_8XXXXXXX` (XenonRecomp's function names, which is what the PDB, Tracy samples and the runtime's
SCDA_PROFILE sampler show) and every bare `0x8XXXXXXX` that is a known function start becomes
`sub_8XXXXXXX[Name]`, so the address stays greppable. Names come from tools/name_transfer.py output
(transferred from the PS3 build) plus any later JSON with the same {"names": {"8XXXXXXX": {"name": ...}}} shape;
later files win. Stdlib only.
"""
import argparse
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SUB = re.compile(r"\bsub_([0-9A-Fa-f]{8})\b(?!\[)")
HEX = re.compile(r"\b0x(8[0-9A-Fa-f]{7})\b")


def load(paths):
    names = {}
    for p in paths:
        if not os.path.exists(p):
            continue
        with open(p, encoding="utf-8") as f:
            for k, v in json.load(f).get("names", {}).items():
                nm = v.get("name") if isinstance(v, dict) else v
                if nm:
                    names[k.upper()] = nm
    return names


def rewrite(line, names):
    line = SUB.sub(lambda m: f"{m.group(0)}[{names[m.group(1).upper()]}]" if m.group(1).upper() in names
                   else m.group(0), line)
    return HEX.sub(lambda m: f"{m.group(0)}[{names[m.group(1).upper()]}]" if m.group(1).upper() in names
                   else m.group(0), line)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="*")
    ap.add_argument("--names", nargs="+", default=[os.path.join(ROOT, "out", "ps3_names.json")])
    a = ap.parse_args()
    names = load(a.names)
    if not names:
        sys.exit("no names loaded (run tools/name_transfer.py first)")
    srcs = a.files or ["-"]
    for s in srcs:
        f = sys.stdin if s == "-" else open(s, encoding="utf-8", errors="replace")
        for line in f:
            sys.stdout.write(rewrite(line, names))
        if f is not sys.stdin:
            f.close()


if __name__ == "__main__":
    main()
