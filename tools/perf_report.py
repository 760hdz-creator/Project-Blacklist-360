#!/usr/bin/env python3
"""Benchmark report from a Tracy capture (runtime built with -DBL_TRACY=ON, see docs/PERF.md).

    python -I tools/perf_report.py TRACE.tracy [--from S] [--to S] [--hitch-ms 50] [--json out.json]
    python -I tools/perf_report.py --compare A.json B.json

Frame times come from the "present" zone (one per presented frame, include/perf.h BL_FRAME next to it).
Report: frames, average fps, 1% / 0.1% lows (fps of the slowest 1% / 0.1% frames), frame-time p50/p90/p99/max,
and every hitch (frame >= --hitch-ms) with what overlapped it on any thread: shader compiles, file reads, GPU
command processing, audio decode - the usual stutter sources, named. Then the top zones by total time.
--compare prints two saved reports side by side with the change in %.
Needs external/tracy/csvexport/build/tracy-csvexport.exe (tools/build_tracy_tools: see docs/PERF.md).
Works the same for Windows and Linux captures (a .tracy file is portable). Stdlib only.
"""
import argparse
import bisect
import collections
import csv
import io
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CSVEXPORT = os.path.join(ROOT, "external", "tracy", "csvexport", "build",
                         "tracy-csvexport.exe" if os.name == "nt" else "tracy-csvexport")
STUTTER = ("shader compile", "file read", "cp tick", "xma decode")   # "guest wait" left out: many threads
# wait at once, so its overlap total says little and unwrapping its millions of events is slow


def export(trace, *args):
    out = subprocess.run([CSVEXPORT, *args, trace], capture_output=True, text=True, check=True).stdout
    return list(csv.DictReader(io.StringIO(out)))


def pct(sorted_vals, p):
    if not sorted_vals:
        return 0.0
    i = min(len(sorted_vals) - 1, max(0, int(round(p / 100.0 * (len(sorted_vals) - 1)))))
    return sorted_vals[i]


def low_fps(frame_ms, frac):
    """Average fps over the slowest `frac` of frames (the usual "1% low")."""
    if not frame_ms:
        return 0.0
    worst = sorted(frame_ms, reverse=True)[:max(1, int(len(frame_ms) * frac))]
    return 1000.0 / (sum(worst) / len(worst))


def report(a):
    by = collections.defaultdict(list)       # zone -> [(start_ns, end_ns, thread)]
    for z in ("present",) + STUTTER:
        for r in export(a.trace, "-u", "-c", "-f", z):
            if r["name"] != z:
                continue
            s = int(r["ns_since_start"])
            by[z].append((s, s + int(r["exec_time_ns"]), r["thread"]))
    pres = sorted(s for s, _e, _t in by.get("present", []))
    lo = a.__dict__.get("from") or 0.0
    hi = a.to if a.to else float("inf")
    pres = [p for p in pres if lo * 1e9 <= p <= hi * 1e9]
    if len(pres) < 2:
        sys.exit("fewer than 2 'present' zones in the window: was the runtime built with BL_TRACY and did it draw?")
    frames = [((pres[i] - pres[i - 1]) / 1e6, pres[i - 1], pres[i]) for i in range(1, len(pres))]
    ms = [f[0] for f in frames]
    srt = sorted(ms)
    span = (pres[-1] - pres[0]) / 1e9
    res = {
        "trace": os.path.basename(a.trace), "window_s": [round(pres[0] / 1e9, 2), round(pres[-1] / 1e9, 2)],
        "frames": len(ms), "fps_avg": round(len(ms) / span, 2),
        "fps_1pct_low": round(low_fps(ms, 0.01), 2), "fps_01pct_low": round(low_fps(ms, 0.001), 2),
        "ms_p50": round(pct(srt, 50), 2), "ms_p90": round(pct(srt, 90), 2), "ms_p99": round(pct(srt, 99), 2),
        "ms_max": round(srt[-1], 2), "hitches": [],
    }
    # overlap index per stutter zone
    idx = {}
    for z in STUTTER:
        lst = sorted(by.get(z, []))
        idx[z] = ([s for s, _e, _t in lst], lst)
    for f_ms, s, e in frames:
        if f_ms < a.hitch_ms:
            continue
        cause = {}
        for z, (starts, lst) in idx.items():
            i = bisect.bisect_left(starts, s - 2_000_000_000)   # zones that started up to 2 s earlier
            tot = 0
            for zs, ze, _t in lst[i:bisect.bisect_right(starts, e)]:
                ov = min(ze, e) - max(zs, s)
                if ov > 0:
                    tot += ov
            if tot:
                cause[z] = round(tot / 1e6, 1)
        res["hitches"].append({"t_s": round(s / 1e9, 3), "ms": round(f_ms, 1), "overlap_ms": cause})
    stats = export(a.trace)
    top = sorted(stats, key=lambda r: -float(r["total_ns"]))[:12]
    res["zones"] = [{"name": r["name"], "count": int(r["counts"]), "total_ms": round(float(r["total_ns"]) / 1e6, 1),
                     "mean_us": round(float(r["mean_ns"]) / 1e3, 1), "max_ms": round(float(r["max_ns"]) / 1e6, 2)}
                    for r in top]
    return res


