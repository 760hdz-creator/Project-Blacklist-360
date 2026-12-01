# Project Blacklist 360 - STATE

Tom Clancy's Splinter Cell: Blacklist (Xbox 360) static recomp to native Windows x64. Started 2026-12-01.
Sister project: G:\Project Blacklist (PS3 version, PAUSED 2026-12-01; its STATE.md top block says how to resume).
Toolchain: same as G:\Project Zero (Conviction 360): XenonRecomp + XenosRecomp + forked HLE runtime
(G:\Project Zero CLAUDE.md section 4 and its tools/ are the reference).

## Waiting on the user
Game dumps (user dumps them later on 2026-12-01). Drop them here, nothing in assets/ is ever committed:
- assets/disc1/  extracted disc 1 (ISO or files)
- assets/disc2/  extracted disc 2 (ISO or files)
- assets/tu/     title update, if any

## Done before dumps (2026-12-01 evening)
- Copied from G:\Project Zero @09fda70 (read only): runtime/ (tracked files), tools/, config/pz_*.toml
  (templates, Conviction values), external/ (XenonRecomp built, XenosRecomp, UnleashedRecomp, SDL, ffmpeg, ...;
  git-ignored). runtime/CMakeLists: exe now "blacklist", pz_trace.cpp (Conviction guest hooks) not built,
  fov.cpp kept (overlay) but its GNames address is Conviction's. module.cpp image base/size/entry = Conviction
  values, marked TODO: set from the Blacklist XEX header.

## Plan (once dumps are in)
1. Find the executable(s): which disc holds default.xex, what disc 2 holds (install content vs play disc),
   how the game asks for the disc swap (xam/xboxkrnl imports, content mount calls).
2. Merge both discs into one game folder; stub the disc check so no swap is ever needed.
3. XEX dump/decrypt, XenonRecomp config, first lift, boot to first frame (reuse Project Zero runtime pieces).
4. Then breadth first: menus, every mission loading, fix blockers; small visual bugs parked.
