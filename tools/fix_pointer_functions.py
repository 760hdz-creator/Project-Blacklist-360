"""Add functions that are only reached through a pointer in data (vtables, callback tables) to config/bl_config.toml.

XenonRecomp finds functions through .pdata and direct calls; a leaf function whose only use is a pointer stored in
.rdata/.data is folded into the function before it, and the first indirect call to it stops the game with
"indirect call to unmapped guest address" (Blacklist first boot: 0x8364F738). A data word is taken as a function
start when it points into code, is not a known start, and the instruction before it ends a function (blr, an
unconditional b, or 0 padding). Entries go into a `# BEGIN pointer functions` block inside the functions array,
sized up to the next known start. Rerun tools/recomp.sh afterwards.

Only addresses listed in config/bl_pointer_functions.txt are added: the heuristic scan alone is too loose (adding
all 47 of its Blacklist hits broke a function and the game asked for a 2.1 GB allocation at boot). The scan is
printed as a list of candidates to check when the runtime reports an unmapped indirect call.

usage: python -I tools/fix_pointer_functions.py
"""
import bisect
import re
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CFG = ROOT / "config" / "bl_config.toml"
IMG = ROOT / "assets" / "game1" / "default.img"
MAP = ROOT / "generated" / "ppc_func_mapping.cpp"
BASE = 0x82000000
CODE = (0x824C0000, 0x83E5C300)                                 # .text + BINK + RADCODE (TU3)
DATA = ((0x82000600, 0x3F6554), (0x83E65C00, 0x29F590))         # .rdata, .data
CURATED = ROOT / "config" / "bl_pointer_functions.txt"
BEGIN, END = "# BEGIN pointer functions (tools/fix_pointer_functions.py)", "# END pointer functions"


def main():
    img = IMG.read_bytes()
    starts = sorted(int(a, 16) for a in re.findall(r"\{ 0x([0-9A-F]+), sub_", MAP.read_text()))
    known = set(starts)

    def word(a):
        return struct.unpack_from(">I", img, a - BASE)[0]

    found = set()
    for lo, size in DATA:
        for a in range(lo, lo + size - 3, 4):
            v = word(a)
            if CODE[0] <= v < CODE[1] and not v & 3 and v not in known:
                p = word(v - 4)
                if p in (0x4E800020, 0) or ((p >> 26) == 18 and not p & 1):
                    found.add(v)

    curated = {int(l.split()[0], 16) for l in CURATED.read_text().splitlines() if l.strip() and not l.startswith("#")}
    print(f"scan candidates (not added unless listed in {CURATED.name}): {len(found)}")
    found = {a for a in curated if a not in known} | (found & curated)

    text = CFG.read_text()
    m = re.search(re.escape(BEGIN) + r"(.*?)" + re.escape(END), text, re.S)
    sizes = {}
    if m:
        for a, s in re.findall(r"address = 0x([0-9A-F]+), size = 0x([0-9A-F]+)", m.group(1)):
            if int(a, 16) in curated:
                sizes[int(a, 16)] = int(s, 16)
    for t in found:
        i = bisect.bisect_right(starts, t)
        sizes[t] = (starts[i] if i < len(starts) else t + 4) - t
    body = "\n".join(f"    {{ address = 0x{a:X}, size = 0x{s:X} }}," for a, s in sorted(sizes.items()))
    block = f"{BEGIN}\n{body}\n{END}"
    if m:
        text = text.replace(m.group(0), block)
    else:
        anchor = "]\n# END functions"
        assert anchor in text, "functions block not found"
        text = text.replace(anchor, block + "\n" + anchor)
    CFG.write_text(text)
    print(f"pointer-only functions: {len(found)} new, {len(sizes)} in block")


if __name__ == "__main__":
    main()
