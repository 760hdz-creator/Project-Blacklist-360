"""Levels of a SCDA_DUMP_AUDIO capture (6-channel float WAV, 48 kHz): per-window RMS and peak per
channel and of the runtime's stereo downmix, in dBFS. Usage: audio_levels.py file.wav [window_s]"""
import sys

import numpy as np

path = sys.argv[1]
win = float(sys.argv[2]) if len(sys.argv) > 2 else 5.0
raw = np.fromfile(path, dtype="<f4", offset=44)
raw = raw[: len(raw) // 6 * 6].reshape(-1, 6)
k = 0.7071
left = raw[:, 0] + k * raw[:, 2] + k * raw[:, 4]
right = raw[:, 1] + k * raw[:, 2] + k * raw[:, 5]
n = int(48000 * win)


def db(x):
    return 20 * np.log10(max(float(x), 1e-9))


print(f"{len(raw) / 48000:.1f} s")
print(" t(s)   RMS FL  FR   C  LFE  BL  BR | stereo RMS  peak  clip%")
for i in range(0, len(raw), n):
    seg = raw[i : i + n]
    l, r = left[i : i + n], right[i : i + n]
    rms = np.sqrt((seg**2).mean(0))
    st = np.concatenate([l, r])
    print(f"{i / 48000:5.0f} " + " ".join(f"{db(v):4.0f}" for v in rms)
          + f" | {db(np.sqrt((st**2).mean())):6.1f} {db(np.abs(st).max()):6.1f} {100 * (np.abs(st) > 1).mean():5.2f}")
