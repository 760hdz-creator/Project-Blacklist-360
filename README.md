<div align="center">

<img src="docs/banner.jpg" alt="Project Blacklist 360" width="100%">

# Project Blacklist 360

**Tom Clancy's Splinter Cell: Blacklist (Xbox 360) rebuilt as a native PC game.**

[![Status](https://img.shields.io/badge/status-in--game-orange)](#status)

This project is free, and it stays free. I work on it in my free time. If you'd like to support that, you can leave a tip on Ko-fi. Donations are completely optional and don't unlock anything.

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/8gram_labs)

A static recompilation by 8gram Labs: the original Xbox 360 game code (PowerPC) is translated to C++ and compiled
natively for 64-bit Windows, with its own Direct3D 11 renderer in place of the Xbox 360 graphics chip.

</div>

> [!IMPORTANT]
> - Only download from the official [Forge](https://git.8gramlabs.com/8gramlabs/Project-Blacklist-360/releases),
>   [GitLab](https://gitlab.com/octagram-labs-group/Project-Blacklist-360/-/releases) or [GitHub](https://github.com/760hdz-creator/Project-Blacklist-360/releases) release pages,
>   or from recomp launcher sites like [RecompLauncher](https://recomplauncher.com) or [Quiver](https://github.com/tgeorgiadis/quiver). All of the source
>   code is right here, so you're always welcome to check what it does or build it yourself.

> No game code or data ships with this project. You need your own copy of
> Splinter Cell: Blacklist for the Xbox 360 (both discs and Title Update 3, see [Installing and playing](#installing-and-playing)).

There is also a PS3 version of this project: [Project Blacklist](https://git.8gramlabs.com/8gramlabs/Project-Blacklist).

## Status

**In-game.** (Updated 2026-12-03.) No release yet.

What works today:

- The game boots, plays the logos and the intro video, and reaches the menus and the difficulty select.
- The first mission (the Guam prologue) loads and draws correctly, and Sam can move around. Audio is decoded (not yet checked by ear).
- It runs at **30 frames per second** in the prologue (the game's cap; 60 with the F1 frame-rate option).
- "Skip Introduction" reaches the Paladin (the team's plane): the videos after the prologue, a story scene,
  then Sam at the mission table (the SMI). Using the SMI works: the screen calibration, the world map, the
  tutorial pop-up and the first mission's overview ("Safehouse", Benghazi) with its Start Briefing button.
- **The first real mission starts.** Start Briefing plays the in-engine briefing, then the gear screen, and
  "Exit and launch mission" loads Safehouse: Sam is in the Benghazi market at night with the objective "Reach
  CIA safehouse". A 37-minute test run from boot to here
  (prologue, Paladin, briefing, mission) finished with no crash.
- **Memory now fits a real console.** A new game from the prologue to the first mission stays under 400 MB,
  and it was tested with a hard 512 MB limit (the Xbox 360's total): no allocation was refused. It used to need
  about 1.2 GB, and loading the Paladin often ran out of memory.
- **Saves work.** The game saves at checkpoints, and on the next start it offers "Resume at checkpoint", which
  puts Sam back in the mission about two minutes after boot.
- **Both discs work.** They are merged into one game folder, so no disc swap is ever needed. Missions from disc
  2 load too: Detention Facility (tested from a save) plays its intro and Sam escorts the prisoner.
  Insurgent Stronghold (disc 1) also loads.
- **Every story mission loads into gameplay.** Each of the 13 story maps (both discs) was started from a save
  and ran for about five minutes: intro scenes play, then Sam is in the level with the HUD, and enemies react.
  No crash, and memory stayed under 400 MB in all of them.
- **Missions run at 30 frames per second,** the game's own cap, in all 10 maps of the latest test sweep
  (mission 1 was at about 19 before).
- **The HD Texture Pack on disc 2 is used.** `tools/disc_merge.py` unpacks it, and the game streams its sharper
  textures in place of the standard ones (set `SCDA_NO_HDPACK_MOUNT=1` to play without it).

What doesn't work yet:

- Missions are tested only near their start: Sam walks through the Benghazi market, into the square and down
  the stairs without problems, and every other mission was checked for its first few minutes. Nothing has
  been played to the end yet.

### What it looks like

Frames the game itself saved during test runs (not screen captures). Each pair shows an older build on the
left and the current one on the right, in the same place. The older frames are from before the brightness fix:
the game was told it was connected to a TV, and a PC monitor showed its picture much too dark.

The prologue (left: Sam further along the culvert; right: the start of gameplay, not the same spot):

![Prologue, before and now](docs/screens/prologue_compare.jpg)

On the Paladin, after skipping the introduction:

![Paladin, story scene, before and now](docs/screens/paladin_cutscene_compare.jpg)

![Paladin, Sam at the SMI, before and now](docs/screens/paladin_smi_compare.jpg)

The SMI, with the first mission:

![SMI, world map, before and now](docs/screens/smi_map_compare.jpg)

![SMI, first mission overview, before and now](docs/screens/smi_mission1_compare.jpg)

The first mission, Safehouse (Benghazi):

![Mission 1, Benghazi market, before and now](docs/screens/mission1_benghazi_compare.jpg)

Insurgent Stronghold (drone sniper section) and Detention Facility, a disc 2 mission:

![Insurgent Stronghold, drone sniper view, before and now](docs/screens/insurgent_stronghold_compare.jpg)

![Detention Facility, Sam escorting the prisoner, before and now](docs/screens/disc2_detention_compare.jpg)

Ten more story missions, each about five minutes after loading from a save (top: before, bottom: now):

![Ten story missions in game, before and now](docs/screens/all_missions_compare.jpg)

The same frame in Benghazi with the standard textures (left) and the HD Texture Pack (right):

![Standard textures and HD Texture Pack](docs/screens/hd_texture_pack.jpg)

### Recent progress (2026-12-01 to 12-03)

- **60 fps fixed in heavy scenes, prologue at 30 fps.** With the 60 fps cap, the first level's gameplay showed
  only about 3 frames per second: the game splits each frame into many small pieces while it waits for the
  graphics side, and the frame queue counted each piece as a whole frame, so it threw finished frames away.
  It now counts real frames: 51-57 fps there, nothing dropped. Game speed stays the same at 60 (the game runs on
  the clock). At the normal 30 fps cap the prologue now holds 30 (it was about 24).
- **Sharp on scaled displays.** On a screen with Windows scaling (for example 4K at 150%), Windows used to
  stretch a smaller picture. The game now renders at the screen's real resolution.

- **PC display and graphics settings (F1 menu, all off or console-like by default).** Same set as the Conviction
  recomp: internal resolution (1x to 4x, also 1.5x), anti-aliasing (FXAA or SMAA), image sharpening,
  NVIDIA Image Scaling upscaler, texture sharpness, anisotropic filtering, brightness, field of view, a 60 fps
  frame-rate cap (the console's is 30), Ultrawide (more of the scene at the sides of a 21:9 window instead of
  black bars), and a profile name. A window that is not 16:9 now shows the picture at 16:9 with bars instead of
  stretching it. There is no draw-distance setting: the game's own detail-switch settings had no visible effect.

- **HDR output (optional, off by default).** On a display with Windows "Use HDR" turned on, F1 > Display >
  HDR output switches the window to an HDR (scRGB) picture. The game's picture sits at a paper-white level you
  choose (default 200 nits), and its brightest parts (fire, lights, bright sky) are stretched up to the peak you
  set (default 1000 nits). The game itself renders for an SDR TV, so this expands its finished image; set the
  peak equal to paper white for no boost.

- **Keyboard, mouse and controller remapping.** F1 > Controls: every action can be rebound to a key or mouse
  button, and controller buttons can be swapped or turned off.

- **Brightness fixed.** Every map looked too dark, with black shadows. The game asks the console what kind of
  display it is connected to and sets its final colour curve to match. We said "TV" (BT.709), so it converted
  each frame into a TV signal, which a PC monitor shows much darker. It is now told the display is sRGB, like
  a PC monitor: frames are about twice as bright, and shadow detail is back (all 10 maps re-tested).

- **30 fps in missions.** After each batch of drawing the game asks the graphics side to raise an interrupt,
  then waits until its interrupt handler has cleared a flag in memory. The graphics side, while idle, only
  checked for new commands and slept in 0.3 ms steps, so each of about 110 such round trips per frame cost
  about 0.3 ms. It now also wakes the moment the flag is cleared. Mission 1 went from about 19 to 30 fps.

- **All story missions load.** A test sweep started each mission map from a save (`tools/save_map.py`); all
  of them reach gameplay without a crash.

- **HD Texture Pack.** Disc 2 carries it as a content package. The game finds it, but only switches its texture
  streams to it after an "install" step that never runs when the two discs are merged. The runtime now
  sends that one command after the game's own pack check, so the pack mounts and its textures stream.

- **Disc 2 missions load.** The game only opens files listed in its file table (`_dvd.layout`), and each disc
  has its own. The merged folder had disc 1's table, so every disc 2 mission crashed while loading. The two
  tables are now merged (`tools/layout_merge.py`, done by `tools/disc_merge.py`).
- **Saves load.** After each save the game deletes a lock file; that delete request wasn't handled, so the lock
  stayed and every start treated the save as broken and began a new game. Deleting now works.
- **Test runs from a save.** `tools/save_run.sh` starts a run from a saved checkpoint, and `tools/save_map.py`
  makes a copy of a save that resumes in another mission, so any mission can be tested about two minutes after
  boot instead of after a 25-minute route.

- **The world draws.** Blacklist decides what to draw with a test that runs on the graphics chip: it draws the
  big objects' depth, shrinks it down step by step, then draws one dot per object to check whether that object
  is hidden. The CPU reads the results back from memory. On the Xbox 360 those results reach memory through a
  feature called memory export, which our shader translator didn't support, so every object looked hidden and
  only the sky was drawn. Memory export, the depth copies and the depth pyramid are now in.
- **Correct lighting and exposure.** The sky was blown out and a pale band crossed the screen. Fixes: the
  graphics chip's exponent scaling on render targets and copies, and pixel shaders that write their own depth
  (that depth was being thrown away).
- **Split-screen tiles.** The game draws its main scene in two halves, side by side, to fit the Xbox 360's small
  on-chip memory. The right half was copied to the wrong place.
- **Speed: about 5 to 24 fps.** The game waits on the graphics side about 70 times a frame. Each wait used to
  cost a few milliseconds of polling; now the threads wake each other right away.
- **Audio.** The game drives the Xbox 360 audio chip directly; those commands now reach our audio decoder.
- **Memory reporting.** The free memory the game is told about now matches a real 512 MB console (it was copied
  from the Xenia emulator, 768 MB), and small memory requests use 4 KB pages like the console's. These are
  correct, but they did not fix the Paladin load on their own.
- **Memory leak (the Paladin out-of-memory).** The engine's allocator gives a big block back to the system only
  after asking the system about that block's memory region. That question (`NtQueryVirtualMemory`) was not
  answered, so every big loading buffer the game freed (about 600 KB each, over a gigabyte in total) stayed
  taken. With the answer in place the first mission needs about 355 MB instead of about 1.2 GB.

## Installing and playing

Once a release is out, download `BlacklistRecomp-Setup-<version>.exe` from a release page above and run it. It is
the installer and the launcher in one program. Pick your discs and the title update; it builds the game from them.

<img src="docs/screens/launcher.jpg" alt="The launcher" width="49%"> <img src="docs/screens/launcher_install.jpg" alt="Installing from the discs" width="49%">

What you need, from your own Xbox 360 copy:

| Input | File |
| --- | --- |
| Disc 1 | `Tom Clancy's Splinter Cell - Blacklist (USA, Europe) (En,Fr,Es,Nl,Sv,No,Da) (Disc 1) (Campaign Part 1 & Multiplayer).iso` |
| Disc 2 | `Tom Clancy's Splinter Cell - Blacklist (USA, Europe) (En,Fr,Es,Nl,Sv,No,Da) (Disc 2) (Campaign Part 2 & HD Texture Pack).iso` |
| Title Update 3 | `tu00000005_00000000`, from the folder `555308B6 B0000` (`tu00000003_00000000`, `tu00000004_00000000` or `tu00000007_00000000` work too) |

- Disc images (.iso) or folders extracted from them both work. Picking the discs the wrong way round is fine:
  the installer swaps them.
- The installer checks the rebuilt game code against a known hash, so a wrong disc or title update stops with a
  message instead of a broken install.
- The launcher also has the video and control settings (the same ones as the in-game F1 menu), and
  VERIFY INTEGRITY checks an install. The window can be resized; double-click a command slot to rename it.
- Headless use: `BlacklistRecomp-Setup.exe --install --disc1 <iso> --disc2 <iso> --tu <file> --dir <folder>`.

### RecompLauncher

`BlacklistRecomp-<version>-Windows-x64.zip` has the setup and `recomplauncher.json`. RecompLauncher asks for the
same three files, runs the setup with `--prepare`, and starts the game with `--play`.

### Updates

The game and the launcher both check the forge for a newer release. The game shows it in the F1 menu (Update tab);
the launcher shows it in the header. Either one downloads the new setup and installs it over the old program.
Game data, settings and saves stay. RecompLauncher installs bring their own updates.

For maintainers: bump `VERSION`, run `toolsuild_release.bat`, then `tools/publish.sh <version> <notes.md>`.

## How it's built

- `tools/recomp.sh` translates the game's code (`config/bl_config.toml`) with XenonRecomp into `generated/`.
- `runtime/` is the PC side: the Xbox 360 system functions the game calls (files, threads, memory, audio, input,
  saves), and the graphics: a command processor that reads the game's GPU commands and a Direct3D 11 renderer.
- The two discs and the title update are merged by the installer (`tools/launcher/`, the C++ version of
  `tools/disc_merge.py`); disc 1 with the title update gives the game code the recompiler was built against.

## Tools

- `SCDA_DUMP_FRAME=<n,...>` and `SCDA_DUMP_BACKBUFFER=1`: save those frames as images.
- `SCDA_AUTOPRESS="<frame>:<button>,..."`: press controller buttons at given frames (test routes).
  Routes can also wait for events: `wait:log:<text>` waits for a runtime log line containing the text (a file
  open, a save read), `wait:draws:<n>` for a frame with at least n draws (a level is on screen); `+<frames>:<button>`
  then presses that many frames after the wait fired. Example: `850:A,wait:log:SC6:\sc6_save.sav,+600:A`.
  `@<file>` reads the route from a file, one entry per line.
- `SCDA_TRACE_FRAME=<n>`: log every draw and copy of one frame. `SCDA_PIXEL_WATCH=<frame>,<x>,<y>`: log every
  draw that changes one pixel (add `SCDA_PIXEL_WATCH_DEPTH=1` for its depth).
- `SCDA_MEMTRACK=1`: track every engine heap allocation by memory category and by caller, logged every 20 s
  and when it passes 256/384/512/768/1024 MB; `tools/memtrack_report.py <log>` prints the timeline (heap vs
  what the Gear allocator took from the system) and names the callers holding or churning the most memory.
- Tracy profiler zones (`-DBL_TRACY=ON`), see `docs/PERF.md`.
- `tools/name_transfer.py`: names about 9,000 functions by matching them with the PS3 version.
