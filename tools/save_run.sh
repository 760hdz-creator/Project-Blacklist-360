#!/bin/sh
# tools/save_run.sh N SAVE ROUTE TIMEOUT [DUMP_FRAMES] : fresh LOCALAPPDATA from scratch/saves/SAVE (content + shadercache),
# then run with ROUTE (scratch/ROUTE); log out/bootN.log, shots in out/shotsN. Example: save_run.sh 80 m1_start route_m1.txt 600 4000,8000
# Saves (ignored by git): scratch/saves/m1_start = mission 1 Safehouse checkpoint; route_m1.txt = 850:A,2500:A
# ("RESUME AT CHECKPOINT") puts Sam in the Benghazi market by frame 3000 (~107 s, was ~1424 s via the full route).
R="G:/Project Blacklist 360"
N=$1; S=$2; ROUTE=$3; T=$4; D=${5:-}
L="$R/scratch/la_run$N"
case "$L" in "$R/scratch/la_run"[0-9]*) ;; *) echo "bad path $L"; exit 1;; esac
rm -rf "$L"; mkdir -p "$L/BlacklistRecomp"
cp -r "$R/scratch/saves/$S/." "$L/BlacklistRecomp/"
mkdir -p "$R/out/shots$N"; cd "$R/out/shots$N"
if [ -n "$D" ]; then export SCDA_DUMP_FRAME="$D" SCDA_DUMP_BACKBUFFER=1; fi
LOCALAPPDATA="$L" SCDA_WATCHDOG=60 SCDA_AUTOPRESS="@$R/scratch/$ROUTE" \
python -I "$R/scratch/run_test.py" --timeout "$T" --log "$R/out/boot$N.log" -- \
  "$R/runtime/build/blacklist.exe" "$R/assets/game/default.img"
echo "exit $?"
