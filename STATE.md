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

- tools/ps3_fingerprints.py: PS3 names + string anchors -> out/ps3_fingerprints.json (62,096 named PS3 functions,
  20,276 named with strings; reads G:\Project Blacklist read only, ~20 s).
- tools/name_transfer.py IMAGE generated/ppc_func_mapping.cpp: lis/addi string refs per 360 function, matched to
  PS3 functions by rare shared strings -> out/ps3_names.json. Test on Conviction (different game, same engine):
  2,692 named, spot check sane (GetPrivateStaticClass by class string, Havok, Scaleform). Expect far more on
  Blacklist 360 itself. Then wire the names into the runtime's crash/profiler symbolizer.
- tools/disc_merge.py DISC1 DISC2 --out assets/game: XDVDFS image or folder each; case-insensitive merge, clashes
  set aside + reported, lists every .xex. Tested on the Conviction ISO (dry run) + folders.

- PERF KIT (docs/PERF.md): runtime/include/perf.h markers + Tracy v0.11.1 (cmake -DBL_TRACY=ON), zones guest wait /
  cp tick / present / shader compile / file read / xma decode; tools/bench.sh NAME SECS (run + capture + report),
  tools/perf_report.py (fps, 1%/0.1% lows, p50-p99, hitches with causes, --compare), tools/guest_names.py.
  Tracy tools built: external/tracy/{capture,csvexport}/build (scratch/build_tracy_tools.bat). Test bed
  runtime/build_conv = this runtime + G:/Project Zero/generated (BL_GENERATED), run with LOCALAPPDATA=scratch/la
  (keeps the user's real TCSCC saves untouched): 29.8 fps, 1% low 15.5, 16.6M guest waits (mean 50 us).

## Plan (once dumps are in)
1. Find the executable(s): which disc holds default.xex, what disc 2 holds (install content vs play disc),
   how the game asks for the disc swap (xam/xboxkrnl imports, content mount calls).
2. Merge both discs into one game folder; stub the disc check so no swap is ever needed.
3. XEX dump/decrypt, XenonRecomp config, first lift, boot to first frame (reuse Project Zero runtime pieces).
4. Then breadth first: menus, every mission loading, fix blockers; small visual bugs parked.
