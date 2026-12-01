# Performance kit

Goal: measure the game the same way on every build and every PC (Windows now, Linux later), find what costs
time, and see stutter causes by name.

## Pieces

| Piece | What it does |
|---|---|
| `runtime/include/perf.h` | Markers in the runtime code: `BL_ZONE("name")` times a block, `BL_FRAME()` marks a presented frame, `BL_THREAD_NAME`, `BL_PLOT`. They compile to nothing in normal builds. |
| Tracy (`external/tracy`, v0.11.1) | Open-source profiler (Windows + Linux). With `-DBL_TRACY=ON` the game streams the markers to it. Costs nothing until a profiler connects (`TRACY_ON_DEMAND`). |
| `tools/bench.sh` | One command: run the game, record a trace, write the report. |
| `tools/perf_report.py` | Turns a trace into numbers: average fps, 1% / 0.1% lows, frame-time p50/p90/p99/max, every hitch with what overlapped it (shader compile, file read, GPU command processing, audio decode), top zones. `--compare A.json B.json` puts two runs side by side. |
| Existing sampler (`SCDA_PROFILE=<start s>:<duration s>`) | Samples every thread ~1000x/s and prints the hottest host functions (Windows, needs the PDB). |

Zones in the runtime today: `guest wait` (every guest kernel wait, `TitleWait`), `cp tick` (GPU command
processor batches, plus a `cp packets` plot), `present`, `shader compile`, `file read` (`NtReadFile`),
`xma decode`. Guest threads are named `guest <id>`, the GPU thread `gpu command processor`.

## Use

Build once with Tracy:

```
cmake runtime/build -DBL_TRACY=ON && cmake --build runtime/build
```

Run a benchmark (game on the second monitor, 60 s trace):

```
sh tools/bench.sh before_fix 60
sh tools/bench.sh after_fix 60
python -I tools/perf_report.py --compare out/perf/before_fix.json out/perf/after_fix.json
```

To look at a trace by hand, open `out/perf/<name>.tracy` in the Tracy GUI (`tracy-profiler`, version 0.11.1,
from the Tracy GitHub releases). Or connect the GUI to a running game instead of `bench.sh`.

Tools build (once): `scratch/build_tracy_tools.bat` builds `tracy-capture` and `tracy-csvexport` from
`external/tracy` (needs `-DCMAKE_POLICY_VERSION_MINIMUM=3.5` with CMake 4, for Tracy's freetype).

## First result (test bed: this runtime + Conviction's lifted code, 2026-12-01)

60 s from boot: 29.8 fps average, 1% low 15.5, p50 33.1 ms; 2 hitches at load (448 ms, 64 ms).
16.6 million `guest wait` calls (mean 50 us): the game polls with very short waits, so wait handling is a
prime place to look for CPU time once Blacklist runs.

## Next

- A fixed, scripted route (pad input by time) so runs compare like for like.
- Guest-aware names: map hot host functions back to guest functions with the names from
  `tools/name_transfer.py`.
- GPU timing zones (Tracy D3D11 now, Vulkan for the Linux port).
