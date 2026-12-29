# Project Blacklist 360 - STATE

Tom Clancy's Splinter Cell: Blacklist (Xbox 360) static recomp to native Windows x64. Started 2026-12-01.
Sister project: G:\Project Blacklist (PS3 version, PAUSED 2026-12-01; its STATE.md top block says how to resume).
Toolchain: same as G:\Project Zero (Conviction 360): XenonRecomp + XenosRecomp + forked HLE runtime
(G:\Project Zero CLAUDE.md section 4 and its tools/ are the reference).

## 2026-12-28: OPEN ISSUES (GitHub #2, #5, #6, forge #1) - committed locally, NOT pushed or released
- Forge #1 "dark green screen": FIXED (ee6ec84 + follow-up). The title frees a video's YUV planes right after its last frame
  and allocates the next video's at the same address; our allocator cleared the block while the renderer still had
  that last frame to draw. Zero planes = RGB 0 135 0. Not a fence bug (also with SCDA_CP_FENCES=0
  SCDA_LATE_QUERIES=0). Repro: any boot, guest frames 119/239/359/509 (the logo videos). Fix: main.cpp
  WaitForFreedPhysical: a block freed in the last 3 swaps is cleared only after the renderer finished the closed
  frames (max ~550 ms; 5-25 ms at a video change, up to ~150 ms while a level loads). boot1002, 1004: 0 green frames, boot1003
  (SCDA_NO_REUSE_WAIT=1): 4. SCDA_WATCH_GREEN=1 logs + dumps green frames. The reporter saw it "while playing":
  only the logo videos were reproduced, so ask them to confirm.
- GitHub #5: Spanish FIXED (2e60acc, language.cpp): the save's language bytes won over the setting; loc-*.umd files on
  the disc decide what F1 lists. Verified in menus (boot943), not in a mission. Portuguese/Czech/Hungarian: that
  disc has another xex (launcher checks BL_EXPECTED_IMAGE), needs its own recompile. Do not loosen the hash check.
- GitHub #2 (32:9): already works with Ultrawide=1 (boot942, 2560x720): world Hor+, HUD stretched 2x.
- GitHub #6 (light patches move with the camera): NOT REPRODUCED. Filed 2026-12-20, a day after v0.1.4; version unknown.
  Current vs old fences/queries look the same on S_CHE S_NOU S_CON S_DET S_BLO S_PAL S_FRE S_AIR (boot950-965); S_QOD was black.
  The shots show a 4E side mission (hack / capture, 1/3).
  Also normal: Pakistani Embassy (D_Sanaa, one still view, boot999). S_BAD opens in the drone sequence. Next: get the
  mission name, version, log and settings from the reporter, then compare with SCDA_LATE_QUERIES=0 / SCDA_CP_FENCES=0 there.
- Side mission from boot in ~8500 frames: save scratch/saves/hub_4e + scratch/route_hub_ye.txt (RETURN TO PALADIN, SMI,
  4E filter, stick to Yemen, briefing, B = launch). UK (Hawkins Seafort): stick LX=-0.9:32 LY=0.9:28. The travel_trace.cpp
  hooks are Conviction's and never fire in Blacklist. Two games at once ran the PC out of memory (4.9 GB each): run one.
- Test notes: SCDA_SETTINGS=<ini> is REQUIRED in test runs, else the user's settings (primary monitor) are used.
  save_map.py cannot make D_* saves (name length moves every offset). SMI map: scratch/route_smi.txt.

## 2026-12-21: RAW MOUSE AIM (direct camera rotation, no stick cap) - RELEASED v0.1.5 2026-12-21 (user hand-tested: "it works")
User request: "mouse and keyboard like the PC shooters" (reference: xenia-canary-mousehook, which writes each
game's camera rotation; it has no Splinter Cell hook). The old path was stick emulation capped at ~1.6 deg/frame.
- How the camera works (sub_82BB25D8, r3 = camera, once per game frame): camera+108/112/116 = view pitch/yaw/roll
  (int rotator, 65536 per turn); camera+44 = root of a camera-mode tree, each mode's vf116(r4 -> stick yaw axis
  float = camera+1136, r5 -> pitch axis = camera+1140, r6 -> rotation) writes the rotation, then the view is eased
  toward it. Modes by vtable: 8215C8D8 blend [vf116 sub_82B70270] children at +692/+696 (both asked every frame);
  8215EB70 third person [sub_82B6E548]: rotation = Sam's facing base at +700/+704 + offset +804 pitch/+808 yaw
  (+816.., +828.. two more copies), offset clamped to float degree limits yaw +180/+184 (-180..180), pitch
  +196/+204 (-85..70); 8215F090 aim / LT [sub_82B5A9D8] adds dt x axis x rate onto the rotation it is given = the
  view rotation is its state. The stick axes are also read by many other systems (sub_82B9EE98 and callees, from
  sub_82BCB880): Sam turns with the camera and the orbit follows only when the STICK moves.
- mouse_aim.cpp: DirectAimTick (pre-hook on sub_82BB25D8) adds the mouse counts since the last tick to every
  third-person mode's offset (all 3 copies; yaw wrapped into -180..180 so a fast flick never hits the clamp,
  pitch within the mode's limits) and to the view +108/+112 (aim mode). Tree with any other mode = plain stick
  path ("[aim] unknown camera mode vtable"). The mouse ALSO stays the right stick (input.cpp, unchanged mapping) so
  Sam/orbit react; hooks on sub_82B6E548 / sub_82B5A9D8 (CallWithoutMouseStick) zero the axis floats around the
  call while DirectAimStickFromMouse() (player 1's right stick of the last poll came from the mouse): the turn is
  the direct one only. A pad's stick is untouched.
  First attempt wrote only the rotation with the stick idle: the camera turned in place and Sam left the screen
  (no orbit). Writing camera+120 (saved previous rotation) did not help; feeding the stick did.
  input.cpp: DirectAimAdd/Take/Mark/Active, g_stickFromMouse; MouseTake only on seat 0 polls (a seat-1 poll would
  drop player 1's counts). Player 1's shared mouse only (not SplitKeyboards, not with seat 2 connected).
  Scale kDirectAimUnitsPerCount = 0.032 deg/count x EffectiveSensitivity (= the stick path's slow speed; 360 deg
  = 11250 counts, ~36 cm at 800 DPI, sensitivity 1).
- Setting [Input] MouseDirect (default 1): F1 Controls "Raw mouse aim", launcher INPUT & CONTROLS (ui.cpp, compile
  checked only), recomplauncher.json "mousedirect". Unit test direct_aim_is_linear_and_keeps_fractions (206 pass).
- Verified (S_FUE, SCDA_FAKE_MOUSE, [direct] trace "total/units"): units = counts x 5.825 x 4.8 (the test runs read
  the user's real settings.ini: SettingsPath uses SHGetKnownFolderPath, not the LOCALAPPDATA variable;
  MouseSensitivity=4.80 there). Third person 400/1600/4800 counts/s: final yaw = total mod 65536 exactly, no drift,
  Sam stays on screen and turns with the camera (boot925, 929, 931 window dumps), pitch stops at -85 / 70 deg.
  Aim (route_ads.txt, LT): exact to 2-3 units (boot927, 932). Pad stick still turns (SCDA_AXIS_TEST, boot930).
  Pause: no camera ticks while paused, nothing turns (boot915).
- NOT TESTED: a real mouse by hand (scripted runs ignore it; only the fake path ran), cover (no wall at the S_FUE
  spot: A only stands Sam up), ladders/pipes, tri-rotor, sniper zoom, other maps, co-op. Aim sensitivity = hip
  sensitivity in degrees per count (no FOV scaling yet).
- Probe tools kept (env only): SCDA_POKE_FILE=<file> (re-read when changed; "p addr delta" int add, "f addr delta"
  float add, "d addr n" log words, "w/g addr" watch int/float every 10 frames, "h addr [hits]" hardware write
  watch armed mid-run (profiler.cpp WatchArm; SCDA_WATCH_READS=1 at start = read watches), "a 40000000 x" right-X
  axis x for 30 frames), SCDA_POKE=frame:addr:delta, SCDA_TRACE_DIRECT=1. Heap addresses differ per run: find
  them in the same run (SCDA_DUMP_RAM, then scratch/aim_tools: yawscan.py (fields changed by a known turn),
  camstruct.py, trip.py, ptrpath.py, back.py, ctx.py, diffdump.py).

## 2026-12-19: v0.1.3 FLICKER (tester report 218076: "whole world is flickering") - FIXED, RELEASED v0.1.4 2026-12-19
Log: Downloads\project-blacklist-360-report-218076-blacklist.log (RTX 3070, Scale 2, V-Sync off, HUB, 40 s).
- Repro: m1_start + route_m1, cap off, any Scale or cap: consecutive frames flip dark/bright (mean luma 26 <-> 77,
  period ~5 frames; out/shots801, 804). One light dropped out of the title's light list in the bright frames.
- ROOT CAUSE: CpFenceMode 2 wrote EVERY fence at parse time. The title reads the l3d visibility bytes (PS
  memexport, objects AND lights) behind a fence; the renderer wrote them back later (FlushPsExport), so the title
  read them stale / half updated. v0.1.3 also drew 1/3 fewer draws (1256 vs 1900): part of its "x2" was that bug.
  (SCDA_LATE_QUERIES=0 hid it: the blocking query wait synced the renderer once per frame.)
- FIX: the first fence behind a memory export draw stays with the renderer (Fence::exported, ExportFences,
  FenceOrder in frame_queue.h; kOpEventWriteShd in command_processor.cpp hands the open frame over at once).
  Fences after it are queued until it is written; a queued fence the CP has since overtaken is not stored.
  ExecuteFence does not wait for host queries in mode 2. SCDA_EXPORT_FENCES=0 = v0.1.3 behaviour.
- Checked: boot812/813 (Scale 1) and boot816 (Scale 2): 32-48 consecutive frames at 6000 and 9000 steady;
  205 unit tests pass. Speed (frames 6000-12000 by [frame] time, Scale 1, cap off): v0.1.3 122 fps (broken),
  fix 74 fps, v0.1.2 57.6. ~5 partial frames per guest frame (one per export window).
- Trace added: SCDA_TRACE_LATEQ=<first>,<last> logs every query wait answer in those guest frames.
- NOT done: Tracy bench (tracy-capture did not connect, perf_ab fix1 has no report), other maps, HUB, 4K Scale 3
  number. The release exe (Tracy off, update check on) was not run before publishing. Idea for the lost speed: the title waits ~5x per frame for the export fences.

## 2026-12-18: SPEED x2 (parse-time fences + late occlusion counts) - RELEASED v0.1.3 2026-12-18
Bench: `sh scratch/perf_ab.sh NAME [ENV=VALUE...]` (m1 market, Scale 1, cap off, 60 s after 150 s, Tracy).
- Results (out/perf/ab_*.txt): old default 57.6 fps (1% low 46.8); SCDA_LATE_QUERIES=1 alone 62.1;
  SCDA_CP_FENCES=2 alone 46.3 (worse: every query wait then hands over a partial frame); both 117.7;
  both + swap pacing (new default, ab_final) 124.9 fps, 1% low 103.6, p50 8.07 ms. User settings (4K, Scale 3)
  about 48 -> 75 fps (boot724/725, frames per second of wall time).
- Now DEFAULT: (1) CpFenceMode() = 2 (frame_queue.h): the command processor writes fences at parse time, the
  title no longer waits ~210x per frame for the renderer. SCDA_CP_FENCES=0 = old. (2) Late query counts
  (fence_trace.cpp LateQueryWait): the blocking query wait polls once, then answers with the newest REAL host
  count for the query object's block. SCDA_LATE_QUERIES=0 = old. SCDA_TRACE_LATE=1 logs the split.
- Finding: a query object reissues into the SAME 64-byte block every frame, so a host count that lands after
  the next begin is an "older generation" and never reaches the block. The old SCDA_LATE_QUERIES experiment
  therefore kept its first count for ever ("last count kept" 100%). Fix: RecordOcclusionCount /
  LatestOcclusionCount (frame_queue.h), a host-side table per block written in PollQueries; ~7% of answers are
  "visible", so counts are real. No goggle glow (the FAKE_OCCLUSION bug) in boot725 frames 6000-9000.
- Finding: without fence waits the title outran the renderer: 835 of 4200 frames dropped unshown (boot721).
  Fix: VdSwap waits (max 100 ms) until the renderer took every finished frame (FrameQueue::WaitForRenderer;
  SCDA_NO_SWAP_PACE=1 = off). Dropped 835 -> 2.
- Frame caps hold (boot7430/7460): default 30 fps, FrameRate=60 gives 60.0. Release builds: configure
  -DBL_TRACY=OFF first (the dev cache has it ON; build_release.bat does not change it).
- Checked: unit tests pass; m1 frames 3000-9000 match the old mode apart from animation timing; S_AIR, S_BLO,
  S_DET (boot726-728) reach frame 6000, 0 fatals, frames look right. boot729-739 (S_AFB S_CHE S_CON S_FRE S_FUE S_NOU S_PAL S_QOD: 0 fatals, frames right, goggle glow correct; S_AFB and the D_Amman/D_Kigali/D_Yacht saves only show the Andersen briefing video with route_m1, at ~238 fps where it was 60). NOT checked: S_KOB, S_BAD (no saves), co-op maps in play, split
  screen, vsync on, the user's own play session. Known trade: occlusion answers are 1-2 frames late (objects
  that turn into view may show a frame late).

## 2026-12-18: SPLIT SCREEN (two seats; two keyboards + mice) - RELEASED v0.1.3 2026-12-18
User request: a player wants two keyboards for split screen; "detect which pad goes to what player".
- Before: XamInput* answered user 0 only -> the co-op LOCAL LOBBY waited for player 2 for ever.
- players.h/.cpp PlayerSeats (kPlayers 2): a device takes a seat on first use. Shared keyboard (default): all
  keyboards + mice = player 1 with the first pad used, second pad used = player 2. [Input] SplitKeyboards=1
  (F1 > Controls > Split screen, launcher INPUT & CONTROLS): each keyboard is a player like a pad; a mouse joins
  the keyboard player without a mouse who pressed a key last (click, wheel or 300 counts). Reset / Swap buttons.
- pad.cpp: PadList = XInput 0-3 (empty slots probed once a second) + SDL pads XInput does not show
  (PadSkipXInputDuplicates). An SDL pad repeating an XInput pad (DS4Windows without hide) is not seated
  (PadMirrors, 60 ms). PadGetState = first pad (F1 menu nav). Vibration goes to the seat's pad.
- host_window.cpp: Raw Input for keyboard AND mouse always registered (no RIDEV_NOLEGACY); InputRawKey /
  InputRawMouse per hDevice. F1 menu swallows WM_INPUT -> InputRawClear when it opens and on WM_KILLFOCUS.
- Player 2's seat opens only after ProfileSignedIn() (the title plays as the profile of the pad that pressed
  START; that must be seat 0).
