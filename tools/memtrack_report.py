#!/usr/bin/env python3
"""Memory budget report from a SCDA_MEMTRACK=1 run log (runtime/src/memtrack.cpp).

    python -I tools/memtrack_report.py LOG [--names out/ps3_names.json] [--budget 512] [--at SECONDS]

Prints: the live-MB timeline (every 20 s line), which tags (memory categories) hold the memory, and the caller
chains in the first report past --budget MB (default 512, a real Xbox 360's total) or the last report at or before
--at seconds, each address named with the nearest PS3-transferred function name (tools/name_transfer.py) at or
below it, "+0x.." from that function's start.
"""
import argparse
import bisect
import json
import os
import re

LIVE = re.compile(r"^\[memtrack\] (?:(\d+) s|crossed (\d+) MB at (\d+) s): live (\d+) MB peak (\d+) MB blocks (\d+) \| tags(.*)$")
GEAR = re.compile(r"^\[mem\] (\d+) s: .* guest title (\d+) MB; tags live/alloc/freed MB:.* 824CCC8C (\d+)/")
CHAIN = re.compile(r"^\[memtrack\] ( |\+) ([0-9A-F]{8}) <- ([0-9A-F]{8}) <- ([0-9A-F]{8}) tag (\d+): live ([\d.]+) MB peak ([\d.]+) MB "
                   r"total ([\d.]+) MB blocks (\d+)$")


def load_names(path):
    if not os.path.exists(path):
        return [], []
    names = json.load(open(path))["names"]
    addrs = sorted(int(k, 16) for k in names)
    return addrs, [names["%08X" % a]["name"] for a in addrs]


def namer(addrs, labels):
    def name(a):
        a = int(a, 16)
        if not a:
            return "-"
        i = bisect.bisect_right(addrs, a) - 1
        if i < 0 or a - addrs[i] > 0x4000:
            return "%08X" % a
        return "%08X %s+0x%X" % (a, labels[i], a - addrs[i])
    return name


def parse(log):
    reports = []  # [seconds, crossed_mb or None, live, peak, blocks, tags, live chains, total chains]
    gear = []     # (seconds, guest title MB, Gear page MB live) from the 20 s [mem] lines
    cur = None
    for line in open(log, encoding="utf-8", errors="replace"):
        line = line.rstrip("\n")
        m = LIVE.match(line)
        if m:
            secs = int(m.group(1) or m.group(3))
            tags = [tuple(int(x) for x in t.split(":")) for t in m.group(7).split()]
            cur = [secs, int(m.group(2)) if m.group(2) else None, int(m.group(4)), int(m.group(5)), int(m.group(6)), tags, [], []]
            reports.append(cur)
            continue
        m = GEAR.match(line)
        if m:
            gear.append(tuple(int(x) for x in m.groups()))
            continue
        m = CHAIN.match(line)
        if m and cur is not None:
            (cur[7] if m.group(1) == "+" else cur[6]).append(m.groups()[1:])
    return reports, gear


def print_chains(title, chains, name):
    print(f"  {title}:")
    for c in chains:
        print(f"    {float(c[4]):7.1f} MB live (peak {float(c[5]):.1f}, total {float(c[6]):.1f}, {c[7]} blocks) tag {c[3]}")
        for addr in c[:3]:
            print(f"        {name(addr)}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("log")
    ap.add_argument("--names", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "out", "ps3_names.json"))
    ap.add_argument("--budget", type=int, default=512)
    ap.add_argument("--at", type=int)
    a = ap.parse_args()
    reports, gear = parse(a.log)
    if not reports:
        raise SystemExit(f"{a.log}: no [memtrack] lines (run with SCDA_MEMTRACK=1)")
    name = namer(*load_names(a.names))

    # Heap live vs what Gear took from the system: the difference is heap space held after frees.
    print("timeline (s: heap live MB, heap peak MB, blocks | Gear pages MB, guest title MB at the nearest [mem] line):")
    for r in reports:
        g = min(gear, key=lambda x: abs(x[0] - r[0])) if gear else None
        gtxt = f" | {g[2]:>5} {g[1]:>5}" if g and abs(g[0] - r[0]) <= 20 else ""
        mark = f"   <- crossed {r[1]} MB" if r[1] else ""
        print(f"  {r[0]:>5}: {r[2]:>5} {r[3]:>5} {r[4]:>8}{gtxt}{mark}")

    if a.at is not None:
        pick = [r for r in reports if r[0] <= a.at and r[6]]
        r, why = (pick[-1] if pick else reports[-1]), f"last report at or before {a.at} s"
    else:
        pick = [r for r in reports if r[1] is not None and r[1] >= a.budget]
        if pick:
            r, why = pick[0], f"first report past {a.budget} MB"
        else:
            pick = [r for r in reports if r[6]]
            r, why = (pick[-1] if pick else reports[-1]), f"never past {a.budget} MB: last report"
    print(f"\n{why}: {r[0]} s, heap live {r[2]} MB, peak {r[3]} MB")
    print("  tags (category: live MB): " + ", ".join(f"{t}:{mb}" for t, mb in r[5]))
    print_chains("caller chains holding the most live memory", r[6], name)
    print_chains("caller chains that allocated the most in total (churn)", r[7], name)


if __name__ == "__main__":
    main()