def show(res):
    print(f"{res['trace']}: {res['frames']} frames in {res['window_s'][0]}-{res['window_s'][1]} s")
    print(f"  fps avg {res['fps_avg']}  1% low {res['fps_1pct_low']}  0.1% low {res['fps_01pct_low']}")
    print(f"  frame ms p50 {res['ms_p50']}  p90 {res['ms_p90']}  p99 {res['ms_p99']}  max {res['ms_max']}")
    h = res["hitches"]
    print(f"  hitches: {len(h)}" + (" (frame time, then what overlapped it on any thread, ms)" if h else ""))
    for x in h[:25]:
        c = ", ".join(f"{k} {v}" for k, v in sorted(x["overlap_ms"].items(), key=lambda kv: -kv[1]))
        print(f"    t={x['t_s']:9.3f}s  {x['ms']:7.1f} ms  {c}")
    if len(h) > 25:
        print(f"    ... {len(h) - 25} more")
    print("  top zones (total over all threads):")
    for z in res["zones"]:
        print(f"    {z['name']:<24} {z['count']:>10}x  total {z['total_ms']:>10.1f} ms  "
              f"mean {z['mean_us']:>9.1f} us  max {z['max_ms']:>8.2f} ms")


def compare(pa, pb):
    with open(pa) as f:
        a = json.load(f)
    with open(pb) as f:
        b = json.load(f)
    print(f"{'':16}{a['trace']:>22}{b['trace']:>22}   change")
    for k, better in (("fps_avg", 1), ("fps_1pct_low", 1), ("fps_01pct_low", 1), ("ms_p50", -1), ("ms_p90", -1),
                      ("ms_p99", -1), ("ms_max", -1)):
        va, vb = a[k], b[k]
        ch = (vb - va) / va * 100 if va else 0.0
        mark = "better" if ch * better > 0.5 else ("worse" if ch * better < -0.5 else "same")
        print(f"{k:16}{va:>22}{vb:>22}   {ch:+6.1f}% {mark}")
    print(f"{'hitches':16}{len(a['hitches']):>22}{len(b['hitches']):>22}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("trace", nargs="?")
    ap.add_argument("--from", type=float, default=0.0, help="window start, seconds since capture start")
    ap.add_argument("--to", type=float, default=0.0, help="window end (0 = end)")
    ap.add_argument("--hitch-ms", type=float, default=50.0)
    ap.add_argument("--json", help="also save the report as JSON (for --compare)")
    ap.add_argument("--compare", nargs=2, metavar=("A.json", "B.json"))
    a = ap.parse_args()
    if a.compare:
        return compare(*a.compare)
    if not a.trace:
        ap.error("trace file needed")
    res = report(a)
    show(res)
    if a.json:
        with open(a.json, "w") as f:
            json.dump(res, f, indent=1)


if __name__ == "__main__":
    main()
