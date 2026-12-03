#!/usr/bin/env python3
"""Make a save snapshot that resumes in another map (boot straight into any level, with tools/save_run.sh).

    python -I tools/save_map.py SRC DST MAP [--list]

SRC / DST  save snapshot folders (scratch/saves/<name>: content/ + shadercache/), DST is created (must not exist).
MAP        level name as in Default/UMDs/<MAP>_Global_00_strm.umd: S_AFB S_AIR S_BAD S_BLO S_CHE S_CON S_DET S_FRE
           S_FUE S_KOB S_NOU S_PAL S_QOD (story), HUB, D_* (co-op / Grim missions, untested).

The checkpoint header of sc6_save.sav holds the map as a length-prefixed string (u8 length incl. NUL, then
the name: 06 "S_KOB\\0" at 0x39D in the mission 1 save), before a zlib blob. "RESUME AT CHECKPOINT" then loads
that map from its start (the checkpoint id no longer matches, so the level's opening plays), with the rest of the
campaign state (difficulty, loadout) from the save. No checksum covers the header (boot81: S_KOB -> S_BAD loads
"INSURGENT STRONGHOLD" in game at frame 3000). A name of another length shifts the bytes after it: only the
5-letter S_* maps are tested. Map content for missions 8+ is on disc 2: run on assets/game, not game_d1.
"""
import argparse
import os
import re
import shutil
import sys

SAVE = os.path.join("content", "00000001", "sc6_save.sav", "sc6_save.sav")
NAME = re.compile(rb"([\x04-\x20])((?:S|D)_[A-Za-z]+|HUB)\x00")


def find_map(data):
    for m in NAME.finditer(data[:0x1000]):
        if m.group(1)[0] == len(m.group(2)) + 1:
            return m
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("src")
    ap.add_argument("dst", nargs="?")
    ap.add_argument("map", nargs="?")
    ap.add_argument("--list", action="store_true", help="print the map the SRC save resumes in")
    a = ap.parse_args()
    data = open(os.path.join(a.src, SAVE), "rb").read()
    m = find_map(data)
    if not m:
        sys.exit(f"{a.src}: no map name in the checkpoint header")
    print(f"{a.src}: map {m.group(2).decode()} at 0x{m.start(2):X}")
    if a.list:
        return
    if not a.dst or not a.map:
        ap.error("DST and MAP are required")
    new = a.map.encode()
    if not NAME.fullmatch(bytes([len(new) + 1]) + new + b"\x00"):
        sys.exit(f"bad map name {a.map}")
    if len(new) != len(m.group(2)):
        print(f"warning: {a.map} is not {len(m.group(2))} letters long, untested", file=sys.stderr)
    if os.path.exists(a.dst):
        sys.exit(f"{a.dst} exists")
    shutil.copytree(a.src, a.dst)
    lock = os.path.join(os.path.dirname(os.path.join(a.dst, SAVE)), "sc6_lock.sav")
    if os.path.exists(lock):
        os.remove(lock)  # a leftover lock makes the boot treat the save as interrupted
    out = data[:m.start(1)] + bytes([len(new) + 1]) + new + data[m.end(2):]
    open(os.path.join(a.dst, SAVE), "wb").write(out)
    print(f"{a.dst}: map {a.map}")


if __name__ == "__main__":
    main()
