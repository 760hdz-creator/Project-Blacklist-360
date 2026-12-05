#!/bin/sh
# tools/replay.sh CAPTURE OUT [FRAME] : re-execute a frame capture (runtime/src/gpu/frame_capture.h) in seconds.
# CAPTURE = folder written by SCDA_CAPTURE=<dir>,<frame>,<count> (capture.bin + physical.bin), OUT = output folder
# (log + dumps). FRAME (optional) = guest frame to dump (scda_frame_<n>.bmp): normally the capture's last.
# Any other SCDA_* variable set in the environment applies as in a game run, e.g.
#   SCDA_DUMP_DRAWS="$PWD/out/r1,1,120,144" SCDA_DUMP_DEPTH=1 sh tools/replay.sh scratch/cap319 out/r1 49500
#   SCDA_HLSL_OVERRIDE=... / SCDA_POLY_OFFSET_MUL=... / SCDA_TRACE_CONSTS_VS=... work the same.
# Use the capture run's SCDA_SETTINGS (absolute path): Scale and the other display settings come from it
# (cap319 = scratch/user_settings30_s1.ini; without it the default Scale differs and nothing lines up).
# Shader disk cache: LOCALAPPDATA defaults to the capture's run folder when it exists (scratch/la_runN), else
# a throwaway folder (shaders compile on first use; replays force SCDA_SYNC_SHADERS so no draw is skipped).
# Making a capture: SCDA_CAPTURE="$PWD/scratch/capN,49500,30" sh tools/save_run.sh N SAVE ROUTE TIMEOUT
# (30 frames of warm-up rebuild host-only state such as eye adaptation; 3 is enough for geometry).
R="G:/Project Blacklist 360"
CAP=$(cd "$1" && pwd -W); OUT=$2; F=${3:-}
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd -W)
N=$(basename "$CAP" | sed 's/[^0-9]//g')
LA="$R/scratch/la_run$N"; [ -n "$N" ] && [ -d "$LA" ] || LA="$R/scratch/la_replay"
mkdir -p "$LA"
cd "$OUT"
if [ -n "$F" ]; then export SCDA_DUMP_FRAME="$F"; fi
LOCALAPPDATA="$LA" SCDA_REPLAY="$CAP" \
python -I "$R/scratch/run_test.py" --timeout 300 --log "$OUT/replay.log" -- \
  "$R/runtime/build/blacklist.exe" "$R/assets/game/default.img"
grep "\[replay\]" "$OUT/replay.log"
