#!/usr/bin/env python3
"""Per-pixel pixel-shader probe on a frame capture: every register value of one draw at one pixel, in seconds.

    python tools/shader_probe.py --cap scratch/cap321 --settings scratch/user_settings30_s1.ini \\
        --frame 49500 --draw 144 --pixel 620,370 [--out out/probe1] [--max-lines 400]

--frame is the captured guest frame (= the renderer's presented counter for captures), --draw the frame's draw
number (as in [rtrace] and SCDA_DUMP_DRAWS names), --pixel the guest window pixel (before the internal scale / MSAA, as in SCDA_PIXEL_WATCH):
the draw's PA_SC_WINDOW_OFFSET is added, like the pixel watch does.

Steps (each a replay of the capture, runtime/src/gpu/frame_capture.h):
 1. SCDA_PROBE=<frame>,<draw> + SCDA_DUMP_HLSL with an empty shader cache: logs the draw's pixel shader hash
    and writes its translated HLSL.
 2. instrument: after every statement of xenos_main that writes a register (rN, ps, vt, oCn, oDepth, a0, p0),
    store the register into the probe buffer (PS u6) when the pixel is the probed one; slot 0 = hit marker.
 3. replay with SCDA_HLSL_OVERRIDE=<instrumented> + SCDA_PROBE: the runtime reads the buffer back after the
    draw and logs [probe] lines; printed here next to the HLSL statements.
Other draws with the same pixel shader run the instrumented copy too (their writes go to an unbound UAV and
are dropped). Values come from the last write of a statement (loops: the last iteration).

    python tools/shader_probe.py instrument IN.hlsl OUT_DIR --pixel X,Y   # step 2 only
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, "runtime", "build", "blacklist.exe")
IMAGE = os.path.join(ROOT, "assets", "game", "default.img")
RUNNER = os.path.join(ROOT, "scratch", "run_test.py")

DEST = re.compile(r"^(\t+)(r\d+|ps|vt|oC[0-3]|oDepth|a0|p0)(\.[xyzw]+)?\s*=[^=]")
SCALAR = {"ps", "oDepth", "a0", "p0"}


def instrument(hlsl, x, y):
    """Returns (instrumented HLSL, [(slot, line number, statement)])."""
    lines = hlsl.split("\n")
    start = next((i for i, l in enumerate(lines) if l.startswith("void xenos_main(")), None)
    if start is None:
        raise SystemExit("no xenos_main in the HLSL")
    body = next(i for i in range(start, len(lines)) if lines[i].strip() == "{")
    end = next(i for i in range(body + 1, len(lines)) if lines[i] == "}" or lines[i] == "}\r")
    out, probes, slot = [], [], 1
    for i, line in enumerate(lines):
        if i == start:
            out.append("RWStructuredBuffer<float4> g_Probe : register(u6);")
            out.append("static bool s_probeHit = false;")
        out.append(line)
        if i == body:
            out.append("\ts_probeHit = all(uint2(iPos.xy) == uint2(%d, %d));" % (x, y))
            out.append("\tif (s_probeHit) g_Probe[0] = float4(1.0, iPos.xy, iPos.z);")
            continue
        if not (body < i < end):
            continue
        m = DEST.match(line.rstrip("\r"))
        if not m or not line.rstrip("\r").rstrip().endswith(";") or slot >= 4096:
            continue
        indent, reg = m.group(1), m.group(2)
        value = "float4(%s, 0, 0, 0)" % ("float(%s)" % reg if reg in ("a0", "p0") else reg) if reg in SCALAR else reg
        out.append("%sif (s_probeHit) g_Probe[%d] = %s;" % (indent, slot, value))
        probes.append((slot, i + 1, line.strip()))
        slot += 1
    return "\n".join(out), probes


def replay(cap, settings, out, env_extra):
    la =os.path.join(out, "la")  # empty shader cache: SCDA_DUMP_HLSL only writes what it compiles
    os.makedirs(la, exist_ok=True)
    env = dict(os.environ, LOCALAPPDATA=la, SCDA_REPLAY=os.path.abspath(cap), **env_extra)
    if settings:
        env["SCDA_SETTINGS"] = os.path.abspath(settings)
    log = os.path.join(out, "replay_%d.log" % len([f for f in os.listdir(out) if f.startswith("replay_")]))
    subprocess.run([sys.executable, "-I", RUNNER, "--timeout", "300", "--log", log, "--", EXE, IMAGE],
                   cwd=out, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    text = open(log, encoding="utf-8", errors="replace").read() if os.path.exists(log) else ""
    if "[replay] done" not in text:
        raise SystemExit("replay failed, see " + log)
    return text


def fmt(v):
    return "%12.6g" % v


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "instrument":
        ap = argparse.ArgumentParser()
        ap.add_argument("cmd")
        ap.add_argument("hlsl")
        ap.add_argument("out")
        ap.add_argument("--pixel", required=True)
        a = ap.parse_args()
        x, y = map(int, a.pixel.split(","))
        text, probes = instrument(open(a.hlsl, encoding="utf-8").read(), x, y)
        os.makedirs(a.out, exist_ok=True)
        name = os.path.basename(a.hlsl)
        open(os.path.join(a.out, name), "w", encoding="utf-8", newline="\n").write(text)
        json.dump(probes, open(os.path.join(a.out, name + ".probe.json"), "w"))
        print("%d probes -> %s" % (len(probes), os.path.join(a.out, name)))
        return
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--cap", required=True)
    ap.add_argument("--settings", default="")
    ap.add_argument("--frame", type=int, required=True)
    ap.add_argument("--draw", type=int, required=True)
    ap.add_argument("--pixel", required=True)
    ap.add_argument("--out", default=os.path.join(ROOT, "out", "probe"))
    ap.add_argument("--max-lines", type=int, default=400, help="statements printed (the log has all)")
    a = ap.parse_args()
    x, y = map(int, a.pixel.split(","))
    out = os.path.abspath(a.out)
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(out)
    probe = "%d,%d" % (a.frame, a.draw)
    hlsl_dir = os.path.join(out, "hlsl")
    log = replay(a.cap, a.settings, out, {"SCDA_PROBE": probe, "SCDA_DUMP_HLSL": hlsl_dir})
    m = re.search(r"\[probe\] present \d+ draw \d+ vs ([0-9a-f]+) ps ([0-9a-f]+)", log)
    if not m:
        raise SystemExit("draw %d of frame %d never ran (wrong --frame/--draw?)" % (a.draw, a.frame))
    vs, ps = m.groups()
    src = os.path.join(hlsl_dir, ps + ".ps.hlsl")
    if not os.path.exists(src):
        raise SystemExit("no HLSL for ps %s in %s" % (ps, hlsl_dir))
    off = re.search(r"\[probe\] window offset (-?\d+) (-?\d+) surface ([0-9A-F]+)", log)
    ox, oy = (int(off.group(1)), int(off.group(2))) if off else (0, 0)
    text, probes = instrument(open(src, encoding="utf-8").read(), x + ox, y + oy)
    ovr = os.path.join(out, "override")
    os.makedirs(ovr)
    open(os.path.join(ovr, ps + ".ps.hlsl"), "w", encoding="utf-8", newline="\n").write(text)
    shutil.rmtree(os.path.join(out, "la"))  # the override is compiled fresh anyway; keep the dump pass clean
    log = replay(a.cap, a.settings, out, {"SCDA_PROBE": probe, "SCDA_HLSL_OVERRIDE": ovr})
    if "override: ok" not in log:
        bad = re.search(r"\[shader\] %s\.ps\.hlsl override: FAILED.*" % ps, log)
        raise SystemExit("instrumented shader did not compile: " + (bad.group(0) if bad else "no override line"))
    values = {int(k): tuple(map(float, v.split())) for k, v in re.findall(r"\[probe\] (\d+) (\S+ \S+ \S+ \S+)", log)}
    hit = re.search(r"\[probe\] hit at (\S+) (\S+) z (\S+)", log)
    print("draw %d frame %d: vs %s ps %s, pixel %d,%d (surface %d,%d: window offset %d,%d)" % (
        a.draw, a.frame, vs, ps, x, y, x + ox, y + oy, ox, oy))
    if not hit:
        print("pixel NOT HIT: outside the draw's triangles, culled, or depth/stencil-rejected before the shader")
        return
    print("hit: pos %s %s z %s   (HLSL %s, %d probes)" % (hit.group(1), hit.group(2), hit.group(3), src, len(probes)))
    report = []
    for slot, line_no, stmt in probes:
        v = values.get(slot)
        vals = " ".join(fmt(c) for c in v) if v else "   (not reached)"
        report.append("%5d  %-70s %s" % (line_no, stmt[:70], vals))
    open(os.path.join(out, "report.txt"), "w", encoding="utf-8").write("\n".join(report) + "\n")
    for r in report[: a.max_lines]:
        print(r)
    if len(report) > a.max_lines:
        print("... %d more in %s" % (len(report) - a.max_lines, os.path.join(out, "report.txt")))


if __name__ == "__main__":
    main()
