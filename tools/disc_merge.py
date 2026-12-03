#!/usr/bin/env python3
"""Merge the two Xbox 360 discs of Blacklist into one game folder, so the recomp never needs a disc swap.

    python -I tools/disc_merge.py DISC1 DISC2 --out assets/game [--dry-run]

DISC1 / DISC2: an XDVDFS image (.iso, any of the XGD layouts tools/pe_ppc_inspect.py knows) or an already
extracted folder. Files are copied to --out (paths keep their case). A path on both discs:
  same size and SHA-1   copied once ("shared")
  different contents    disc 1's copy goes to --out, disc 2's to <out>/../disc_merge_conflicts/disc2/<path>,
                        and the path is listed as a CONFLICT: decide by hand which one the game needs.
_dvd.layout (the game's file table) is the exception: --out gets both discs' entries (tools/layout_merge.py),
disc 1's original is kept as <out>/../disc_merge_conflicts/_dvd.layout.disc1.
Report (also written to <out>/../disc_merge_report.txt): counts, every .xex/.xexp on either disc, top-level
folders per disc, conflicts, files only on disc 2 (what disc 2 adds). Stdlib only.
"""
import argparse
import hashlib
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pe_ppc_inspect import SECTOR, find_xdvd, walk_dir  # noqa: E402


class Source:
    """One disc: an XDVDFS image or a folder. files: {relpath with '/': size}."""

    def __init__(self, path):
        self.path = path
        self.iso = os.path.isfile(path)
        self.files = {}
        if self.iso:
            self.f = open(path, "rb")
            hit = find_xdvd(self.f)
            if not hit:
                sys.exit(f"{path}: no XDVDFS volume at the known XGD offsets")
            self.base, rsec, rsize = hit
            self.sec = {}
            for p, s, n, d in walk_dir(self.f, self.base, rsec, rsize):
                if not d:
                    self.files[p] = n
                    self.sec[p] = s
        else:
            for root, _dirs, names in os.walk(path):
                for nm in names:
                    full = os.path.join(root, nm)
                    rel = os.path.relpath(full, path).replace(os.sep, "/")
                    self.files[rel] = os.path.getsize(full)

    def chunks(self, rel):
        if self.iso:
            self.f.seek(self.base + self.sec[rel] * SECTOR)
            left = self.files[rel]
            while left:
                b = self.f.read(min(left, 1 << 20))
                if not b:
                    raise IOError(f"{self.path}: short read in {rel}")
                left -= len(b)
                yield b
        else:
            with open(os.path.join(self.path, rel), "rb") as f:
                while True:
                    b = f.read(1 << 20)
                    if not b:
                        return
                    yield b

    def sha1(self, rel):
        h = hashlib.sha1()
        for b in self.chunks(rel):
            h.update(b)
        return h.hexdigest()

    def copy(self, rel, dst):
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "wb") as o:
            for b in self.chunks(rel):
                o.write(b)


