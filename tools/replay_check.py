#!/usr/bin/env python3
"""Renderer regression check on frame captures (runtime/src/gpu/frame_capture.h): seconds per scene.

    python tools/replay_check.py baseline [--scenes a,b]   # before a change: reference images + noise
    python tools/replay_check.py check    [--scenes a,b]   # after it: diff against the baseline

Scenes come from tools/replay_scenes.txt (name, capture folder, settings .ini or - for the default, frame to
dump; paths relative to the repo). baseline replays every scene twice: the second pass measures replay noise (host timing, query
results), and a scene's threshold is max(2 x noise, --min) percent of pixels off by more than --delta.
check replays once and writes out/replay_check/report.txt, diff_<scene>.png (|difference| x 4, red where over
--delta) and side_<scene>.png (baseline | new). Exit code 1 when a scene is over its threshold.
Extra SCDA_* variables in the environment apply to every replay (A/B a knob without rebuilding:
SCDA_POLY_OFFSET_MUL=4,1 python tools/replay_check.py check).
"""
import argparse
import json
import os
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.environ.get("SCDA_TEST_EXE") or os.path.join(ROOT, "runtime", "build", "blacklist.exe")  # SCDA_TEST_EXE: another build
IMAGE = os.path.join(ROOT, "assets", "game", "default.img")
RUNNER = os.path.join(ROOT, "scratch", "run_test.py")


def load_scenes(path, only):
    scenes = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            name, cap, ini, frame = line.split()
            if only and name not in only:
                continue
            scenes.append({"name": name, "cap": os.path.join(ROOT, cap), "ini": None if ini == "-" else os.path.join(ROOT, ini), "frame": int(frame)})
    return scenes


def replay(scene, out):
    """Replays one scene into `out`; returns the dumped frame as an RGB uint8 array (None on failure)."""
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(out)
    num = "".join(c for c in os.path.basename(scene["cap"]) if c.isdigit())
    la = os.path.join(ROOT, "scratch", "la_run" + num)
    if not (num and os.path.isdir(la)):
        la = os.path.join(ROOT, "scratch", "la_replay")
        os.makedirs(la, exist_ok=True)
    env = dict(os.environ, LOCALAPPDATA=la, SCDA_REPLAY=scene["cap"], SCDA_DUMP_FRAME=str(scene["frame"]))
    if scene["ini"]:
        env["SCDA_SETTINGS"] = scene["ini"]
    else:
        env.pop("SCDA_SETTINGS", None)
    log = os.path.join(out, "replay.log")
    subprocess.run([sys.executable, "-I", RUNNER, "--timeout", "300", "--log", log, "--", EXE, IMAGE],
                   cwd=out, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    img = os.path.join(out, "scda_frame_%d.bmp" % scene["frame"])
    done = os.path.exists(log) and "[replay] done" in open(log, encoding="utf-8", errors="replace").read()
    if not (done and os.path.exists(img)):
        print("  %s: replay FAILED (see %s)" % (scene["name"], log))
        return None
    return np.asarray(Image.open(img).convert("RGB"))


def diff(a, b, delta):
    """Percent of pixels whose largest channel difference exceeds delta, mean abs difference, the |d| map."""
    if a.shape != b.shape:
        return 100.0, 255.0, None
    d = np.abs(a.astype(np.int16) - b.astype(np.int16)).max(axis=2)
    return 100.0 * float((d > delta).mean()), float(d.mean()), d


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["baseline", "check"])
    ap.add_argument("--scenes", default="", help="comma-separated scene names (default: all)")
    ap.add_argument("--list", default=os.path.join(ROOT, "tools", "replay_scenes.txt"))
    ap.add_argument("--delta", type=int, default=8, help="per-pixel difference that counts (0-255)")
    ap.add_argument("--min", type=float, default=0.05, help="smallest threshold, percent of pixels")
    args = ap.parse_args()
    scenes = load_scenes(args.list, set(filter(None, args.scenes.split(","))))
    if not scenes:
        sys.exit("no scenes")
    base_dir = os.path.join(ROOT, "out", "replay_baseline")
    if args.mode == "baseline":
        for s in scenes:
            a = replay(s, os.path.join(base_dir, s["name"]))
            b = replay(s, os.path.join(base_dir, s["name"] + "_noise"))
            if a is None or b is None:
                continue
            noise, mean, _ = diff(a, b, args.delta)
            json.dump({"noise": noise, "mean": mean, "frame": s["frame"], "shape": list(a.shape)},
                      open(os.path.join(base_dir, s["name"], "baseline.json"), "w"))
            print("  %-12s baseline %dx%d, replay noise %.3f%% (threshold %.3f%%)" % (
                s["name"], a.shape[1], a.shape[0], noise, max(2 * noise, args.min)))
        return
    check_dir = os.path.join(ROOT, "out", "replay_check")
    os.makedirs(check_dir, exist_ok=True)
    lines, failed = [], 0
    for s in scenes:
        meta_path = os.path.join(base_dir, s["name"], "baseline.json")
        if not os.path.exists(meta_path):
            lines.append("%-12s NO BASELINE (run: python tools/replay_check.py baseline --scenes %s)" % (s["name"], s["name"]))
            failed += 1
            continue
        meta = json.load(open(meta_path))
        a = np.asarray(Image.open(os.path.join(base_dir, s["name"], "scda_frame_%d.bmp" % s["frame"])).convert("RGB"))
        b = replay(s, os.path.join(check_dir, s["name"]))
        if b is None:
            lines.append("%-12s REPLAY FAILED" % s["name"])
            failed += 1
            continue
        pct, mean, d = diff(a, b, args.delta)
        limit = max(2 * meta["noise"], args.min)
        bad = pct > limit
        failed += bad
        lines.append("%-12s %s  %.3f%% pixels > %d (limit %.3f%%, noise %.3f%%), mean |d| %.3f" % (
            s["name"], "CHANGED" if bad else "ok     ", pct, args.delta, limit, meta["noise"], mean))
        if d is not None:
            heat = np.clip(d.astype(np.int32) * 4, 0, 255).astype(np.uint8)
            rgb = np.stack([heat, heat, heat], axis=2)
            rgb[d > args.delta] = (255, 0, 0)
            Image.fromarray(rgb).save(os.path.join(check_dir, "diff_%s.png" % s["name"]))
            side = np.concatenate([a, b], axis=1)
            Image.fromarray(side).save(os.path.join(check_dir, "side_%s.png" % s["name"]))
    report = "\n".join(lines)
    print(report)
    with open(os.path.join(check_dir, "report.txt"), "w", encoding="utf-8") as f:
        f.write(report + "\n")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