- Game facts: user 1 polled at the title (frames ~518-853) and from the co-op lobby on. Lobby join = A on
  pad 1, joins as "GUEST": NO sign-in asked (XamShowSigninUI not called; SignInPlayer2 + "Player 2" profile are
  there for sub_8271E818's sign-in path but never ran). Player 2 profile settings are not stored.
- TEST ROUTE (5 min to the lobby, ~8 min in mission): scratch/route_coop11.txt from m1_start: abort mission ->
  Paladin, 4400:A SMI, RB x2 = filter 4E MISSIONS, 5100:LX=1:36 = cursor on SMUGGLERS COMPOUND (coop only),
  A, A (tutorial box), A START BRIEFING, A A skip, 6200:A LAUNCH, 6400:A SPLIT-SCREEN, lobby; 7000:UP 7100:A
  = LAUNCH MISSION (a further A stops the countdown). Player 2: SCDA_AUTOPRESS2="6700:A,9500:LY=1:20000".
  boot712: D_Kargil loads, vertical split at frame 10000, Briggs walks with player 2's stick (out/shots712).
  Lobby frames run fast (~25000 frames in 365 s).
- NOT TESTED: real second keyboard / mouse (Raw Input path), real two pads, DS4 mirror. Launcher ui.cpp
  change not compiled (tools/launcher/build.bat). Prompts and linear aim follow player 1 only.

## 2026-12-07 ~11 PM: TESTER REPORT on v0.1.1 (log: G:\Project Delta\project-blacklist-360-report-189457-blacklist.log)
Report: tri-rotor parts very dark; "4th mission: the initial screen burned into the tri-rotor camera, hard to
progress"; audio stutter in cutscenes; shader issues in cutscenes. 4 h log (HUB -> S_CON -> S_NOU), no crash.
- Mission numbering: briefing videos 05_* -> S_CON, 06_* -> S_NOU; "4th mission" is most likely S_NOU. Their log
  opens SE_Trirotor_Transition.bik in S_NOU ~20 min in (scripted tri-rotor part), then a checkpoint save.
- TRI-ROTOR REPRO (gadget): saves scratch/saves/map_S_CON_tri / map_S_NOU_tri = GI_Sticky_Camera replaced by
  "\x11GI_Quadrocopter\0\0" (same length; a 1-byte shorter string breaks the save -> new game). Routes
  scratch/route_tri4.txt (S_CON) / route_tri5.txt (S_NOU): hold LEFT = gadget wheel, stick up-right = tri-rotor,
  LB deploys. boot615/616 (S_CON), 617/618 (S_NOU). Capture scratch/cap330 (S_CON Scale 1, frame 5000).
  Tri-rotor look = the tonemap pass 5ae7f71f itself (black and white + grain, s2 128x128 noise), then two extra
  passes ps a2ea4fe3 / fa34bab8 (radial blur, s1 1x720 k_8 scanlines) before FXAA. Sky / far scene near black;
  S_NOU at night almost all black. NO reference yet: do not touch the tonemap until compared with real footage.
  D-pad up (vision modes) does nothing in the drone. No burn-in seen with the gadget, no stale texture
  (SCDA_TRACE_STALE clean). The burn-in is likely the scripted S_NOU part (transition video / its overlay).
- RELEASED v0.1.2 2026-12-07 ~11:40 PM (shader wait + audio log) on forge, GitLab, GitHub.
- BLOCKED ON: the tester's save folder (%LOCALAPPDATA%\BlacklistRecomp\content\00000001) = checkpoint at the
  S_NOU tri-rotor part, + which cutscene / a screenshot for the shader issue. Asked the user 2026-12-07.
- SHADERS (likely the cutscene issue): a fresh shader cache skips every draw whose shader is still compiling
  (async). Cold S_NOU run (scratch/saves/map_S_NOU_cold = save without shadercache, SCDA_TRACE_SKIP=1): 100 shader
  pairs skipped after frame 2500 (boot619). Now the frame waits up to SCDA_SHADER_WAIT_MS (default 100) for its new
  shaders (WaitShadersPending) and 8 compile threads (was 4): 56 (boot623); 50 ms -> 85, 250 ms -> 28 (250 ms
  hitches at level start, boot621). 0 = old behaviour.
- AUDIO: new periodic line "[audio] last 30 s: N underruns, N dropped frames, N late ticks (worst X ms)" (only when
  non-zero). SCDA_DUMP_AUDIO is written before the XAudio2 queue: it cannot show an output stutter. Our runs: 0
  underruns / 0 drops, 1-3 late ticks (<= 24 ms). The pump is QPC-paced with no prebuffer (queue grows only after
  a stall, kMaxQueued 16 drops): device-paced pump with a 4-6 buffer target is the fix candidate once a tester log
  shows underruns or drops.
- Not reported, seen in their log: private bytes 4 -> 18 GB over 4 h (+4.3 GB between 12656 s and 13163 s,
  level changes), working set flat ~1.4 GB. Our 6-min runs are flat (~8 GB). Leak on level transitions? Check.
- Their [hitch] lines say "shaders compiled 63" on every hitch from frame 137k on: a cumulative counter, not
  per frame (readers: do not read it as 63 compiles in that frame).

## NEXT (user requests, 2026-12-05 ~4 PM)
1. README REFRESH DONE (c19ea47, pushed): tools/readme_shots.py + spec out/rs/final_cmp.json / gallery.json
   (sources: out/shots515 = route_ab Scale 4 run on the fixed build, readme_settings.ini; out/readme32x replays).
   Homepage card (forge-infra 324153b, Playable + new image) deployed by the user (wrangler) and pushed.
2. MOUSE AIM: linear camera curves DONE (~9 PM block). Build-up FIXED 2026-12-06 (Camera_InputAccel). Open: top speed cap.
2a. DONE (~6 PM block): mouse DPI + Effects (shadows, bloom, DOF, haze). Not possible yet: LOD, motion blur (none
   found), AO, dust (shares the HUD sprite shader).
2b. MOUSE IN GAME MENUS (native hover + click + cursor): see MENU MOUSE notes below.
3. Ask the user to test RECOMP SETTINGS pad navigation (installed 12:57 PM local build).

## 2026-12-06 ~11 AM: ADD TO STEAM + LAUNCHER CONTROLLER NAV (RELEASED v0.1.1 2026-12-06 ~12 PM on forge, GitLab, GitHub: tag at 474f292)
- runtime/include/steam_shortcut.h: copied from Project Nexus (G:/Project M/runtime/launcher/steam_shortcut.h) +
  steamsc::AddBlacklist(dir): shortcut "Splinter Cell: Blacklist Recomp" to dir/launcher.exe, else blacklist.exe
  (RecompLauncher / portable). Closes Steam (steam -shutdown, up to 30 s), writes userdata/*/config/shortcuts.vdf,
  restarts Steam. Buttons: F1 > Update (SteamSection, also when RecompLauncher-managed) and launcher INPUT &
  CONTROLS, later moved to the launcher FRONT: header pill (was "SMI UPLINK: READY"; UPDATE vX AVAILABLE
  still wins) or, when the header has no room, a button at the globe stage bottom right. No grid art yet (none in the repo). NOT tested against the user's Steam (it would close their Steam).
- Launcher controllers: SDL3-static (runtime/build/SDL) linked in tools/launcher/build.bat, imgui win32 gamepad
  compiled out (IMGUI_IMPL_WIN32_DISABLE_GAMEPAD), PadsFeed maps like imgui_impl_sdl3 (only while the launcher is
  the foreground window), NavEnableGamepad, InvisibleButtons with ImGuiButtonFlags_EnableNav (slots, header
  buttons, back, uplink), ##panel NavFlattened, B/Circle = back to map, focus starts on LAUNCH GAME, pads released
  (SDL_Quit) before core::Play. Launcher also got the Linear stick turning combo. Needs a real-pad test.
- build.bat run: dist/BlacklistRecomp-Setup-0.1.0.exe + zip rebuilt locally (VERSION still 0.1.0).

## 2026-12-06 ~10 AM: INPUT LATENCY MEASURED (user: "input delay, controllers too")
- SCDA_TRACE_LATENCY=1 (new): first XamInputGetState of each guest frame -> VdSwap packet dwords 3-8 -> Frame::inputQpc
  / swapWaitQpc / swapQpc / endQpc; renderer logs every 120 frames: poll->present, poll->shown (DXGI frame stats;
  unreliable with tearing / VSync off), split game / pacing / cp / render.
- User settings (Scale 3, FrameRate 120, VSync 0, fullscreen), m1 market (boot602-604): game 22 ms (~45 fps, cap not
  reached), VdSwap pacing 0, CP 0.6, render 5, Present->screen ~6 ms fullscreen (independent flip) / ~9 windowed.
  Frame queue + swap pacing add ~nothing at these settings.
- Step test (boot605, map_S_FUE, SCDA_AXIS_TEST=1.0,6500,6560 + SCDA_TRACE_YAW + window dumps): yaw moves at poll
  frame 6501, image turns at frame 6502 = 2 guest frames poll -> picture (UE3 game thread one frame ahead of render).
  Total ~2 x frame time + ~10 ms: ~40-55 ms. Console 30 fps would be ~100 ms+.
- What likely FEELS like delay on the stick: the engine's turn build-up. Yaw deltas per frame after the step:
  2.8, 5.5, 8.7, 12.2, 12.6 deg -> ~4 frames to full speed (Camera_*Accel_* curves, mouse_aim.cpp restores the
  console curves for pads). Option: a "linear stick / no turn acceleration" setting for pads.
- Tearing presents (DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING + DXGI_PRESENT_ALLOW_TEARING when VSync off; SCDA_NO_TEARING=1
  = old path): no measurable change fullscreen (boot603 vs 604, within run noise). Kept: standard VSync-off behavior.
- Mouse: MouseWindow kWindow 33 ms box sum (~17 ms avg age) left as is (aim tuning).
- TURN BUILD-UP FOUND + FIXED (~11 AM): curves Camera_InputAccel / Camera_InputAccel_ADS (0 -> 1 over time held,
  27/30 samples) sit further down the same heap table (entries 10/11 after Merc_MoveSpeed_*). mouse_aim.cpp now finds
  them by name and flattens them with the other curves. New [Input] StickLinear (default 0; F1 Controls + launcher):
  the linear curves for controllers too. boot607 (StickLinear=1): full stick turns 11.6 deg on the first frame
  (console 2.8/5.5/8.7/12.2). MouseLinear gets the same fix (the old "~0.07 deg/frame^2 build-up").
  The old YawSmoother suspect was wrong: sub_82EC1548 registers UEAISystemicScriptAction_TurnOnSpot, and
  YawSmoother/PitchSmoother (sub_828DFF80) belong to an animation look-at struct (fPitchMax/fYawRatio...).
- Naming: window title (debug stats) said "Double Agent"; log renamed scda.log -> blacklist.log (main.cpp,
  launcher ui/core, recomplauncher.json help).

## 2026-12-05 ~9:30 PM: RELEASE v0.1.0 (first public)
- tools/launcher/build.bat zipped with Git's GNU tar (on PATH from Git Bash) -> a tar under the .zip name: now
  %SystemRoot%\System32\tar.exe. RecompLauncher rules (recomplauncher.com/sdk-files/guide.md): manifest at the zip
  root, "repo" set, no self-update when RECOMPLAUNCHER=1 (updater::ManagedByRecompLauncher: no startup check, no
  Install, F1 Update tab says so), new settings in recomplauncher.json (shadows, bloom slider, DOF, haze, sensitivity
  slider, DPI, linear aim). Slider "format" is what gets written to the ini (no "%%").
- RELEASED v0.1.0 on forge, GitLab, GitHub (assets 33 MB). Forge (Cloudflare) and GitLab reject uploads >100 MB:
  build.bat LZMS-packs blacklist.exe/xex_dump.exe (pack.cpp, cabinet.dll), core.cpp WriteResource unpacks (sha256 checked).
  Tag v0.1.0 points at 4285a78 (packing commit 88ae6b8 came after; tag not moved, would need a force push).

## 2026-12-05 ~9 PM: LINEAR MOUSE AIM ([Input] MouseLinear, default on)
- The aim feel comes from named camera tuning curves in a heap table (runtime/src/mouse_aim.cpp header has the
  layout): Camera_{Yaw,Pitch}Speed_{Default,FPS} (deflection -> speed, convex: 0.5 -> 5 %) and *Accel_* (ramp).
  Found via guest-RAM string search (out/shots557 dumps). mouse_aim.cpp finds the table on a background thread,
  writes linear speed / flat accel samples while the keyboard/mouse is the last input, restores the originals for
  pads. Verified: slow fake mouse (100 counts/s, 2 s) turns ~15 deg linear vs ~1 deg console (out/shots582/583).
- Still in the engine: top speed ~1.6 deg/frame and a ~0.07 deg/frame^2 build-up (not in the curves: axis > 1,
  sample scale, entry floats +0x44/+0x48 and accel samples change nothing). Suspect native FFloatSmoother
  "YawSmoother"/"PitchSmoother" (class registered by sub_82EC1548 -> sub_82747FE0). Next step for uncapped flicks.
- Test aids: SCDA_AXIS_TEST=x,first,last (fixed right-X), SCDA_TRACE_YAW=1 (yaw from client-0x124 matrix; only in
  some runs), SCDA_TRACE_AIM=1 (+ curve search log). Free-gameplay test spot: save map_S_FUE, idle from frame 6000
  (route_m1.txt). The m1 market (frames 3000-3200) is a forced walk: camera tests there are misleading.
  SCDA_SETTINGS runs need [Display] Scale=3 and a longer timeout (330 s) to reach frame 6000.
- Reviews: ChatGPT (chatgpt.com in Chrome) + Gemini (MCP, then gemini.google.com in Chrome) 2026-12-05.

## 2026-12-05 ~6 PM: MOUSE DPI + GRAPHICS EFFECTS (F1 Graphics > Effects)
- [Input] MouseDPI (default 800; sensitivity x 800 / DPI, InputSettings::EffectiveSensitivity), Controls tab combo.
- [Display] Bloom=0..200 (bright pass ps ba78c0c5 output x pct, shader patch), DepthOfField (ps c4f316a8 returns its
  sharp s4 input), Haze (skip ps ed91b45d: fog/haze layer), ShadowQuality=Low|Medium|High (TargetScale caps the
  pitch-880 shadow map at 1x / 2x; read once at start). Bits travel in g_SharedPad (SharedConstants::ucpPad):
  0-7 bloom %, 8 DOF off. Patched shaders cache as v32p2. Presets: Low = shadows Low + haze off.
- Pass map (cap320 frame 3000 / cap323 4500): shadow map 880x880 draws ~1579-1735 + mask f32f81e4; deferred lights
  1761-1883; sky 3c816d6d; haze ed91b45d (47% of pixels); luminance 1990-2012; bloom ba78c0c5 + 150x90 blurs
  (a1a55d10, 97235ce9: skipping those changed nothing); tonemap 5ae7f71f (its b129 bloom term had no effect, b130 =
  grain, off in both scenes); game FXAA 0e8aff4b; HUD sprites 95473a32 + vs 63d1825d (= the dust motes too: no
  dust switch). No motion blur pass seen. LOD is the game's own (not exposed).
- Verified: replay_check defaults 0.000% on all 5 scenes; scratch/fx_off.ini replays (out/fxoff323, fxoff325).

## 2026-12-05 ~5 PM: RAW MOUSE AIM - PARKED (time-boxed, not converged)
- Path: pad poll sub_82522E38 -> sub_8288B650(r4 client, r5 key, f1 value) -> sub_827E4498 -> binding text
  client+(key+61)*12 ("Axis aTurn DeadZone=0.0" key 226, "Axis aLookUp DeadZone=0.0" key 233, aStrafe 224,
  aForward 225) exec'd via client vtable +176 = sub_82773A60 (string command exec, then script VM sub_82746928).
- runtime/src/mouse_aim.cpp + input.cpp MouseToAxis/MouseAimAxis: SCDA_MOUSE_RAW=1 sends the unclamped mouse value
  (13.7 vs stick 1.0 seen with SCDA_TRACE_AIM). Result: SAME turn as 1.0 (boot536 vs boot537 frames 3140) -> the cap
  is after aTurn, likely UnrealScript (controller / camera rotation rate). Off by default.
- Failed: cross-run RAM scans (heap moves per run; yaw rotator copies ~111127 +140/frame at 800 counts/s in boot531,
  but deltas alias), pre-armed hardware watches (heap moves), in-hook heap scan around the aTurn copy (scan stalls
  the game, values inflate). Next try: a runtime-armable watch (re-arm Dr0-3 on all threads mid-run) on the aTurn
  copy found in-run, to reach the script/native code reading aTurn; or find the yaw field via the camera view
  matrix (renderer VS constants c8-c11) instead of the heap.
- Watch out: SCDA_FAKE_MOUSE counts scale with wall dt; hitches inflate them.

## 2026-12-05 ~3:40 PM: FACE BLEED BLOCKS REMOVED + PROMPTS DEFAULT
- User: blocky face-coloured patches beside Sam's face (cmp_halo new side, cap325 48750 Scale 4). Console look
  (same at Scale 1). Probe overrides (scratch/ovrA-F): s1 (far-blur layer, 300x180) carries it; depth (s3) is
  saturated far-blur 1.0 everywhere and s5 is ~0 there, so neither separates face/background. Fix: HLSL patch
  in shader_compiler.cpp CompileTranslated (PatchHlsl, ps c4f316a8): s1 fetched as 4x4 tent taps, taps much
  brighter than the sharp pixel (s4 -> r3) get weight exp(-3 * over / (lp + 0.02)). Cache name v32p1.
  SCDA_DOF_BLEED=1 = game composite. Lamp glow unchanged. replay_check: only prompt icons changed -> baseline
  re-made (2026-12-05 3:45 PM, blacklist_mm.exe).
- Prompts: Auto before any input = pad's style, Xbox with none (was keyboard). 756973d.
- runtime/build/blacklist.exe was locked by a running game (started 1:41 PM): test builds linked as
  blacklist_mm.exe via scratch/link_mm.cmd; tools/replay_check.py takes SCDA_TEST_EXE. Run ninja when it exits.
- NEXT added (user, Reddit): "mouse deceleration of the original PC release" = fast flicks turn less. Ours is
  stick emulation (capped at the max stick turn rate) -> same complaint. Plan: raw mouse -> camera yaw/pitch
  directly (camera controller hook), 1:1, no cap/smoothing. Do before menu mouse.
- menu_mouse.cpp (WIP, SCDA_TRACE_MENU=1 logs list item widgets; boot530 log) not committed yet.

## 2026-12-05 ~6 PM: CHARACTER HALO FIXED (TargetScale native pitch 320)
- Symptom at Scale > 1 only: hard ghost outline ~4 guest px beside faces/heads in DOF close-ups (route_ab 48750
  Sam, boot514 window dump). Scale 1 = soft console DOF bleed (authentic).
- Cause: DOF chain (draws ~553-586: 1200->600->300x180 downsample, 4x4 min-depth CoC ps ceb2adb1, blurs,
  composite ps c4f316a8) runs on 300x180 buffers (pitch 320). Scaled, the blur's sparse taps (a quarter texel
  apart) read sharp shifted copies -> outline. Fix: pitch <= 320 stays native (DOF + luminance buffers); G-buffer
  is pitch 640 and stays scaled. SCDA_NATIVE_PITCH=160 = old.
- Test bench: cap325 (Scale 1 capture) replays at Scale 4 without host state and shows the bug (out/np_cmp.png).
  cap329 = Scale 4 capture of 46941-46970 (Grim, little DOF).
- replay_check: tools/replay_scenes.txt now uses scratch/scale4.ini ([Display] Scale=4) - the default scale is 3
  now and the captures are Scale 4 (every scene was 100% different with "-"). With the fix: m1 0.000%, others
  <= 0.17% (same as before the fix, pre-existing drift; baseline not re-made).
- "Faint dots on the face" = dust-mote sprites (ps 95473a32, 64x64 blob texture 08DAA000) drawn after the tonemap
  with depth test off by the game: authentic, left alone.

## 2026-12-05 ~3:30 PM: PC KEY LAYOUT, SETTINGS PAGE NAV (user confirmed DLC + Uplay gear work in game)
- keybinds.cpp defaults = PC version table (user screenshot): Space/Shift/Enter A, Q B, E X, LCtrl Y, MMB LB,
  LAlt RB, RMB LT, LMB RT, C L3, R R3, Z Back, F/X d-up, U/2/wheel-down d-down, 3/wheel-up d-left, 1 d-right,
  Caps Lock Walk (now a TOGGLE in XamInputGetState, KeyboardGamepad walkOn). Unbound PC keys: B, 4..-, Tab, T/Y/V.
  Note: Ctrl+Alt (free the mouse) also presses Y + RB in game.
- overlay.cpp PageMenu: list mode (up/down d-pad, LS, arrows, W/S; A/Enter/right opens) vs panel mode (ImGui
  nav; B/Backspace back to list; B in list closes). Panel child NoNavInputs in list mode. Rendered boot513
  (prompts OK); pad navigation NOT testable in scripted runs (no pad fed to the overlay).
- User: mouse works only in the recomp menu, not the game menus (expected, native menu mouse not built yet).

## 2026-12-05 ~2:30 PM: DLC PACKAGES UNLOCKED (online_unlocks.cpp)
- Unlock ids 2000..2029 (Xbox Live pre-order / DLC packages, names via scratch/unlock_names.py sub_829CE818) forced
  on like the Uplay ids: getter 1, all stored in the svc+1124 map at the first getter call, setter forced to 1.
  boot511: "35 unlock ids stored, 0 without a map entry"; m1 normal. 2035 Passport left alone.
  SCDA_LOCK_DLC=1 = old. NOT seen on the gear screen. Paid DLC with its own data (content packages) is not
  on the discs and is not covered.

## 2026-12-05 ~2 PM: MOUSE LOOK FIXED (input.cpp MouseWindow)
- Cause: the title polls XamInputGetState 2-4 times per frame (boot508 SCDA_TRACE_INPUT); MouseTake drained the
  delta on the first poll, the rest saw 0 -> right stick flickered full/zero, no usable turning.
- Fix: MouseWindow keeps the last 1/30 s of motion; its sum -> MouseToStick on every poll. Unit test added.
  Sensitivity is now per 1/30 s (was per poll), so the same number turns more.
- Test aid: SCDA_FAKE_MOUSE=<counts/s x>,<y>,<first>,<last> (works in scripted runs). boot509 (800,0,3100,3400)
  vs boot510: camera turned ~180 deg by 3250.
- Still stick emulation: turn speed capped by the game's max stick turn rate. PC mouse axes are stripped
  from the 360 binary (no aMouseX / MouseSensitivity strings). Direct yaw injection = camera controller hook (todo).
- MENU MOUSE (user chose FULL hover + click, PC-port style cursor; NOT started beyond research):
  * Movies: names in default.img (SC6IconsXbox360.gfx, PTT_Generic.gfx, fonts_*.gfx, cover2cover_01.swf ...) but
    no FWS/CWS/GFX header and no AS2 strings (gotoAndStop, onPress, _parent) in lin_inflate output of
    dynamicflash.umd (168 MB), UMDs/menu.umd/.ass, Blacklist.umd. Movies are packed some other way (LZX?) -
    unknown whether they keep mouse handlers. CaptureMouse 0x820819EC is only an engine ini key.
  * Blacklist.umd keeps the PC input config (eActionInputType_MouseAndKeyboard, ePlatform_PC actions).
  * 2026-12-05 ~2:45 PM: guest dump at the title menu (SCDA_DUMP_GUEST=_run/guest_menu.bin,1500, newgame +
    route_menu.txt; new tools/guest_dump.py find/save): loaded movies hold textField / ExternalInterface strings but
    NO ActionScript mouse handlers (onRollOver/onPress hits are only the PC input ini + the GFx AS2 VM name
    table at 823E24A0..) and no gotoAndStop/_visible: menus are driven natively. Feeding GFx mouse events would
    do nothing -> hover + click must be native.
  * GFx loader: sub_83CA8250 reads the SWF header ("SWF File version"), sub_83CA71E8 "GFX file format expected",
    FLASHMENU 0x8226CFA0 in sub_8334F8A0, ..\datalash\gfx\ path in sub_83373AC8.
  * Next (native plan): (1) find each list menu's item objects + focused index (sub_83381508 adds items,
    sub_83423E78 activates the focused one) and the GFx calls that place items (Invoke/SetVariable/
    SetDisplayInfo) to get item rects in movie space -> screen; (2) mouse over rect -> set focus (same path
    as d-pad), click -> activate (A), right click -> B, wheel -> scroll; (3) cursor drawn in the overlay
    (own art, PC-port style) while a menu is up, hidden in gameplay. Start with title + pause menus.
  * Menu object (sub_83381508 add item): +620 item count/last id, +584 map id -> item, +608 id list;
    sub_8337CAA0 refresh -> sub_83375040 writes "textField"/"textFieldTwo"/"textFieldThree" of each item clip
    (GFx Value) and sub_83354578. Item rects: read the item clip GFx Value -> DisplayObject matrix/bounds
    (GFx internals, PPC) - next session starts here. Alternative: UI text draw rects from the renderer.

## 2026-12-05 ~1 PM: SPIDER-BOT ALPHA GEAR UNLOCKED (runtime/src/online_unlocks.cpp, was uplay_rewards.cpp)
- Mobile app ("W2G") rewards: profile = sub_8280D530(..), W2G object = profile+376 (sub_828178D0 registers
  +56/+60/+64 m_bW2GUnlocks1..3, +68 m_iAwardedW2GMoney; boot504: registration r3 44160378 = 44160200+376).
  sub_82B35C68 (inventory build): +56 -> SPHelmetSuitC (Alpha goggles), +60 SPBootsSuitL, +64 SPGlovesSuitL
  via sub_82B1EE10. Loadout label LocID_LDOUT_Locked_Mobile is only the label (sub_833F6D68).
- Fix: sub_8280D530 hook stores 1 in the three flags. Currency not added. SCDA_LOCK_MOBILE_REWARDS=1 = old.
- Unlock ids 2000..2035 = pre-order / DLC packages (names in sub_829CE818, scratch/unlock_names.py). NOT unlocked.
- NOT seen on screen. route_paladin.txt does not reach the Paladin any more: m1 pause shows only "PAUSED [ESC]"
  with no menu (boot504-506, also with SCDA_NO_NATIVE_BC=1 SCDA_DEPTH_WRITEBACK=131072 and unlocks off). Keyboard
  prompts in scripted runs; pause menu verified 12:30 AM. Unexplained, not chased. map_HUB save = new game.

## 2026-12-05 ~12 PM: UPLAY REWARDS UNLOCKED (runtime/src/uplay_rewards.cpp) + launcher README panel
- Rewards SC6REWARD01XBOX360, SC6REWARD02..04 -> index 1..4 (sub_82930C38) -> unlock ids 2030 / 2031+2032 / 2033 /
  2034 (sub_82959A68 -> sub_8294BEB0(svc, id, value)); svc = *(*(0x82012178)+20), map at svc+1124. Set only by
  sub_829AAA58 after a Uplay reply (never offline). Readers: getter sub_82961488 (item locks via key -> id
  sub_8298D030; reward notice sub_82E35690) and sub_82980088 ("Uplay Reward %d" groups, reads map bytes directly).
- Fix: getter returns 1 for 2030..2034; first getter call stores 1 in the map; setter forced to 1 for them.
  boot503: all 5 map entries found and set ("[uplay] reward unlock id N: unlocked"), m1 normal.
  NOT seen on screen: the gear/loadout list (route_ab 49500 is a 40-min run). SCDA_TRACE_UPLAY=1 logs item keys
  mapped to these ids (none during m1; expect them on the loadout). SCDA_LOCK_UPLAY_REWARDS=1 = old.
- Launcher README button (top bar) -> PanelReadme: setup steps + links. BL_LAUNCHER_PANEL=readme.

## 2026-12-05 ~11 AM: SKIP LAUNCHER moved to the launcher header (SKIP LAUNCHER: ON/OFF next to SFX, all pages);
  removed from Renderer & Video. Header buttons that would overlap the title are dropped (EDIT LABELS first).

## 2026-12-05 ~4 AM: FRAME CAP, GPU / MONITOR SETTINGS, WINDOW (user requests)
- e9ef4f4 FrameRate=120|144|240|0 (unlimited), experimental (vblank 2x cap, 1000 Hz unlimited). m1 Scale 1 unlimited
  54.8 fps = same as 60: the per-frame GPU wait is the limit, not the cap.
- fa6d32a [Display] GPU / Monitor (display_devices.h, F1 + launcher), renderer logs "[d3d11] GPU: <name>", window logs
  "[window] monitor ...". Windowed centred on the monitor's work area (test runner's STARTF_USEPOSITION still wins).
  Window not movable = mouse-look ClipCursor: Ctrl+Alt frees, click retakes, WA_CLICKACTIVE / WM_ENTERSIZEMOVE no grab.
  NOT tested live: centring and Ctrl+Alt (would open a window on the user's primary screen). F1 menu 56x40 em.
  Not released yet (VERSION 0.1.0; dist/ rebuilt locally by tools/launcher/build.bat).

## 2026-12-05 ~2:30 AM: PERFORMANCE / SMOOTHNESS PASS (user: "polish, smoother, more optimized")
- Bench: scratch/perf_run.sh NAME SAVE ROUTE DELAY SECS (fresh LOCALAPPDATA + Tracy capture + report), m1_start
  route_m1.txt 150 60 = Benghazi market. User settings copy: scratch/perf_settings60.ini (Scale 4, 60 fps, NIS);
  _s1 / _s3 = Scale 1 / 3. User's display: 4K 240 Hz on the 4080S (primary, DPI-scaled); test monitor is on the AMD iGPU.
- Results (m1 market fps avg / 1% low): Scale 1 43.4 -> 56.2 / 46.4; Scale 4 31.1/27.8 -> 33.7/30.5; Scale 3 45.2/39.4.
- a7b16a2 DEPTH WRITEBACK OFF: every depth resolve <= 512x256 did a blocking GPU readback (new staging texture +
  Map). It ran at Scale 4 too (small targets stay scale 1). Some CPU culling reads it (object visibility is the
  GPU memexport); draw-count A/B (SCDA_TRACE_PRESENT_COST, scratch/pcost_sum.py): S_BLO +4% draws without it (less CPU culling,
  conservative, nothing missing), S_CHE same; frames 6000/9000 identical. SCDA_DEPTH_WRITEBACK=131072 = old.
- 3d08bb9 NATIVE BC: DXT1/3/5/DXN uploaded as BC1/2/3/5 (ExtractBlocks, draw_state.cpp), swizzle in the shader
  (CachedTexture::nativeSwizzle -> shared.texSwizzle; DXN host (G,R,R,G)). The user's prologue hitches (136-176 ms,
  boot407 frames 29934/31773) were 123-163 ms of CPU texture decode; boot408 same route: gone. replay_check
  <= 0.54% pixels (BC rounding on specular), re-baselined. SCDA_NO_NATIVE_BC=1 = old. Fallback: non-x4 sizes,
  generated mips, prompt icons, SCDA_DUMP_TEXTURES / SCDA_MIP_CHECK.
- NOT reproduced: the user's worst hitches (out/user1: 736 ms at 11907, 663 ms at 25515, 749 ms at 36656, their
  own play). Next user log will name the cause. Open: writeback-off sweep of the other 11 maps (optional);
  async writeback (2-frame-late staging ring, DO_NOT_WAIT) as the proper fix.
- [hitch] lines now split the time: textures (count, MB, ms), shader objects, memexport wait, all draws, resolves.
  Remaining: frame 519 (boot, 130 ms, none of those categories; 22 shaders pending) - not chased.
- f41696a SCDA_GPU_TIMING=1 ([gputime] top 25 by pixel shader / resolve kind, timestamps read 3 presents late) and
  SCDA_REPLAY_LOOPS=<n>. Use: SCDA_GPU_TIMING=1 SCDA_REPLAY_LOOPS=200 sh tools/replay.sh scratch/cap320 out/gtN.
  cap320 (Scale 4): GPU 25.1 ms/frame; top: big depth resolves 2.3 ms (6/frame: pyramid + full-scale level 0),
  depth-only pass ps 22099ef3 2.2 ms (800 draws), ps 032f81e4 1.8 ms (3 fullscreen), composite cac5c8b2 0.9.
  Depth copy now only the resolve rect (was the whole 4864x2880 target 43x per frame): 26.3 -> 25.1 ms.
- Profile shape after the fixes: Scale 4 is GPU-bound (~76% busy, 25 ms GPU/frame); the rest is the guest main
  thread waiting on GPU results (GetData sub_82548FD8, BlockOnFence sub_8253F018 / sub_82536EC8, memexport flush
  before every fence). Ideas not done: big-depth-resolve pyramid only over the rect; one-frame-late occlusion.

## 2026-12-05 ~12:30 AM: PAUSE MENU RECOMP SETTINGS + QUIT GAME (runtime/src/pause_menu.cpp) - done, verified
- Builders: sub_833B54D0 Paladin pause, sub_833B58E8 mission pause. Item = sub_83381508(menu, UTF-16BE text,
  int* id, 13); id table 0x82277AE0 (ints 0..35; SETTINGS 1, UPLAY 4, QUIT TO TITLE 9). Other builders with
  SETTINGS (sub_833B5690, sub_833A5880, sub_833A55D8, sub_833A5738: no QUIT TO TITLE, maybe co-op/online) are
  NOT hooked yet.
- Activation: sub_83423E78 reads the focused item's *id, calls sub_8341BF70(screen, id) -> command queue
  (+696/+700, popped by sub_833BFFC8, state at +680). Our ids 0x52530001/2 are handled in sub_8341BF70.
  Found with SCDA_WATCH_WRITE=<id addr> SCDA_WATCH_READS=1 (new: hardware read watch, profiler.cpp).
- RECOMP SETTINGS -> OverlayRequestOpen(true): full-screen page mode (overlay.cpp PageMenu; Bahnschrift font
  from C:\Windows\Fonts, default font if missing). SCDA_MENU_PAGE=1 with SCDA_MENU opens it at start.
  QUIT GAME -> ExitProcess(0). SCDA_NATIVE_PAUSE_MENU=1 = original menu.
- Overlay draws after the frame dump: use SCDA_DUMP_BACKBUFFER=1 (scda_window_N.bmp) to see it.
  Scripted runs feed no pad to the overlay (LB/RB/B untestable there).
- Routes: scratch/route_pause5.txt (m1 pause > RECOMP SETTINGS), route_pause6.txt (QUIT GAME),
  route_paladin.txt (ABORT MISSION -> Paladin ~frame 5000, pause, RECOMP SETTINGS). map_HUB save = cutscene.
- SCDA_DUMP_GUEST=<file>,<frame> (frame_capture.cpp): guest virtual memory dump (heap strings, tables).

## 2026-12-04 ~10:25 PM: DXN NORMAL MAPS FIXED (SMI eyes / faces, and every lit surface)
- Cause: Xenos format 49 (k_DXN, 2-channel BC5 normal maps) was unsupported -> texture skipped -> tangent
  normal (1,1,0) or garbage -> one eye lit in shadow (cap325 draw 329 ps fad62917694be042, s1 0789C000),
  faceted faces, flat dull surfaces everywhere (73 DXN maps in one SMI frame).
- Found with the new tools: cap325 (route_ab 48750, 3 frames) + SCDA_PIXEL_WATCH (now all 4 MRT slots,
  "slot N") -> G-buffer draw 329 -> tools/shader_probe.py: s1 fetch = 1,1 at both eyes.
- Fix (draw_state.cpp DecodeBlock): DXN = two BC4 blocks, Y FIRST then X (ATI 3Dc); every DXN fetch uses
  swizzle WZYX (0x053), so channels are (X, Y, Y, X). Order measured: height-field curl test over the 73
  maps, |corr| 0.61 (second block = X) vs 0.22.
- replay_check: all 5 scenes changed 5-40% (all improvements: lit characters, wet ground, sunlit arch);
  re-baselined. Grim cheek (47000, cap326) to confirm.

## 2026-12-04 ~8:30 PM: FRAME CAPTURE / REPLAY (runtime/src/gpu/frame_capture.h, tools/replay.sh)
- SCDA_CAPTURE=<dir>,<frame>,<count> writes capture.bin (renderer regs + presented counter, every Frame incl.
  partials with vertex/index snapshots + shader microcode) and physical.bin (512 MB physical view, textures
  read live). SCDA_REPLAY=<dir> runs the renderer only on it and exits: ~5 s instead of a 22-min route. All
  SCDA_* debug vars work (dump frame/draws/depth, HLSL override, traces). tools/replay.sh CAP OUT [FRAME].
- v2 EXACT (9:00 PM): host.bin = every EDRAM stand-in target + resolve copy at capture start
  (D3D11Renderer::SaveHostState/LoadHostState), all big files XPRESS_HUFF packed (cabinet.dll, WritePacked).
  3-frame capture cap320 (m1 3000): replay = live, 0.000% pixels differ (was 91% without host state).
  ~750 MB per capture at Scale 4 (host 614 MB, physical 82, capture 50), replay ~7 s. Old captures (no
  host.bin, raw physical.bin) still load, with the warm-up caveat.
- Captures (scratch, git-ignored): cap317/318 (m1, v1), cap319 (loadout 30 frames, v1), cap320 (m1 3000, v2),
  cap321 (loadout 49500 v2, user_settings30_s1.ini), cap322-324 (S_CHE / S_BLO / S_NOU 4500, v2). All 5 v2 scenes replay exact (0.000%, noise 0); replay_scenes.txt uses them.
- tools/replay_check.py baseline|check: regression diff over tools/replay_scenes.txt.
- tools/shader_probe.py --cap C --frame F --draw D --pixel X,Y: every register write of the draw's pixel
  shader at that pixel (instrumented SCDA_HLSL_OVERRIDE + SCDA_PROBE UAV u6), ~35 s. Pick draws that COVER
  the pixel: SCDA_PIXEL_WATCH also lists draws where RT0 merely switched targets (draw 612 at 600,360 was
  not hit; 288,83 was). Example: cap320 draw 612 ps 97b9feb095590eb7 at 288,83 -> oC0 0.161 0.145 0.106.
- Depth dumps (z_*.bmp) are now right: earlier ones were half-width/mis-decoded (R32G8X24_TYPELESS).
- Save shortcut to the loadout: not possible with button-only routes (m1_start resume menu ignores D-pad;
  the hub needs stick movement). Replay of cap319 replaces it.

## 2026-12-03 ~10:30 PM: user's first test play (log copy out/user1/, their settings scratch/user_settings.ini)
- Reported: intro no sound; sound loud / in-game slider "doesn't work right"; videos/cutscenes with missing
  textures and see-through characters; prologue water not water-like; Sam's green light too bright, shadows not
  dark; launcher should close on launch, swap INSTALL for CHECK FOR UPDATES once installed, add a log view.
- DONE: launcher (7afca83). AUDIO (4ff90c5): two XAudio render clients (Bink + Dare); only the last was pumped
  -> videos silent (boot263 dump silent from 40 s; boot264 sound throughout). tools/audio_levels.py.
  [Audio] Volume (F1 Audio tab + launcher), host master volume.
- BINK IS FINE: 01_Intro.bik / 02_Post_GamePlay.bik are Bink 1 (BIKi); PyAV (pip av) decodes them; game frames
  match the reference decode (out/shots265 cmp_*.png, out/shots266 cmp_post.png). The see-through soldier at
  intro frame 13000 is in the original video. In-engine cutscenes at Scale 1 look right (boot266, 36000-42000).
  boot270 = same route at Scale 4 / 30 fps / NIS (60 fps desyncs the route: boot267 useless): cutscenes right.
- LIGHTING: the game's brightness calibration (boot266 frame 43000; window dump = frame dump) gives boxes
  3 / 9 / 15 over black text at the default slider = the test's intent on an sRGB panel. The BT.709 ramp
  (gamma type 2) would put the middle box at ~2 (fails). KEEP display gamma type 1. User's Gamma=94 darkens.
  SCDA_7E3_ROUND=1 (round 7e3 output): mean luma +0.1..0.4, no darkening; off.
- SCALE BUG FIXED (e388c2e, translator v32): texel offsets / bilinear weights / denorm coords used the HOST
  texture size; resolve copies at Scale N are N x larger -> blur/bloom kernels 1/N size (tight bright glows,
  likely the "green light too bright" at the user's Scale 4). Dims2D reads the fetch constant size now.
- ACHIEVEMENTS (4dba49c): ported from SCDA (achievements.cpp); XDBF found by magic in the 0x2FF resources
  (47 achievements, 1000 G; boot271). Unlock path XMsg 0xFB/0xB0008 untested in Blacklist (no unlock in our
  routes; first one = finishing a mission). shortcut: no SP/MP split.
- RUMBLE: XamInputSetState -> XInput + SDL3 (user's DualSense got 65534/0). SDL success/failure logged once.
- LAUNCHER (3895b3b): [Launcher] SkipLauncher (launcher + F1 Update tab, Shift shows launcher), game starts
  CREATE_NO_WINDOW and hides an own console. F1 tabs scroll above the footer with wrapped text.
- WATER (creek, boot275-279, frame 31200 route_creek.txt): no forward water shader in this frame (172735 is
  S_FUE's). Pixel watch (620,370) on the stream: G-buffer draw 290 ps e625cf0dc406752c (5 layers 1024^2, DXN
  normals, cube s9 0B765000 128^2) then the lighting composite; nothing draws over it after. Same picture with
  SCDA_QUERY_ALL_VISIBLE=1 + SCDA_NO_CULL=1 (boot279): not culled. No reference to compare: parked.
- SMI CUTSCENE (user: odd character textures, black spots on Sam's face): boot278 = 47 frames 36000-43000 at
  the user's settings. 03_0012_SE_SMI.bik is the SMI data screens; the character cards (Charlie, Briggs,
  Grim) are in-engine. No glitch seen in those frames. Asked the user for a screenshot.
- OPEN: "some textures looked bad" in the first map.
- RESUME HERE (paused 2026-12-04 ~6:40 PM, context full; user asked to clear):
  1. LOADOUT FACE PATCH (black spots on Sam's face, loadout frame 49500 of route_ab; present at Scale 1 and 4):
     - 2026-12-04 ~7:20 PM CORRECTION: the "shadow geometry wrong" finding below was a DUMP BUG. Depth targets are
       R32G8X24_TYPELESS; ReadTarget only treated D32_FLOAT_S8X24_UINT as 8 B/texel, so every z_*.bmp before run 310
       is half-width (x doubled, odd columns = stencil/pad) and decoded with the colour path (noise). Fixed.
       Re-decoded run 309 (B high byte): draw 123 head depth 0.14-0.21, smooth, at x 315-362: shadow map is RIGHT.
       Run 309 (G-buffer VS as shadow VS, override confirmed loading: "[shader] ... override: ok" now on stderr)
       = same as 307, so shadow VS translation is fine too.
     - NEW SUSPECT: depth bias. Shadow draws: zinfo float24, polyoffset front scale -64 offset -0.000195,
       zfunc GEQUAL. HostDepthBias converts the offset to D32 ULPs assuming depth in [0.5,1); D3D scales float ULPs
       by the primitive's exponent, so at shadow depth ~0.18 the host bias is ~4x smaller -> self-shadow acne on
       the face. A/B: SCDA_POLY_OFFSET_MUL=<slope>,<offset> (run 310 = 1,4).
     - Mask PS 7c1951bd: s15 receiver depth = k_16_16_FLOAT G-buffer, s14 shadow map = k_24_8_FLOAT 880x880
       (resolve fmt 6), 3x3 GEQUAL compare r3.z >= tap.
     - SCDA_TRACE_CONSTS_VS now takes a comma list. G-buffer draws were never const-traced: earlier G-vs-shadow
       palette/VB comparisons read later traced draws (invalid).
     - 2026-12-04 ~8:30 PM RESULT: SLOPE term. Mask face crop dark/speckle: default 4575/67, offset x4 (310) no
       change, no offset (312) 5981/167, slope x4 (314) 2682/35, slope x16 (315) 1211/25 (erases real face
       shadow). Final-frame face: x4 natural, default blotchy. Gameplay (replay of capture 318, mission 1):
       x1 = acne blotches on Sam's jeans, x4 clean, 0.36% pixels differ, no detached shadows.
       DONE: HostDepthBias slope unit 1/4 (Xenia uses 1/16, "likely"; empirical, no hardware reference).
       Gemini (consulted) claimed 1/16 is wrong and per-pixel is right: x16 over-biases, rejected. ChatGPT
       unavailable (browser-ai-review not signed in: run ai_review.py --login). VERIFIED run 319 (live, Scale 1):
       face clean at 49500; replay of cap319 matches live to 0.12% of pixels. Item 1 DONE.
     OLD NOTES (pre-correction):
     - Cause chain proven: skipping mask ps 7c1951bd265f13ae (draw 144, screen-space shadow mask -> G of 130004B0)
       removes it. Mask math (light uv from s15 receiver depth + c0-c3) is CORRECT: PS c0-c3 composed with the
       camera (draw 68 c8-c11, vport 480/-256) == light VS rows (draws 121-141 c8-c11, vport 362/-362) exactly.
       Lookups put Sam's head at shadow texel ~(330, 283).
     - BUG = SHADOW PASS GEOMETRY. Head draws map G-buffer 84-89 (ib 05C88870 074E9100 074F50F0 06DA7220
       05B0E300 0752B770) -> shadow 121-125,142. Shadow draw 123 writes x 630-722 y 243-307 (y right, x ~340 off)
       and its depths are scrambled (0.007-0.97 on one head; expected ~0.18). Back-projected shadow head is
       ~116 units from the G-buffer head. So the shadow VS fbc15d6b901658e9 (and 371709f7 for draw 142)
       outputs wrong positions; G-buffer VS 753288cdaccf469f is right (final frame pose correct).
     - Hand-checked shadow VS bone/weight pairing and the 4 swizzled accumulations: consistent. Suspicious:
       the end `ps = -c13.w - -r1.x` (=0) ... `r0.w = ps` (c7.w*0 = 0) gives w = 0, which would drop the light
       translation; yet the w=1 override (run 301, scratch/ovr_W) changed almost nothing -> unverified whether
       VS overrides load (no "[shader] ... override:" line found in logs; printf goes to stdout).
     - RUN 308 (pending when paused): scratch/ovr_G = G-buffer VS HLSL as the shadow VS (literals c253-255 baked),
       depth dumps 120-144 in out/draws308. If the shadow head moves to x~330 with sane depth -> translator bug in
       fbc15d6b's path: diff the two shaders' microcode (scalar co-issue / retain_prev / Subsc operand). If nothing
       changes -> confirm VS overrides load at all first.
     - Palettes differ per pass (draw 68 c44+ is non-bone data, 95/127 real bones shifted by one bone); head
       mesh seems 1-bone (c41-43 same everywhere): probably not the cause, recheck if 308 is inconclusive.
     - Ruled out: VPOS scale, poly offset, depth crop, resolve rect (SCDA_DEPTH_RESOLVE_FULL), c255 literals,
       64-column G-buffer tile placement, mask x scale 1/480 (runs 302-304).
     - Data: out/draws285/289/293/295/299/301/305/306/307 (307 = per-draw depth 60-141), out/boot300.log full
       rtrace with vport + VS/PS consts. ~22 min per run to 49500 at Scale 1:
       `SCDA_SETTINGS="G:/Project Blacklist 360/scratch/user_settings30_s1.ini" sh tools/save_run.sh N newgame route_ab.txt 2400 49500`
       (SCDA_SETTINGS must be absolute: save_run.sh cd's).
     - After the fix: also check a gameplay frame (user's "shadows not dark" may be the same bug).
  2. SMI eyes/faces (black eyeball 48750, Grim's faceted cheek 47000, eyes lit in shadow boot270 38000):
     recheck after the shadow fix before a separate investigation.
  3. Then first-map textures, water (parked), category volume sliders, achievement unlock, rumble (untested).
  Notes: we do not clip to PA_SC_WINDOW_SCISSOR. Run 294 (override B) crashed once with 0xC0000005, same
     override in 299 was fine (intermittent).
  New debug (uncommitted, runtime/src/gpu/d3d11_renderer.cpp + command_processor.cpp): rtrace "vport" line
     (viewport + scissors), SCDA_TRACE_CONSTS_PS=<hash> / SCDA_TRACE_CONSTS_VS=<hash> (also dump PS consts),
     SCDA_TRACE_ALU_LOAD=<swap>, SCDA_DEPTH_RESOLVE_FULL=1. ETAs given: face fix ~8 PM if 308 confirms.

## 2026-12-03 ~11 PM: STATUS = TESTING (README badges, homepage card). App icon = goggles tile (tools/launcher/app_icon.png), also the launcher header logo.

## 2026-12-03 ~10:30 PM: button prompts per controller
- Icons are embedded DDS (DXT5) in Default/dynamicflash.umd (zlib streams). Runtime icon hash (BlockLinearHash) ==
  FNV-1a 64 of the DDS level 0. tools/prompts/icon_table.py -> runtime/src/prompts_table.inc: 63 Xbox icons (3 art
  sets, 32/64 px) -> the game's own PS3 icon hash (0 for Back/Start: drawn SHARE/CREATE, OPTIONS).
- prompts.cpp: own zlib inflate + DXT5 decoder load the PS3 icons on a thread at boot (<1 s); keyboard icons drawn
  from CurrentKeyBindings (first key; mouse keys as the mouse). PromptArtVersion folded into the texture hash.
  Style follows the setting before the first input poll; setting changes apply live. Log: [prompts] style ...
- Verified: menu (difficulty screen) A/X -> cross/square (PlayStation), E/F (Keyboard); boot261*. HUD prompts not
  seen on screen in a test yet (same textures). Test runs: SCDA_SETTINGS=<ini> (settings use the real
  LocalAppData known folder, not the LOCALAPPDATA env var).

## 2026-12-03 ~7:30 PM: launcher/installer + updates ready (no release yet)
- `tools/launcher/`: BlacklistRecomp-Setup.exe = installer + launcher (Win32 + D3D11 + Dear ImGui, the "PALADIN // 4E-SMI"
  design, resizable borderless, X closes). core.cpp is the C++ disc_merge: XDVDFS both discs (auto swap), TU3 STFS,
  embedded xex_dump --patch, image hash check (config/expected_image.txt), merged _dvd.layout, HD pack STFS unpack.
  Disc 1 xex is tried first (its default.xexhdr matches the tested reference). Headless: --install/--update/--verify/
  --check-update/--prepare/--play. Test: install to G:l_inst_test (2 min, 1663 files) boots map_S_DET frame 6000
  identical to the dev build (out/shots256).
- Hidden UI screenshots: BL_LAUNCHER_SHOT=<bmp> [BL_LAUNCHER_PANEL=install|video|controls|update] [BL_LAUNCHER_SIZE=WxH].
  BL_UPDATE_API=<url> fakes the forge feed.
- Updates: game (runtime/src/updater.cpp, release builds only: -DBL_RELEASE_BUILD=ON) and launcher read
  git.8gramlabs.com/api/v1/repos/8gramlabs/Project-Blacklist-360/releases/latest, download
  BlacklistRecomp-Setup-<v>.exe, run it "--update --dir <install> --play". 404 = no release, quiet.
- recomplauncher.json (root). Release: bump VERSION, toolsuild_release.bat, tools/publish.sh <v> notes.md
  (forge + GitLab + GitHub). tools/installer (old Conviction copy) removed.

## 2026-12-03 ~5 PM: prologue 30 fps, 60 fps fixed, cube(), DPI
- Prologue gameplay 30.0 fps (boot226/236; was ~24). 60 fps game speed = wall time: S_FUE title card ~10 s at
  both (boot227/228), boot logos/videos change at the same seconds (boot229/230).
- 60 FPS BUG FIXED (f21f645): frame queue capped entries, not guest frames; prologue gameplay splits each frame
  into ~70 partials -> whole frames dropped -> fallback query answers -> spiral (3 presents/s). Now 51-57 fps,
  0 drops (boot241). SCDA_TRACE_PRESENT_COST=1 profiles Present. Ported to Conviction/SCDA by agent (see their STATE).
- cube() returns hardware T/S/2ma (c12128e, translator v30): water register LOD now faithful; no visible change at night.
- DPI aware (a689a9b, Conviction ce8893b): no stretched/blurry picture on scaled displays.
- Bink videos at FrameRate=60 present at 120/s (interval 1 at 120 Hz vblank); speed unchanged.

## SETTINGS (2026-12-03 ~2:30 PM): all F1 options work in Blacklist
- FOV (571cc79): perspective builder sub_83247E78 (params +0 FOV radians, +12/+16 width/height); player view
  from lr 8279E3AC / 8279E3E8 (75 deg). camera_trace.cpp scales tan(FOV/2); Ultrawide = Hor+ (k = aspect/16:9).
  fov.cpp's Conviction controller hooks were dead (Conviction addresses); now no-ops. PresentViewport: 16:9 bars.
- FrameRate=60 (1c5000c): vblank 120 Hz, 59.5 fps in S_FUE (boot217). Profile name (b0febfc): XamUserGetName +
  XamUserGetSigninInfo from [Profile] Name.
- Draw distance: NOT done. l3dOpt reflection (sub_8323F2A8) has lod (+681), lod_size_1/2 (+684/+688 = 20/40),
  screen_cull_scale (+516 = 0); struct at [renderer+8392] (sub_832AD298). Scaling them changed nothing (boot219-223).
  Other l3dOpt fields (offset): mirrors 610, godrays 514, ssao-pass 608, aniso 764, fxaa 956, distance-fade 504.
- Sweep boot224 (aniso 16, FXAA, sharpening, VSync off, clean goggles, back faces, 60 fps, FOV 90) and boot225
  (Scale 2, SMAA, NIS, Ultrawide 21:9, gamma): run clean, frames correct.

## RESUME HERE (2026-12-03 ~8:30 AM): MISSIONS AT 30 FPS; LIGHTING FIXED (sRGB display gamma); HD pack; all maps load
- TOO DARK FIX (2edd995, boot152-162): VdGetCurrentDisplayGamma said type 2 (BT.709); the title then writes an
  sRGB -> BT.709 display ramp (128 -> 0.45, 16 -> 0.023) = dark on a PC monitor. Now type 1 (sRGB, Xenia default;
  SCDA_DISPLAY_GAMMA_TYPE overrides). Mean luma x1.2-2.1 on all 10 sweep maps (boot153-162 vs 141-150), 0 fatals;
  matches gamepressure.com guide shots in style. Project Zero and SCDA have the same type-2 stub (port).
  Prologue run boot151 (newgame save, route_ab): cutscenes 16000-25000 at 60 fps, gameplay from ~28000; fps there
  not measured yet.
- SPEED FIX (boot139-140): SCDA_TRACE_CP showed the CP stalled on "wait mem 0x1342" (WAIT_REG_MEM, memory
  0x1340 == 0) ~110x per frame, 63% of its time: D3D raises an INTERRUPT (irq count == wait count) and waits
  for the guest interrupt handler to clear that word. The CP idle loop spun up to 300 us watching only CP_RB_WPTR,
  so each round trip cost the full spin (0.28 ms avg, ~31 ms/frame). The spin now also ends on the wake event
  (interrupts.cpp wakes the CP after each handler) or when the stalled wait is met (SCDA_CP_SPIN_OLD=1 = old).
  Mission 1: 19.6 -> 30.0 fps (the game's cap), 0x1342 stall 201 s -> 3.9 s total. SCDA_VIRTUAL_WAIT=1
  experiment (a queued fence predicts the polled value) never matched: the word is written by the CPU, not a fence.
  SWEEP with the fix (boot141-150, 2026-12-03 4:26-5:36 AM, out/sweep141.txt): all 10 maps 30 fps (3000 frames
  per 100 s; S_AFB briefing cutscene 60), 0 fatals, guest title 327-386 MB, frames look right. Pushed 89b00b4.
- MAP SWEEP (boot110-119, 2026-12-03 1:10-2:20 AM, scratch/sweep_maps.sh, HD pack on by default): S_AFB S_AIR
  S_BLO S_CHE S_CON S_DET S_FRE S_FUE S_NOU S_PAL from scratch/saves/map_* (route_m1.txt, 420 s, dumps
  3000/6000/9000): ALL reach gameplay with HUD, 0 fatals, guest title 327-386 MB (out/sweep110_*.png,
  docs/screens/all_missions.jpg). With S_KOB/S_BAD/S_QOD earlier: all 13 story maps load. Frames 3000->9000
  take 100-300 s (S_BLO slowest, ~20 fps; cutscene-heavy ones capped at 30).
- SPEED (boot120-123, 2026-12-03 ~3 AM, m1_start, fps = frames 3000->9000): default 19.6; SCDA_FAKE_OCCLUSION=1000
  alone 19.6 (no change); FAKE_OCCLUSION=1000 + SCDA_CP_FENCES=1: 26.1, 0 fatals, BUT Sam's goggle glow shows
  through his body (every query "visible"). boot122 SCDA_PROFILE=200:30: main thread 100% busy in D3D
  BlockOnFence sub_82536EC8 (spins until GPU progress [device+11024] passes a fence; spin body sub_8253F018) and
  GetData sub_82548FD8 (waits on the query's fence first), ~25% save/restgpr overhead; renderer 22 ms/frame. So
  CPU and GPU time add up (51 ms/frame) because fences are written only when the renderer reaches them.
  boot124 SCDA_FAST_QUERIES=1 + SCDA_CP_FENCES=1 (end answered "visible" at parse time, host count overwrites
  the same generation later): 26.1 fps, 0 fatals, glow still in 2 of 5 frames -> the title reads each result in
  the SAME frame. Fast + correct needs real counts without the wait: e.g. a cache keyed by the guest query
  OBJECT (arg of GetData sub_82548FD8, if stable across frames), NOT by block (blocks rotate every ~39 frames).
  The glow also showed with FAKE_OCCLUSION alone (boot121 f6000): it is the "visible" answers, not the fences.
  boot135 SCDA_TRACE_BLOCKFENCE=1 (runtime/src/fence_trace.cpp, per 10 s ~196 frames): BlockOnFence from
  sub_82537228 (command buffer / ring space reserve) 5.0 s, from sub_82536F98 (plain fence wait, ~1/frame,
  likely frame throttle) 4.2 s; blocking occlusion waits sub_832B0AD8 (callers sub_832B1DE8 / sub_832B1EA0,
  results stored per owner object r27: type 1 -> owner+1020, 2 -> owner+56, 4 -> flag this+346) 4.1 s, ~12
  per frame. Renderer thread only ~40% busy (48% waiting for work): the cost is guest <-> CP <-> renderer
  handoff latency (~71 partial frames per frame), not draw cost. boot136: uncached getenv in per-draw paths
  removed (was 3.9% of the renderer), fps unchanged 19.6. Idea: per-owner one-frame-late occlusion results
  (hook sub_832B0AD8: owner = ctx.r27, type = [ctx.r31+4] for both callers; poll once, else last value).
  Co-op / Grim maps (D_*, HUB) via save_map.py: names of another length break the save, the game starts a new
  game (boot130-133 all show the prologue intro). Reach them through the SMI instead.
  Experiments stay off by default. HD pack mount now only when content_packages/00000002 has a pack folder
  (boot125 game_d1 without pack: no mount, mission renders; boot126 with pack: mounts).
- WATER (2026-12-03 ~1 PM, S_FUE, save map_S_FUE frame 6000): traced end to end, rendering matches the guest math.
  Sea = G-buffer draw ps 453fe45879771db6 (vs 27b72e82): cube s9 09D89000 (128^2 DXT5, RGB normalized per face, alpha
  = per-face HDR scale 2..112) -> reflection RGBM into RT3 (0179D000); composite ps cac5c8b209eaa212 adds
  (rgb*a)^2*c148.x. River/puddles = forward ps 172735b2900cf48d (vs afc96ce7), its cube slot is the engine's 8x8 default
  02EB3000 (the game binds it). Fetch words: exp_adjust 0, signs 0, identity swizzle. The user's reference shot is the
  PC build (Afterburner overlay, minimap); its brighter water is PC-only. Left: cube() returns zeros (shader LOD
  = max(tc, c5.w) collapses to c5.w; hardware returns tc, sc, 2*ma, face) - sharpness only. Tools: [rtrace] now
  logs cube/3D slots + raw fetch words (4dbbd5b); out/ovr179, ovr185 = instrumented water/composite shaders
  (SCDA_HLSL_OVERRIDE); scratch/saves/map_S_FUE_nc = no shader cache (for SCDA_DUMP_HLSL of every shader).
- NEXT: breadth: walk missions further, prologue fps recheck, port the CP idle spin + wake/met-wait exit to
  Project Zero and SCDA (both still idle with a bare Sleep(1) in command_processor.cpp, no spin; needs their boot
  tests), port the NtQueryVirtualMemory fix to the
  shared runtime (Project Zero / SCDA / Xbox360-Recomp-Runtime).
- FIX (boot93): Gear's allocator is dlmalloc (malloc_state at allocator+44; malloc sub_824CEB40, free sub_824CF028).
  Freeing a large mmapped chunk calls munmap sub_824CD278, which first queries the region through the page
  provider (sub_824CCEA0 -> XAPI VirtualQuery -> NtQueryVirtualMemory) and returns -1 (block kept, pages never
  released) unless base == allocation base, committed, size <= block. NtQueryVirtualMemory was a failing stub, so
  every freed large block leaked. Now implemented (imports.cpp; SCDA_NO_QUERY_VM=1 = old stub). Mission 1 from the
  save at ~120 s: Gear pages 152 MB (was 566-1014), guest title 355 MB (was 769-1217), Gear freed 1061 MB of
  1213. Mission renders normally (out/shots93/f3000.png).
  VERIFIED (boot94, user OK'd one run): new game (fresh LOCALAPPDATA, shadercache only) full route_ab.txt with
  SCDA_TITLE_MEM_MB=512: prologue -> Paladin -> mission 1 at frame 53000, peak guest title 386 MB, 0 budget
  refusals, 0 "main heap full" fallbacks, 0 fatals. The main-heap-full fallback (681dfb3) never fired in boot94-150;
  removed 2026-12-03 (build only, no run; the low heap for 4 KB pages stays). Same stub likely in the shared runtime (Project Zero / SCDA / Xbox360-Recomp-Runtime): check.
- HD TEXTURE PACK WORKS (2026-12-03, boot101-102). Pack extracted by tools/stfs/tu_extract.exe to
  assets/game/content_packages/00000002/EE6AD050002B5EEB981B7E5A0F7F7B6F90F85B8855 (now also done by
  tools/disc_merge.py, extract_content_packages). The game streams .asstrm from it only after install-manager
  command 12 (queue at manager+28, entries 260 B, push sub_824DC850; poster sub_838D4AC8 via the package object's
  vtable 0x820744C8 +224 sub_8280C8C8, which nothing ever calls statically) -> dispatcher sub_82721100 case 12/13
  -> manager vt+184 sub_8271E380 -> vt+232 sub_8271E220 = XamContentCreate "HDD_INSTALL" + file manager package
  root (this+312/316, length 13). runtime/src/filemgr_trace.cpp posts it once after the HD pack probe
  sub_8296E338 returns (default on; SCDA_NO_HDPACK_MOUNT=1 = off). Posting it at the first package registration
  (sub_8280C848, before sign-in) fails: vt+28 sub_8271CE90 gets user 0xFFFF -> 0. boot102 (m1_start save):
  HDD_INSTALL mounted, Blacklist/S_KOB/... .asstrm open from the pack, frame 3000 sharper (docs/screens/
  hd_texture_pack.jpg vs boot101), guest title 373 MB. PEC-Main.asstrm is not in the pack (0 entries; the game
  falls back). Getters: install manager sub_8271FB70, package object sub_8271FB80 ([0x83F990FC]).
- HOST CRASH 2026-12-02 ~10:30 PM was vjoy.sys 2.1.9 (BSOD 0x3B, also 11/14), hit through SDL_Init opening HID
  devices during a test run. vJoy disabled on the host; SCDA_AUTOPRESS runs no longer start SDL (4ee782f).
- GEARTRACK (boot89-91, 2026-12-02 ~11 PM): SCDA_GEARTRACK=1 hooks the Gear manager (object 0x841027C0, vtable
  0x823E7CB0; wrapper vtable 0x823E7C70 forwards to this+8): +4 malloc(mgr,heap,size,alloc) sub_824DB1F0,
  +8 aligned malloc sub_824DB208 (alloc r7), +12 realloc(mgr,ptr,size,alloc) sub_824DB228, +16 sub_824DB240,
  +20 free(mgr,heap,ptr,alloc) sub_824DB258. Result boot90 mission 1: Gear-level live 145 MB (allocators
  40151460 97 MB, 40151700 32 MB) while the page provider (tag 824CCC8C) holds 566 MB. So ~420 MB is pages Gear
  keeps after its own frees. boot91 SCDA_TRACE_MEM=1: 820 MB of fresh VM allocations never MEM_RELEASEd, mostly
  576/640/704/320 KB regions of type 0x20903000 (large pages, top-down; our heap hands them out ascending), and
  416 MEM_DECOMMIT frees (our NtFreeVirtualMemory zeroes but still counts decommitted pages as allocated).
  PersistData churn 267 MB / 416 ~= 640 KB = the live chunk sizes. Checking: decommitted vs committed bytes.
- MEMORY ROOT CAUSE NARROWED (memtrack, boot86-88, 2026-12-02 ~10:00 PM): SCDA_MEMTRACK=1 hooks the engine heap
  allocator (object 0x83E11C14, vtable 0x8206423C: +0 malloc sub_8275E178(this,size,0,align,tag), +4 realloc
  sub_8275E3C0, +8 free sub_8275E5D8 -> Gear free sub_824DACA0(4,ptr,0,0); malloc <=512 B -> small allocator
  sub_824DB878, else sub_8275E0F0). Report: python -I tools/memtrack_report.py out/bootN.log.
  Mission 1 from the save (boot87): HEAP LIVE 134 MB (peak 136) but GEAR PAGES 514 MB, title 717 MB; the jump is
  the mission load (40 -> 60 s: Gear 134 -> 513 MB, heap 58 -> 134). Churn (boot88): Persistence.cpp PersistData
  (83258848 <- 8325DECC) allocated 267 MB in total with a peak of 2.7 MB live, i.e. load buffers are freed
  before the next one but Gear takes NEW pages each time: Gear does not reuse freed large blocks in our runtime.
  NEXT: why (sub_824DACA0 free path / sub_8275E0F0 big-block path): deferred frees never processed (a Gear
  leech/GC thread or per-thread pending-free list), a size-class/arena keyed on thread id or address range our
  layout breaks (low heap 0x1000xxxx vs main), or Gear's page provider releasing/never coalescing. A/B metric:
  Gear pages MB at 60 s from m1_start (514 now; heap peak 136 says ~150-200 MB should be enough).
- EVENT ROUTES (boot85, 2026-12-02 ~10:30 PM): SCDA_AUTOPRESS entries "wait:log:<text>" (first RuntimeLog line
  containing text, case-sensitive) / "wait:draws:<n>" (presented frame with >= n draws), then "+<frames>:<btn>"
  relative to the wait; waits fire in order, "[route] wait N fired at frame F" in the log. Parsed at startup
  (AutoPressInit) so boot lines count. scratch/route_m1_ev.txt = 850:A, wait save read, +600:A, wait draws 1500,
  +90:START: in Benghazi at frame 1569, paused by 3500. scda_tests builds again (stubs for GuestAllocVirtualLow/
  GuestAllocTag*, XamUserWriteProfileSettings decl) and takes a name filter: scratch/build_tests.bat autopress.
  scda_tests: all 187 pass (2026-12-03 ~12:30 AM: log reads of r1+88 with r1 = 0 crashed; stale Conviction image
  constants in the loader/module tests). The runner prints "[ .. ] name" before each test.
- DISC 2 FIXED (boot84, 2026-12-02 ~9:15 PM): the "hang" in disc-2 maps was a crash (watchdog dumps hid it):
  UGameEngine::vf155 (sub_8280A100) null file reader after the file manager's vtable+16 open (object 0x83F3FFBC,
  global 0x83E9776C). The file manager only opens files listed in _dvd.layout (the game's file table), and the
  merged folder kept disc 1's layout (1247 entries, no S_DET). tools/layout_merge.py writes both discs' entries
  (1247 + 419 = 1666, header count/total recomputed); disc_merge.py now does it itself (disc 1 original:
  assets/disc_merge_conflicts/_dvd.layout.disc1). boot84 (save map_S_DET): DETENTION FACILITY intro cutscene,
  then Sam escorting the prisoner, ~1520 draws, frame 8000 no crash. The HD Texture Pack STFS (Content/, content
  type 2, "Splinter Cell: Blacklist HD Texture Pack") is still not enumerated: optional, separate job.
  game_d1/_dvd.layout is still the disc 1 copy (hardlink broken on purpose).
- BOOT INTO ANY LEVEL (boot81-83, 2026-12-02 ~9:30 PM): the checkpoint header of sc6_save.sav names the map
  (u8 len incl NUL + "S_KOB\0" at 0x39D), no checksum over it. tools/save_map.py SRC DST MAP copies a snapshot
  with another map: "RESUME AT CHECKPOINT" then loads that level from its start. Run:
  python -I tools/save_map.py scratch/saves/m1_start scratch/saves/map_S_BAD S_BAD
  sh tools/save_run.sh 81 map_S_BAD route_m1.txt 600 3000   (route_m1 = 850:A,2500:A)
  boot81 S_BAD = "INSURGENT STRONGHOLD", drone sniper section in game at frame 3000 (~102 s).
  (FIXED below: boot84) DISC-2 MAPS HANG: S_QOD ("SPECIAL MISSIONS HQ", boot82) and S_DET ("DETENTION FACILITY", boot83) show the
  resume prompt, then after A no map file opens and frames stop before 3500. Disc-1 maps (bundles in game_d1):
  S_AFB S_BAD S_CHE S_CON S_KOB S_NOU. Disc-2: S_AIR S_BLO S_DET S_FRE S_FUE S_PAL S_QOD. Lead: Campaign Part
  2 is probably expected as a content package (SC6DLC:\ mount, nsNetCRM::StateEnumeratePackages, "%d.txt";
  "enumerate device 0 type 2 -> 0 items"; the 3 GB STFS in Content/0000000000000000/555308B6/00000002 never
  enumerated). This is the disc-2 job and blocks missions after the disc swap.
- SAVE SHORTCUT (boot78-80, 2026-12-02 ~8:30 PM): the game deletes SC6:\sc6_lock.sav after each save via
  NtSetInformationFile class 13 (FileDispositionInformation), which was unhandled, so the lock stayed and every
  boot treated the save as interrupted (SELECT DIFFICULTY, new game). Now delete-on-close (fs.cpp, refused under
  the game folder). With the lock gone the boot asks "resume from your last checkpoint in SAFEHOUSE?".
  tools/save_run.sh N SAVE ROUTE TIMEOUT [FRAMES] copies scratch/saves/SAVE (content + shadercache) to a fresh
  LOCALAPPDATA per run. scratch/saves/m1_start + scratch/route_m1.txt (850:A,2500:A): IN MISSION 1 AT FRAME 3000
  (~107 s) instead of ~1424 s. Make more snapshots by copying la_runN/BlacklistRecomp/content after a run
  (delete a leftover sc6_lock.sav from old saves). Memory note: mission 1 loaded straight from the save is
  already 1123 MB title at 589 s (full route 1183), so the prologue not unloading is NOT the main cause.
- DISC 2 RULED OUT (boot77, 2026-12-02 evening): assets/game_d1 = hardlinks to assets/game minus the 419
  disc-2-only files and Content/ (scratch/make_game_d1.py, run scratch/ab_run.sh N DIR, route scratch/route_ab.txt
  = route74 up to launch). Gear live: 483 MB at 400 s (boot74 both discs 571), 998 MB in mission 1 (boot74 950);
  title 1212 MB in mission (boot74 1183): same, inside the run-to-run noise. Proof: boot74 opened 154 distinct
  files through d:/GAME:, none of them disc-2-only; the HD-pack STFS in Content/ is never enumerated (0 items).
  So the ~700 MB prologue / ~1 GB mission Gear use is not disc 2 / HD textures. Next memory lead: prologue not
  unloaded at the hub change, or GPU-deferred frees held (see below).
- CORRECTION: the MM-stats fix did NOT fix the hub: boot57 passed, boot58/59 OOM (same build). README + card
  corrected (a84dc5c): "Paladin load runs out of memory in 2 of 3 runs".
- Gear campaign-load burst varies per run (379/474/646/725 MB): timing-driven. Gear frees ~nothing across the
  prologue -> hub change (prologue memory not reused). Stub check after difficulty select: no free-like stubs.
- Attribution (boot60/61, [gear] lines): page requests come from normal loaders (package linker
  Persistence.cpp:PersistData 832587E8, "Already loaded" 8325DE20, 837xxxxx, sub_82722108/8275E178 malloc
  wrappers), spread out: no single leaker. Real question: why does our run keep ~700 MB live in the prologue
  when a console has 512 MB total? Ideas: prologue not unloaded at the hub change (GC / level streaming
  unload); disc 2 content merged into assets/game changing what loads; something holding GPU-deferred frees.
- WORKAROUND (681dfb3): low heap 0x10000000-0x40000000 for 4 KB pages (Xenia layout) + main-heap-full fallback
  into it (~1.75 GB). Clearly not the fix. boot62 = skip + hub + A at the SMI with it.
- Also in 681dfb3: present only the swap's size_2d rect (fresh 552c8f4) for the right-edge strip (unverified).
- PROGRESS ROUTE (autopress, all A unless noted): 850,9200,9800,10400,11500,12500,14000,16500,19500 (boot to the
  prologue); 29000:START,29300,29800 (Skip Introduction -> Paladin, Sam at the SMI ~41000); 41500 (use SMI ->
  Charlie scene -> calibration), 42500,43100,43700,44300 (calibration, map, tutorial pop-up, mission overview
  "Safehouse" Benghazi), 45000..49500 (Start Briefing -> in-engine briefing -> Loadout A), 50500:B (Customize
  Gear, "B EXIT AND LAUNCH MISSION"), 51100:B (launch). boot63-66 OK with the heap fallback. boot66 (~10:15 PM): MISSION 1 IN-GAME (S_KOB,
  "Reach CIA safehouse", Benghazi market, ~19 fps, 1900 draws, 874 MB, out/shots66). Next: walk the mission.
- RIGHT-EDGE STRIP FIXED (boot73): single-level depth fetches (depth restore, 1200x720) bound the whole 1216x720
  pyramid level 0, so u spanned 1216 columns: depth stretched 1.3% and columns 1184-1199 read unwritten texels
  1200-1215 (meshes 9c447/3c81 passed the depth test there). Now a top-left crop (DepthLevel0Crop);
  SCDA_NO_DEPTH_CROP=1 = old. Found with SCDA_PIXEL_WATCH (boot69/71) + SCDA_TRACE_RESOLVE (boot70).
- MISSION 1 WALK (boot74, route74.txt): 53000-74600 (~21600 frames, 5400 s timeout) in the Benghazi market,
  no crash, no hang; Sam walks alleys/stairs/square (out/shots74/grid.png). Guest memory flat at 1183 MB the
  whole mission (no in-mission leak). Open: 1129 ffmpeg xma2 errors ("broken frame: channel len >
  samples_per_frame", "Reserved bit", "would have to skip N bits") -> audio check next.
- XMA PADDING FIX (boot75 -> boot76): every xma2 error cascade began at a frame position 3..12 bits before a
  packet end whose next packet had first-frame offset 0: the tail is padding, but ReadFrame read the 15-bit
  length across the packet header -> garbage length -> stream desynced until the next buffer. xma_frames.h now
  treats < 15 bits left + next first-frame offset 0 as padding. 290 -> 0 ffmpeg errors on the same 989 s route.
  Packet skip fields were all 0 (not the cause). SCDA_XMA_DIAG=1 logs bad frames / nonzero packet skips.
- boot67 (2026-12-03 ~2 PM): WALKING WORKS in mission 1. Route file scratch/route67.txt (boot66 route; briefing
  presses 45000,45600,46300,47500,49500 + LY/RX/LX stick segments from 55000). out/shots67/fgrid.png: Sam walks
  the market alley, into the guarded square, down stairs, along a wall; no crash to frame 61200. Next: longer walk.
- A/B metric for memory work: Gear live MB at ~400 s, two runs per condition (pass/fail is too noisy).

## OLD (2026-12-02 ~4:30 PM): Skip Introduction reaches the PALADIN HUB (playable, SMI prompt)
- Fix (a21588c): MM_STATISTICS TitleTotalVirtualMemoryBytes = reserved + free physical (was Xenia's 0x2FFE0000);
  the Gear pool sized itself from total - reserved. Plus page-aligned NtAllocateVirtualMemory (f7295f9).
  boot57 (out/shots57/fgrid.png): videos, Paladin cutscene (frame 38000), Sam at the SMI "USE SMI" (41000), no
  crash in ~17 min. Guest title still ~1150 MB (Gear 911 MB live) but the 1 GB virtual heap no longer overflows.
- Repos created 2026-12-02: origin GitLab, forge, github (all Project-Blacklist-360, main:main). README kept
  current with progress (user asked: update it with every milestone). Homepage card live.
- Next: (1) start a mission from the SMI (autopress route) and check loading; (2) right-edge light strip
  (1200-wide image in a 1216 texture at present); (3) perf (~71 partial frames/frame); (4) audio by ear
  (SCDA_DUMP_AUDIO); (5) Gear still 900 MB: check MM stats over time if a later load runs out.

## OLD (2026-12-02 ~12:00 PM): prologue renders correctly and plays at ~24-30 fps
- boot48 (out/shots48/fgrid.png): culvert/tunnel with red light, fire-lit Vic, flag, palms, rocks, HUD prompts;
  band GONE. Last fix: translator v29 PS depth export (oDepth was a local: depth restore wrote quad z 0).
- Fix chain today: MmMapIoSpace -> XMA hooks -> column tiles -> fresh l3d visibility port (PS memexport + Hi-Z
  pyramid) -> fresh correctness ports (exp bias etc.) -> CP/IRQ latency (4.9 -> 23.7 fps) -> single-level depth
  fetch = level 0 -> PS depth export.
- SKIP INTRODUCTION (boot49-52): now gets into the hub load (HUB animation bundles), then OOM of the 1 GB virtual
  heap -> std::sort on a null 36-byte array (sub_82A3B550/sub_82A37230). Histogram at OOM: 980 MB in 3061 blocks
  from Gear page provider sub_824CCC40 (lr 824CCC8C, through XAPI VirtualAlloc sub_834E3F00), never freed.
  Guest title MB timeline: 250 (menus) -> 688 at ~320 s (campaign load, > a real 360's 512 MB!) -> 697 gameplay
  -> 868 on skip -> OOM. So the campaign-load burst is inflated by our emulation. boot53 = SCDA_TRACE_MEM to 420 s.
- boot54 (page-aligned allocs): usage grew MORE (855 MB gameplay, 963 at OOM): Blacklist sizes its pools to
  what allocation allows. boot55 SCDA_TITLE_MEM_MB=470: the campaign load itself crashes (same null sort) ->
  the game does not survive allocation failure; on a console the load fits in 512 MB, so our live total is
  inflated or the game reads a budget we report wrongly. Frees: 392 MB release / 79 MB decommit (boot53).
  MmQueryStatistics called ~8700x (avail pages ~53k at load). Ideas: (a) MM_STATISTICS TitleTotalVirtualMemoryBytes
  (we say 0x2FFE0000 like Xenia) / avail drive the pool size; (b) give 4 KB allocations their own region below
  0x40000000 as Xenia's v00000000 heap (more space); (c) find who holds the 690 MB (Gear page provider
  sub_824CCC40 callers) and why the console version needs less.
- Next: (1) Skip Introduction crash (ProcessPostAsyncLevelLoading sub_82800368 -> sub_83307E10 null read) to
  reach the Paladin hub / mission 1; (2) play further into the prologue (autopress route) for new blockers;
  (3) perf: ~71 partial frames per frame (GetData round trips), renderer 50% busy; (4) audio check
  (SCDA_DUMP_AUDIO); (5) remotes still not created (ask user: GitLab + forge + GitHub + homepage card).
- Tests: tools/run_test.py (2nd monitor else minimized; use scda_frame_*.bmp dumps), route
  SCDA_AUTOPRESS="850:A,9200:A,9800:A,10400:A,11500:A,12500:A,14000:A,16500:A,19500:A" reaches gameplay ~frame 27000
  (~650 s). Tracy: sh scratch/trace_gameplay.sh.

## OLD (2026-12-02 ~5:50 AM): WORLD RENDERS (boot36, out/shots36/grid.png)
- cb3c402 (fresh port: PS memexport + Hi-Z pyramid + point size + param-gen) fixed it: prologue creek scene
  (palms, bank, fire, sparks, Sam's legs), draws/frame 230 -> 1400. Visibility PS dac9a31abf0a7dc1 /
  f588ac8fc23e8d59 write ~600-900 bytes per pass to phys 0x031D4000/0x031DC000/0x031E4000.
- ~6:55 AM: exposure FIXED by fresh 4ffcc99 port (boot37 out/shots37/fgrid.png: dark stormy dusk, palm
  silhouettes, cyan objective marker, like the reference). Ported also: 081f0f3, 621380c, 7776c5d, dfed943,
  7c32c25, 6312f1c, 5ea91f4, 295451e, eef7cfe, 193e73e, bb033ad (32432d3), perf 1dc3b9a a9f0c95 a85f329 f8b9185
  (6004150). Translator v28. Not ported (conflicts): 8dad415/82fd75d/9b5f895/2bc9eba deferred memexport,
  7a609aa, e0c2679, 0d5025e, f39d5bd. Test launcher: tools/run_test.py (2nd monitor, else minimized; then use
  scda_frame_*.bmp, the window dumps are black when minimized).
- SPEED ROOT (boot39 profile, SCDA_PROFILE=760:30): guest thread 100% busy polling D3D GetData sub_82548FD8
  (via sub_832344C8, caller sub_832B0AD8) on occlusion queries: waits until GPU progress [device+11024] passes the
  query's fence; our fences are written only when the renderer reaches them -> 4.7 fps. Deferred memexport
  (this commit) did not change it. boot40 SCDA_CP_FENCES=2: WORSE (frame 26500 at 675 s, never reached 27500). Next: Tracy gameplay trace (scratch/trace_gameplay.sh -> out/perf/gp1.*). fresh e0c2679 (GetData
  sleeps), 9b5f895, 0d5025e not ported yet.
- SPEED FIX (~9:00 AM): 4.9 -> 23.7 fps (Tracy gp2 vs gp3, out/perf/gp*.report.txt): interrupts delivered on an
  event (fresh f39d5bd), CP idle spins 300 us on WPTR then waits on a wake event (SCDA_CP_SPIN_US, SCDA_IRQ_POLL).
  Renderer zones added (render frame/draw/resolve/bind state/fence/memexport flush/vertex upload). Still ~71
  partial frames per presented frame (GetData round trips); renderer ~50% busy. Trace: sh scratch/trace_gameplay.sh.
- (old) Speed was ~4.7 game fps in the prologue (26500->28000 in 318 s), render 27 ms/frame.
- boot41 (~9:20 AM, out/shots41/fgrid.png): playable prologue: HUD prompts (A CLIMB, PRESS LB TO CROUCH), Vic,
  rocks, foliage, Sam moves with LY; 23-30 fps; no crash to frame 34000. boot42 = SCDA_PIXEL_WATCH=30500,600,310
  on the pale band.
- BAND (boot42 SCDA_PIXEL_WATCH=30500,600,310): composite draw 709 (vs 2597b3054581d948 ps cac5c8b209eaa212)
  leaves the pixel ~0.002; then draw 804 vs 9c447dedd0e533e8 ps 3c816d6d82747499 (3D mesh, cull on, rt
  130004B0/00230000, column-tile viewport 640x720) writes teal 0.033 0.061 0.055 = the band. NOT water: draws 802-804 sample a 2048x256 DXT5
  strip (08F56000) = distant horizon/treeline panorama, z-test on / z-write off against EDRAM depth 0x546 (D24FS8).
  That depth is restored by draw 470 (vs 097ac8b1f3a3da50 ps fdde0fe29a71e030, mask 0, z write) from the G-buffer
  depth resolve 009F5000 fetched as k_24_8_FLOAT (fmt 23) -> now our depth pyramid (column tiles merged). Band =
  depth test passing over near geometry. boot44 A/B SCDA_NO_DEPTH_PYRAMID=1: band thinner.
  Fixed part (this commit): single-level k_24_8 fetches bind pyramid level 0 only. boot45 (out/shots45/fgrid.png):
  30500 thin horizon line only, 32000 (camera turned) still a mid-screen band. boot46 pixel+depth watch (32000, 600,280): G-buffer depth there 0.0046
  (draw 209), depth RESTORE draw 429 (vs 097ac8b1f3a3da50 ps fdde0fe29a71e030) writes 0 -> horizon strip (draw 664,
  zctl 744766 GEQUAL, depth 1.4e-6) passes. Reversed Z. So the restore loses small depths (exp_adjust from 4ffcc99 on
  the k_24_8_FLOAT fetch? shader encoding?). boot47 dumps its HLSL to out/hlsl47 (+SCDA_TRACE_TFETCH).
  Old next: pixel-watch a band pixel in
  32000-like view; check whether the restored depth (draw 470) covers terrain/foliage drawn outside the G-buffer
  depth resolve, and the restore's scissor (sc 00018000) / column tiles. Suspects: pyramid tile merge,
  D24FS8 (20e4) vs our linear float, restore shader expectations. HLSL in out/hlsl43.
- Open, in order: (1) flat pale band across the middle (water plane / reflection?); (2) sky too bright
  vs reference (dark stormy dusk; check exp bias: fresh "colour exp bias" + tfetch exp_adjust commits);
  (3) SPEED: render 26-28 ms/frame and slow game (frame 26000 at 602 s, 28000 at 982 s): synchronous memexport
  Map per draw (3+/frame) -> port fresh 8dad415 / 82fd75d / 9b5f895 (deferred write-back); (4) Skip
  Introduction crash in ProcessPostAsyncLevelLoading (sub_82800368 -> sub_83307E10 null).
- Port list from fresh still to review: exp bias (RB_COLOR_INFO / RB_COPY_DEST_INFO / tfetch exp_adjust),
  tx_coord_denorm (d176044), translator v33-v37 fixes, 621380c light list, 295451e shadow maps.

## OLD (2026-12-02 ~4:30 AM): world missing = l3d GPU visibility not reaching the CPU
- SAME bug Conviction had, SOLVED in G:\Project Zeroresh (separate newer repo, NOT the outer 09fda70 tree this
  runtime was copied from). fresh STATE: "l3d visibility is GPU PS memexport (PS f374a14f, 1 byte/object, Hi-Z test).
  MemExport -> u7 window -> guest write-back (6b649b9); param-gen = integer pixel; depth-source resolves = R32 depth
  + max mip chain (aa212dc); point ..." PS3 Blacklist had it too (G:\Project Blacklist 01c32f6, POINTS + writeback).
- PORT PLAN (by commit, not whole tree; fresh has Conviction-address hooks): in G:/Project Zero/fresh
  `git log --oneline | grep -iE "memexport|depth|param|point"`, then port in order: 6b649b9 (memexport incl.
  PIXEL stage, k_8 sub-dword), aa212dc (depth resolve + MAX mip chain), param-gen integer pixel (translator v37),
  point-sprite fix. Perf commits (8dad415, 82fd75d, 9b5f895) later. Compare with diff --strip-trailing-cr.
- Done here (this commit): depth resolves (R32 depth plane via depthCopyCs -> colour path, D24S8 writeback <=512x256,
  SCDA_DEPTH_WRITEBACK), VS-only memexport (u7 log, MemExportApply; never fired: carrier is the PS), D3D 11_1 device.
- Visibility draws (frame trace boot26): prim 1 count 677 vs 7afd771591a88d63 ps dac9a31abf0a7dc1 (and vs
  5ad544f1497951bd ps f588ac8fc23e8d59) into rt 0x04000140 colorinfo 0x35B/0x3D6, after the Hi-Z depth chain.
- ~5:05 AM PORTED (cb3c402): fresh fb50d74 PS memexport (k_8 window from the PS stream constant, u7, guest
  write-back, log "[memexport] PS ... window"), 4402dfd Hi-Z pyramid (R32 + max mips by dest base, bound for
  k_24_8 fetches; column-tile offset added), 999ebbf point size (MINMAX only for VS sizes), param-gen floor for
  memexport PS. Translator v26 (shader cache rebuilds). boot35 (out/boot35.log, out/shots35) = first test.
  Check: [shader] ... uses MEMEXPORT, [memexport] PS window / draw wrote, [resolve] depth pyramid, draw counts.
  If the window is 0: Blacklist's stream constant differs from Conviction's (print c0/c1 from the log line).
- boot34 (detached, ~4:30 AM) dumps HLSL of those shaders to out/hlsl34 (SCDA_DUMP_HLSL; evicted from v25 cache).

## OLD (2026-12-01 ~9:45 PM): reaches the SELECT DIFFICULTY menu (out/shots17/scda_frame_9000.bmp)
- Black "Loading data" fixed by MmMapIoSpace (4482295): was a stub returning 0; Blacklist's XAudio maps each XMA
  context through it. Now 0xA0000000 | phys. Boot path now: PRESS_START_BG.bik, save create (sc6_save.sav),
  DLC enumerate, difficulty menu by frame 9000.
- XMA port (xma_blacklist.cpp): Conviction-era xma_xaudio.cpp hooks were SC4 addresses and never built. Blacklist:
  sub_8354E780 reads array reg 0x7FEA1800 (now PHYSICAL in xma.cpp EnsureArray), sub_8354F178(set) = kick,
  sub_8354F008() = lock-all/sync over the set table 0x82088260 (320). Not yet verified that audio plays.
- DeleteFiber hook (fibers.cpp): drops the host fiber so a reused guest fiber address starts fresh. The loading
  tick (sub_827D5FC0) creates/deletes its fiber every frame.
- boot18 (~10:05 PM): A at 9200/9800/10400 starts the campaign; prologue cinematics play (out/shots18/grid.png,
  frames 10500-16000), mission 01 Animations.bundle files stream, no crash in 480 s. Lock hook skips table
  slots that are not heap pointers (first boot18 crashed on one: guest fault 0x10).
- boot19 (~10:25 PM): cinematics through frame ~25000, then GAMEPLAY: checkpoint save written (sc6_save.sav),
  XMA decodes via ffmpeg (a few "broken frame: channel len > samples_per_frame"), ~30 fps, 232 draws +
  42 resolves/frame. World does NOT render: sky dome OK in the top band, lower screen black + white stripe
  quadrant, no HUD (out/shots19/w32000.png). Predicated tiling code exists (command_processor.cpp bins,
  draw.cpp window offset); find which draw/resolve breaks. boot20 = SCDA_DUMP_DRAWS=draws,8 + TRACE_RESOLVE
  on frame 27000 (out/shots20).
- 592fee9 (~11:00 PM): column-split predicated tiles. Blacklist renders the 1216x720 G-buffer (4 MRTs) in two
  screen COLUMNS (640 + 560); tile 1 resolve base = +0x14000 (20 macro tiles). Was rejected into an orphan
  texture. Now placed at x offset. boot21: stripes gone, in-engine cinematic at 24000 full width (shots21).
  Still: frame 30000 = sky band, black below, no HUD. boot22 = SCDA_DUMP_DRAWS=draws,6 on 30000 (shots22).
- boot22-24 (~11:55 PM): frame 30000 draws only sky + post (no world draws in RT0 dumps). Not occlusion
  (SCDA_QUERY_ALL_VISIBLE=1 same 232 draws). START at 31000 opens the pause menu "BLACKLIST ZERO / GAME PAUSED /
  Skip Introduction" (shots24/grid.png): we are IN the mission, its intro still running; UI renders.
  Level data = S_AFB_Global_00..04 (+ 54 MB _m.ass), all open OK. Side lead: assets/game/Content/0000000000000000/
  555308B6/00000002/EE6A... (3 GB STFS, disc 2 DLC: Campaign Part 2 / HD textures) but content.cpp is
  folder-based and "enumerate device 0 type 2 -> 0 items". boot25: START, A (skip intro), A, look/move (shots25).
  Autopress syntax: "frame:BUTTON[:frames]" or "frame:RY=-0.8:60".
- ~1:50 AM, world-missing hunt (user asked: use a tracer; reference = rainy dusk creek/bridge + Humvee, HUD):
  * frames <= 25000 (31 draws, 1 resolve) were BINK video (01_Intro.bik); first 3D frame ~28000.
  * SCDA_TRACE_FRAME=30000 (boot26): world geometry only in depth-only passes (vs f735aac7e62bb3e3, null ps
    22099ef3efdf9f90, rt 0x130004B0) + 512x256->1x1 downsample/resolve chain; G-buffer pass = MRT clears + 1
    fullscreen draw per column tile. Sam/Vic missing too.
  * Ruled out: bin predication (SCDA_TRACE_BINS: 0 skips; SCDA_NO_BIN_SKIP added), occlusion queries (game issues
    none), streaming (SCDA_TRACE_FS: every S_AFB file read fully), unrecognized instructions (0), CP opcodes.
  * Hypothesis: "VisibilityPass_DepthProps" (832B6DB0) = GPU Hi-Z pyramid read back by the CPU from guest memory;
    our resolves never write guest RAM -> all objects culled. boot30: SCDA_RESOLVE_WRITEBACK=200000 (limit now
    numeric; 1 = 4096 texels).
  * Separate bug: Skip Introduction -> crash in ProcessPostAsyncLevelLoading (sub_82800368 -> sub_83307E10 null).
- Old next: check [xma] / audio actually decodes (SCDA_TRACE_XMA=1).

## OLD (2026-12-01 ~8:50 PM): opening cinematic plays, then black "Loading data" forever
- Fixed since 7:45 PM: XamFree was a no-op -> 1 GB virtual heap dry after ~7 min (03ff90c). Now 0 OOM.
- Black phase (frame ~10000 on): NOT a GPU deadlock. SCDA_TRACE_CP=1 (out/boot15.scda.log): CP presents ~60/s,
  only short waits (wait mem 0x1346 ~15 ms each = pacing). Unhandled PM4 0x3B INVALIDATE_STATE, 0x46 EVENT_WRITE,
  0x48 ME_INIT (harmless). SCDA_PROFILE=400:30 (out/boot14.scda.log): one guest thread spins in sub_8253F018 /
  sub_82536EC8 = D3D waiting on a GPU progress pointer ([device+11024], db16cyc spin): render-thread frame pacing.
  The game stays in its loading state: file opens stop after S_AFB_Global_03_strm_b.umd (log line ~4843) and
  Default\Sounds\Xbox360\. XLiveBase 0xFC 0x58004/0x58023 polled ~2x per frame (likely normal background).
- Leads, in order: (1) audio: the loader may wait for XAudio2/XMA (sound bank streaming, voice completion) -
  only 3 [audio] lines; check XAudio/XMA import stubs and sound file reads; (2) async file I/O completions
  (overlapped NtReadFile event/APC) for the streaming .umd/.ass files; (3) thread 48 waiting at 0x8274F2B0 and
  thread 4 (game loop, sleep-polling 0x827602C0 <- 0x8280BBCC <- 0x827F1E30): find what flag it polls.
- In flight at pause (~9:00 PM): fiber-switch logging added (runtime/src/fibers.cpp, "[fiber] switch #n
  cur -> target lr", first 40 + every 10000th). Only ONE guest fiber was ever created in earlier runs: check
  out/boot16.scda.log (run started ~8:55 PM, 330 s) for whether loader fibers switch back and forth or stop.
  Next lead from game-loop reading: thread 4 (0x8280BBCC) is the normal per-frame loop (sleeps in
  sub_82760270), so the loading state machine itself is what never advances.
- Frames: out/shots10 (cinematic), out/shots13 (black phase). Logs out/boot13-15.scda.log (git-ignored).

## STATUS (2026-12-01 ~7:45 PM): boots into the opening cinematic
Dumps in: disc 1 (media 054F5A57) + disc 2 (media 5E86F600, "Campaign Part 2 & HD Texture Pack") + TU3 zip.
Both discs + TU3 (tools/xex_dump --patch assets/tu/tu3/disc00N/default.xexp) give the SAME code image
(sha256 6223...fd64, 0.0.3.5, base 0x82000000 size 0x2160000 entry 0x834DE088): one lift. assets/game = both
discs merged (tools/disc_merge.py; clashes: _dvd/_hdd.layout, default.xex, UPlaybrowser.xex keep disc 1) +
default.img/.xexhdr from assets/game1. Lift: sh tools/recomp.sh (config/bl_config.toml), 131,208 functions,
476 jump tables (tools/find_jump_tables.py), acceptance clean; XenonRecomp patch tools/patches/xenonrecomp_bl.patch.
Build: scratch/build_bl.bat (runtime/build, BL_TRACY=ON). Run: LOCALAPPDATA=scratch/la, SCDA_WATCHDOG=60,
run_secondary.py ... runtime/build/blacklist.exe assets/game/default.img; frames SCDA_DUMP_FRAME=<n,...>
SCDA_DUMP_BACKBUFFER=1 (bmp in cwd); input SCDA_AUTOPRESS="850:A,..." (A clears the Xbox LIVE notice).
Fixes so far: XEX static TLS template (not the inherited -1 seed), host fibers for guest SwitchToFiber
(runtime/src/fibers.cpp, sub_834ED760), MmCreateKernelStack, RtlCompareStringN, XLiveBase 0x58004/0x58023,
1 pointer-only function (config/bl_pointer_functions.txt; the scan alone is too loose), 34 missing functions.
Names: tools/name_transfer.py -> out/ps3_names.json, 9,076 functions named from the PS3 build.
Seen in frame dumps: copyright, ESRB, Ubisoft video, Paladin loading screen, opening cinematic.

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