def lower_map(files):
    """Xbox paths are case-insensitive: match disc 1 and disc 2 entries by lower-cased path."""
    return {p.lower(): p for p in files}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("disc1")
    ap.add_argument("disc2")
    ap.add_argument("--out", default=os.path.join("assets", "game"))
    ap.add_argument("--dry-run", action="store_true", help="report only, copy nothing")
    a = ap.parse_args()

    d1, d2 = Source(a.disc1), Source(a.disc2)
    m1, m2 = lower_map(d1.files), lower_map(d2.files)
    only1 = sorted(m1[k] for k in m1.keys() - m2.keys())
    only2 = sorted(m2[k] for k in m2.keys() - m1.keys())
    both = sorted(m1.keys() & m2.keys())
    shared, conflicts = [], []
    for k in both:
        p1, p2 = m1[k], m2[k]
        if d1.files[p1] == d2.files[p2] and d1.sha1(p1) == d2.sha1(p2):
            shared.append(p1)
        else:
            conflicts.append((p1, d1.files[p1], d2.files[p2]))

    rep = []
    w = rep.append
    w(f"disc 1: {a.disc1} ({'image' if d1.iso else 'folder'}), {len(d1.files)} files, "
      f"{sum(d1.files.values()) / 2**30:.2f} GiB")
    w(f"disc 2: {a.disc2} ({'image' if d2.iso else 'folder'}), {len(d2.files)} files, "
      f"{sum(d2.files.values()) / 2**30:.2f} GiB")
    w(f"only on disc 1: {len(only1)}, only on disc 2: {len(only2)}, shared (identical): {len(shared)}, "
      f"CONFLICTS (same path, different data): {len(conflicts)}")
    for tag, src in (("disc 1", d1), ("disc 2", d2)):
        tops = sorted({p.split("/")[0] + ("/" if "/" in p else "") for p in src.files})
        w(f"{tag} top level: {', '.join(tops[:40])}{' ...' if len(tops) > 40 else ''}")
        xex = sorted(p for p in src.files if p.lower().endswith((".xex", ".xexp")))
        w(f"{tag} executables: {', '.join(xex) if xex else '(none)'}")
    for p1, n1, n2 in conflicts:
        w(f"CONFLICT {p1}: disc 1 {n1} bytes, disc 2 {n2} bytes")
    w("only on disc 2 (first 200):")
    for p in only2[:200]:
        w(f"  {p} ({d2.files[m2[p.lower()]]} bytes)")
    text = "\n".join(rep)
    print(text)

    if a.dry_run:
        return
    out = os.path.abspath(a.out)
    parent = os.path.dirname(out)
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(parent, "disc_merge_report.txt"), "w", encoding="utf-8") as f:
        f.write(text + "\n")
    n = 0
    for p in only1 + shared + [c[0] for c in conflicts]:
        d1.copy(p, os.path.join(out, p))
        n += 1
    for p in only2:
        d2.copy(p, os.path.join(out, p))
        n += 1
    for p1, _n1, _n2 in conflicts:
        d2.copy(m2[p1.lower()], os.path.join(parent, "disc_merge_conflicts", "disc2", p1))
    print(f"copied {n} files to {out}" + (f"; {len(conflicts)} disc-2 conflict copies in "
                                          f"{os.path.join(parent, 'disc_merge_conflicts')}" if conflicts else ""))
    # The file table must list both discs' files, or every disc 2 map gets a null file reader (tools/layout_merge.py).
    lay1 = next((p for p, _n1, _n2 in conflicts if p.lower() == "_dvd.layout"), None)
    if lay1:
        merged = os.path.join(out, lay1)
        disc1_copy = os.path.join(parent, "disc_merge_conflicts", "_dvd.layout.disc1")
        os.replace(merged, disc1_copy)
        subprocess.run([sys.executable, "-I", os.path.join(os.path.dirname(os.path.abspath(__file__)), "layout_merge.py"),
                        disc1_copy, os.path.join(parent, "disc_merge_conflicts", "disc2", lay1), merged], check=True)
    extract_content_packages(out)


def extract_content_packages(out):
    """Disc 2's HD Texture Pack is an STFS content package (type 2) under Content/. The runtime reads it extracted:
    <out>/content_packages/00000002/<package name> (+ <package name>.header), made by tools/stfs/tu_extract.exe."""
    src = os.path.join(out, "Content", "0000000000000000", "555308B6", "00000002")
    tool = os.path.join(os.path.dirname(os.path.abspath(__file__)), "stfs", "tu_extract.exe")
    if not os.path.isdir(src):
        return
    for name in sorted(os.listdir(src)):
        pkg, dst = os.path.join(src, name), os.path.join(out, "content_packages", "00000002", name)
        if not os.path.isfile(pkg) or os.path.isdir(dst):
            continue
        if not os.path.isfile(tool):
            print(f"content package {name} not extracted: build tools/stfs (build.bat) and run this again")
            continue
        print(f"extracting content package {name} (HD Texture Pack) to {dst}")
        subprocess.run([tool, pkg, dst], check=True, stdout=subprocess.DEVNULL)


if __name__ == "__main__":
    main()
