"""Build runtime/src/prompts_table.inc from the game's Default/dynamicflash.umd.

usage: python -I tools/prompts/icon_table.py <game folder> > runtime/src/prompts_table.inc

The UI package holds every button icon as an embedded DDS (DXT5, level 0 little-endian). The renderer
hashes a texture's level-0 DXT blocks in the same order (BlockLinearHash: untiled, endian-swapped), so
FNV-1a 64 of the DDS level 0 is the hash the runtime sees. Icons are listed here by that hash (found
by decoding all of them and naming them by eye, 2026-12-03); the script checks every one is still in
the package. Each Xbox icon names the game's own PS3 icon that replaces it (0: drawn by prompts.cpp,
for Back/Start, which are SHARE/CREATE and OPTIONS on PS4/PS5).
"""
import struct
import sys
import zlib


def inflate_all(data):
    out = bytearray()
    pos = 0
    while True:
        j = data.find(b"\x78\xda", pos)
        if j < 0:
            return bytes(out)
        d = zlib.decompressobj()
        try:
            r = d.decompress(data[j:])
        except zlib.error:
            pos = j + 1
            continue
        if not d.eof:
            pos = j + 1
            continue
        out += r
        pos = len(data) - len(d.unused_data)


def fnv(b):
    h = 0xCBF29CE484222325
    for x in b:
        h = ((h ^ x) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def dds_hashes(b):
    found = {}
    i = 0
    while True:
        j = b.find(b"DDS |", i)
        if j < 0:
            return found
        i = j + 4
        _, _, h, w = struct.unpack_from("<4I", b, j + 4)
        if w == h and w in (32, 64) and b[j + 84:j + 88] == b"DXT5":
            found.setdefault(fnv(b[j + 128:j + 128 + w * h]), w)


# (xbox hash, name, PS3 icon hash); filled in from the session that identified them.
ICONS = [
    (0xA87FC8C24F77CFF1, "button_a", 0x987DA678B87DBB4D),  # 24
    (0x3038ECC4D3654CA7, "button_a", 0x987DA678B87DBB4D),  # 29
    (0x447D5B928866F6A8, "button_a", 0x987DA678B87DBB4D),  # 47
    (0xC0E5709F9E88133A, "button_lb", 0xD2D3FB868A33CDE4),  # 30
    (0x8FF9E5C2F69A1B4E, "button_rb", 0x93476F7D8FE318E5),  # 31
    (0x2EE8F5B10DA2AE6A, "button_b", 0x5490EEF39C60D4B6),  # 35
    (0x13421E03337B3C58, "button_y", 0x4B29F81142399724),  # 36
    (0xD15C34EBBD8C1A85, "button_ls", 0x9734FA5A8BF4579D),  # 145
    (0x50E66A8452547CBD, "button_a", 0x987DA678B87DBB4D),  # 146
    (0x9009EEABC09E83C5, "button_rs_press", 0x8F010DF5A0B00ADD),  # 147
    (0x24E7E63D2FFA14B6, "button_rt", 0x4781F791F43DB8CF),  # 148
    (0x7C71A5F9709DC37E, "button_lt", 0x01FFD4817ACF5C6D),  # 149
    (0x2CB65F60A0B62ACB, "button_d_u", 0x0AC4E3EDA365A6D3),  # 150
    (0xA5AB03457A4BFDCF, "button_d_r", 0x3EB3EB83027D045F),  # 151
    (0x0910B60B125076A2, "button_d_d", 0x755D94E41F478203),  # 152
    (0x1851B8650D768E9E, "button_d_l", 0x18081D46DBFCA166),  # 153
    (0x7B8AC9D9B78BFB3F, "button_b", 0x5490EEF39C60D4B6),  # 154
    (0xC9FE4F921ABC25FA, "button_x", 0x1C4A5BACF46200CA),  # 155
    (0x5ED4C04360DA16E3, "button_y", 0x4B29F81142399724),  # 156
    (0xC0CF869DFD477DBF, "button_lb", 0xD2D3FB868A33CDE4),  # 157
    (0xE7118EA1C29E6087, "button_rb", 0x93476F7D8FE318E5),  # 158
    (0xE75AEC2378DF9191, "button_back", 0x0000000000000000),  # 159
    (0x7B05140AB5F8F54E, "button_start", 0x0000000000000000),  # 160
    (0x764B1110819A5728, "button_ls_press", 0xAD5E3E26CC8A6AB3),  # 161
    (0x6ACB579C35C4DCEE, "button_rs", 0x15F91CD27F9F16D7),  # 162
    (0xC5F890AA9725E569, "button_d_l_r", 0x0272DD078F6ACAF0),  # 163
    (0xD10B62A91F7F50F2, "button_ls", 0x9734FA5A8BF4579D),  # 352
    (0xB60CB7E7C7807B14, "button_d", 0x0F592C4AFFD29E87),  # 353
    (0x1E4928DAC9787D47, "button_a", 0x987DA678B87DBB4D),  # 354
    (0x5654D8284F3DBD41, "button_rs", 0x15F91CD27F9F16D7),  # 355
    (0x6D398A21B31227FE, "button_rt", 0x4781F791F43DB8CF),  # 356
    (0x9A4B099898EFE38E, "button_lt", 0x01FFD4817ACF5C6D),  # 357
    (0x69A267AE229CC4B0, "button_d_u", 0x0AC4E3EDA365A6D3),  # 358
    (0xF4EC895E43C43F7A, "button_d_r", 0x3EB3EB83027D045F),  # 359
    (0x2CCED67563135753, "button_d_d", 0x755D94E41F478203),  # 360
    (0xA53B355FECA00B03, "button_d_l", 0x18081D46DBFCA166),  # 361
    (0xD91E37765D997DF5, "button_b", 0x5490EEF39C60D4B6),  # 362
    (0x12D2FA43DD648D49, "button_x", 0x1C4A5BACF46200CA),  # 363
    (0x1BA17C1047EA405E, "button_y", 0x4B29F81142399724),  # 364
    (0x2966E7222F7A34A6, "button_lb", 0xD2D3FB868A33CDE4),  # 365
    (0x1632B31F601106E0, "button_rb", 0x93476F7D8FE318E5),  # 366
    (0xBFA824613ED26179, "button_back", 0x0000000000000000),  # 367
    (0xD499DF643361DEE2, "button_start", 0x0000000000000000),  # 368
    (0x86F01E2F18B79D0F, "button_ls", 0x9734FA5A8BF4579D),  # 369
    (0x327DDEC30448883E, "button_d_l_r", 0x0272DD078F6ACAF0),  # 372
    (0x0BC06670DE01DB18, "button_ls", 0x9734FA5A8BF4579D),  # 394
    (0x345CB3E6292F32E0, "button_d", 0x0F592C4AFFD29E87),  # 395
    (0x370150A40B5C429F, "button_a", 0x987DA678B87DBB4D),  # 396
    (0x6F8B0444601D66A2, "button_rs", 0x15F91CD27F9F16D7),  # 397
    (0x05932DBB2EE11ACA, "button_rt", 0x4781F791F43DB8CF),  # 398
    (0xBA58F1FF240FF509, "button_lt", 0x01FFD4817ACF5C6D),  # 399
    (0xC41F684C5CDFE2A7, "button_d_u", 0x0AC4E3EDA365A6D3),  # 400
    (0xF4FFC87C0EE20701, "button_d_r", 0x3EB3EB83027D045F),  # 401
    (0x4086E8A9DCFCA1D4, "button_d_d", 0x755D94E41F478203),  # 402
    (0x5012CF2A8E36882F, "button_d_l", 0x18081D46DBFCA166),  # 403
    (0x17A7E91E121C0392, "button_b", 0x5490EEF39C60D4B6),  # 404
    (0x3C406E92276C20E7, "button_x", 0x1C4A5BACF46200CA),  # 405
    (0x79E6EC8C727E58B9, "button_y", 0x4B29F81142399724),  # 406
    (0x620749A3EE8EE624, "button_lb", 0xD2D3FB868A33CDE4),  # 407
    (0x947CA239DF33BBA6, "button_rb", 0x93476F7D8FE318E5),  # 408
    (0xF86360FEB2A63A41, "button_back", 0x0000000000000000),  # 409
    (0x73CAFCD8BE3C6115, "button_start", 0x0000000000000000),  # 410
    (0x6DBB7361595F4291, "button_d_l_r", 0x0272DD078F6ACAF0),  # 411
]

if __name__ == "__main__":
    data = inflate_all(open(sys.argv[1] + "/Default/dynamicflash.umd", "rb").read())
    have = dds_hashes(data)
    print("// Generated by tools/prompts/icon_table.py from Default/dynamicflash.umd: { name, width, height, hash, ps hash }.")
    for h, name, ps in ICONS:
        assert h in have and (ps == 0 or ps in have), name
        print('{ "%s", %d, %d, 0x%016XULL, 0x%016XULL },' % (name, have[h], have[h], h, ps))
