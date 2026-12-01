#!/usr/bin/env python3
"""Export per-function fingerprints from the PS3 build of Blacklist, to carry its names over to the 360 build.

    python -I tools/ps3_fingerprints.py [--ps3 "G:/Project Blacklist"] [--out out/ps3_fingerprints.json]

Reuses the PS3 symbolizer (G:/Project Blacklist/scripts/symbolize.py, read only) to analyse its EBOOT.elf, then
writes for every function that has a name (symbolizer or AI) or references a string:
  name, confidence, source        best PS3 name (AI names from out/symbols/ai_names.json as confidence "ai")
  strings                         text strings the function builds a pointer to (the main cross-build anchor:
                                  both consoles compile the same source, so a function keeps its strings)
  callees                         PS3 addresses it calls, so a matcher can propagate from anchored functions
  size                            bytes to the next function start (PPC64 SN vs PPC32 MSVC: a loose hint only)
The output holds game text: it goes under out/ (git-ignored), never in a commit.
Python stdlib only.
"""
import argparse
import importlib.util
import json
import os
import sys


def load_symbolizer(ps3_root):
    path = os.path.join(ps3_root, "scripts", "symbolize.py")
    spec = importlib.util.spec_from_file_location("bl_ps3_symbolize", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ps3", default="G:/Project Blacklist")
    ap.add_argument("--out", default=os.path.join("out", "ps3_fingerprints.json"))
    a = ap.parse_args()

    sym = load_symbolizer(a.ps3)
    b = sym.Builder(sym.DEF_ELF, sym.DEF_GEN, sym.DEF_IMPORTS)
    b.build()

    ai = {}
    ai_path = os.path.join(a.ps3, "out", "symbols", "ai_names.json")
    if os.path.exists(ai_path):
        with open(ai_path, encoding="utf-8") as f:
            raw = json.load(f)
        for k, v in raw.get("names", {}).items():
            # same rule as the PS3 symbolizer: only names a reviewer kept
            if isinstance(v, dict) and v.get("status") in ("agreed", "confirmed") and v.get("name"):
                ai[int(k, 16)] = v["name"]

    starts = b.starts
    nxt = {s: (starts[i + 1] if i + 1 < len(starts) else s) for i, s in enumerate(starts)}
    strings = getattr(b, "func_strings", {})
    out = {}
    for fa in starts:
        n = b.names.get(fa)
        strs = [s for _v, s in strings.get(fa, [])]
        if not n and fa not in ai and not strs:
            continue
        e = {"size": nxt[fa] - fa}
        if n:
            e.update(name=n["name"], confidence=n["confidence"], source=n["source"])
        elif fa in ai:
            e.update(name=ai[fa], confidence="ai", source="ai")
        if strs:
            e["strings"] = sorted(set(strs))
        cs = sorted(b.calls.get(fa, ()))
        if cs:
            e["callees"] = [f"{c:08X}" for c in cs]
        out[f"{fa:08X}"] = e

    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "w", encoding="utf-8") as f:
        json.dump({"format": 1, "source": "PS3 BLUS31025 EBOOT.elf", "functions": out}, f)
    named = sum(1 for e in out.values() if "name" in e)
    anchored = sum(1 for e in out.values() if "strings" in e)
    both = sum(1 for e in out.values() if "name" in e and "strings" in e)
    print(f"[fp] {len(out)} functions: {named} named, {anchored} with strings, {both} named + strings -> {a.out}",
          file=sys.stderr)


if __name__ == "__main__":
    main()
