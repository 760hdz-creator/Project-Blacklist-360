#!/bin/sh
# One benchmark run: start the game (second monitor), record a Tracy trace, write the report.
#   sh tools/bench.sh NAME [SECONDS] [IMAGE] [EXE]
# NAME      run name; files land in out/perf/NAME.{tracy,json,txt,log}
# SECONDS   trace length (default 60); the game runs 30 s longer so the capture always ends first
# IMAGE     flat image to run (default: Blacklist's assets/game/default.img)
# EXE       runtime exe (default runtime/build/blacklist.exe; must be built with -DBL_TRACY=ON)
# Extra env for the game (e.g. a scripted pad route) passes straight through.
# Saves/settings go to scratch/la (LOCALAPPDATA), never to the real install's.
set -e
cd "$(dirname "$0")/.."
name=${1:?run name}; secs=${2:-60}
img=${3:-"$(pwd)/assets/game/default.img"}; exe=${4:-runtime/build/blacklist.exe}
mkdir -p out/perf scratch/la
export LOCALAPPDATA="$(pwd -W 2>/dev/null || pwd)/scratch/la"
python "G:/Project Blacklist/scripts/run_secondary.py" --timeout $((secs + 30)) --log "out/perf/$name.log" -- \
  "$exe" "$img" > "out/perf/$name.launcher.txt" 2>&1 &
sleep 5
external/tracy/capture/build/tracy-capture.exe -o "out/perf/$name.tracy" -f -s "$secs" > "out/perf/$name.capture.txt" 2>&1
wait
python -I tools/perf_report.py "out/perf/$name.tracy" --json "out/perf/$name.json" | tee "out/perf/$name.txt"
