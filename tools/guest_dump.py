"""Read an SCDA_DUMP_GUEST file (frame_capture.cpp DumpGuestMemory) and search it.

usage: python -I tools/guest_dump.py <dump> find <text> [...]      ASCII and UTF-16BE hits with guest addresses
       python -I tools/guest_dump.py <dump> save <addr> <len> <out> raw bytes at a guest address

Format: per region u32 guest address (little-endian, host order), then a WritePacked record:
u64 raw size, u64 stored size (0 = raw bytes follow), then XPRESS_HUFF data (Windows Compression API).
Reverse-engineering aid; the output is game data: keep it under _run/ (git-ignored), never commit it.
"""
import ctypes
import struct
import sys

COMPRESS_ALGORITHM_XPRESS_HUFF = 4
cabinet = ctypes.WinDLL("cabinet")


def decompress(data, raw):
    handle = ctypes.c_void_p()
    if not cabinet.CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, None, ctypes.byref(handle)):
        raise OSError("CreateDecompressor failed")
    out = ctypes.create_string_buffer(raw)
    got = ctypes.c_size_t()
    ok = cabinet.Decompress(handle, data, ctypes.c_size_t(len(data)), out, ctypes.c_size_t(raw), ctypes.byref(got))
    cabinet.CloseDecompressor(handle)
    if not ok:
        raise OSError("Decompress failed")
    return out.raw[: got.value]


def regions(path):
    with open(path, "rb") as f:
        while True:
            head = f.read(4)
            if len(head) < 4:
                return
            at = struct.unpack("<I", head)[0]
            raw, stored = struct.unpack("<QQ", f.read(16))
            data = f.read(stored) if stored else f.read(raw)
            yield at, decompress(data, raw) if stored else data


def main():
    path, cmd = sys.argv[1], sys.argv[2]
    if cmd == "find":
        needles = []
        for t in sys.argv[3:]:
            needles.append((t, t.encode()))
            needles.append((t + " (utf16be)", "".join("\0" + c for c in t).encode("latin1")))
        for at, data in regions(path):
            for name, n in needles:
                pos = data.find(n)
                count = 0
                while pos >= 0 and count < 20:
                    print(f"{at + pos:08X} {name}")
                    pos = data.find(n, pos + 1)
                    count += 1
    elif cmd == "save":
        want, length, out = int(sys.argv[3], 16), int(sys.argv[4], 0), sys.argv[5]
        for at, data in regions(path):
            if at <= want < at + len(data):
                with open(out, "wb") as f:
                    f.write(data[want - at: want - at + length])
                print(f"saved {length} bytes at {want:08X} -> {out}")
                return
        print("address not in the dump")


if __name__ == "__main__":
    main()
