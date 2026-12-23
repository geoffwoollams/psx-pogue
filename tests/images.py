#!/usr/bin/env python3
"""Makes small disc images for tests/run.sh, so that no game is needed: images.py FOLDER

The PlayStation ones hold a program of our own that fills the screen with a colour that changes."""
import os
import struct
import sys
import zlib

out = sys.argv[1]


def program():
    """A PS-X EXE: resets the GPU, shows a 320x240 picture for PAL, and fills it with one more colour each time round."""
    def i(op, rs, rt, value): return op << 26 | rs << 21 | rt << 16 | value & 0xFFFF
    t0, t1, t2, s0 = 8, 9, 10, 16
    lui, ori, addiu, sw, bne = 15, 13, 9, 43, 5
    code = [
        i(lui, 0, t0, 0x1F80), i(sw, t0, 0, 0x1814),
        i(lui, 0, t1, 0x0300), i(sw, t0, t1, 0x1814),
        i(lui, 0, t1, 0x0800), i(ori, t1, t1, 0x0009), i(sw, t0, t1, 0x1814),
        i(lui, 0, s0, 0x0220), i(ori, s0, s0, 0x40FF),
    ]
    loop = len(code)
    code += [
        i(sw, t0, s0, 0x1810), i(sw, t0, 0, 0x1810),
        i(lui, 0, t1, 0x00F0), i(ori, t1, t1, 0x0140), i(sw, t0, t1, 0x1810),
        i(addiu, s0, s0, 0x0100), i(lui, 0, t2, 4),
        i(addiu, t2, t2, -1), i(bne, t2, 0, -2), 0,
    ]
    code += [i(4, 0, 0, loop - len(code) - 1), 0]
    body = b"".join(struct.pack("<I", w) for w in code).ljust(2048, b"\0")
    head = bytearray(2048)
    head[:8] = b"PS-X EXE"
    struct.pack_into("<IIII", head, 0x10, 0x80010000, 0, 0x80010000, len(body))
    struct.pack_into("<I", head, 0x30, 0x801FFF00)
    return bytes(head) + body


def both(value): return struct.pack("<I", value) + struct.pack(">I", value)


def entry(name, sector, size, folder=False):
    data = bytes([0, 0]) + both(sector) + both(size) + bytes(7) + bytes([2 if folder else 0, 0, 0, 1, 0, 0, 1])
    data += bytes([len(name)]) + name
    data += bytes(len(data) % 2)
    return bytes([len(data)]) + data[1:]


def sectors(files, boot=b"PLAYSTATION", folder=2048):
    """An ISO 9660 disc of these files, in one folder, as sectors of 2048 bytes. PlayStation 2 discs give the size of
    their folder as it is, others in whole sectors"""
    at, places, bodies = 24, [], []
    for name, data in files:
        places.append(entry(name + b";1", at, len(data)))
        count = max(1, -(-len(data) // 2048))
        bodies.append(data.ljust(count * 2048, b"\0"))
        at += count
    root = entry(b"\0", 20, folder, True)
    descriptor = bytearray(2048)
    descriptor[:8] = b"\1CD001\1\0"
    descriptor[8:40] = boot.ljust(32)
    descriptor[40:72] = b"TEST".ljust(32)
    descriptor[80:88] = both(at + 150)
    descriptor[128:132] = struct.pack("<H", 2048) + struct.pack(">H", 2048)
    # the BIOS finds folders by the path table, in sector 22
    table = struct.pack("<BBIHH", 1, 0, 20, 1, 0)
    descriptor[132:140] = both(len(table))
    descriptor[140:144] = struct.pack("<I", 22)
    descriptor[156:156 + len(root)] = root
    end = bytearray(2048)
    end[:7] = b"\xffCD001\1"
    system = bytearray(2048 * 16)
    system[4 * 2048:4 * 2048 + 64] = b"          Licensed  by          Sony Computer Entertainment Euro"
    data = bytes(system) + bytes(descriptor) + bytes(end) + bytes(2048 * 2)
    data += (root + entry(b"\1", 20, 2048, True) + b"".join(places)).ljust(2048, b"\0")
    data += bytes(2048) + table.ljust(2048, b"\0") + bytes(2048)
    data += b"".join(bodies) + bytes(2048 * 600)
    return [data[i:i + 2048] for i in range(0, len(data), 2048)]


def raw(data):
    """As a .bin has them: 2352 bytes, mode 2"""
    def bcd(n): return n // 10 << 4 | n % 10
    whole = b""
    for n, sector in enumerate(data):
        lba = n + 150
        head = b"\0" + b"\xff" * 10 + b"\0" + bytes([bcd(lba // 4500), bcd(lba // 75 % 60), bcd(lba % 75), 2])
        whole += head + bytes([0, 0, 8, 0] * 2) + sector + bytes(280)
    return whole


def write(name, data):
    path = os.path.join(out, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as file:
        file.write(data)


def cue(name, track="MODE2/2352"):
    write(name + ".cue", f'FILE "{os.path.basename(name)}.bin" BINARY\n  TRACK 01 {track}\n    INDEX 01 00:00:00\n'.encode())


def game(name, serial, boot=None):
    line = boot or b"BOOT = cdrom:\\" + serial + b";1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801FFF00\r\n"
    return raw(sectors([(b"SYSTEM.CNF", line), (serial, program())]))


def pbp(image):
    """An EBOOT.PBP with one disc: 16 sectors to a block, each packed"""
    def bcd(n): return n // 10 << 4 | n % 10
    count = len(image) // 2352
    disc = bytearray(0x100000)
    disc[:12] = b"PSISOIMG0000"
    end = count
    toc = [(0x41, 0xA0, 1, 0x20), (0x41, 0xA1, 1, 0), (0x41, 0xA2, bcd(end // 4500), bcd(end // 75 % 60), bcd(end % 75)), (0x41, 1, 0, 2)]
    for n, (kind, point, *time) in enumerate(toc):
        m, s, f = (time + [0])[:3]
        disc[0x800 + n * 10:0x800 + n * 10 + 10] = bytes([kind, 0, point, 0, 0, 0, 0, m, s, f])
    struct.pack_into("<I", disc, 0xBFC, len(disc))
    disc[0x400:0x400 + 11] = b"_SLES_99901"
    blocks, at = b"", 0
    for n in range(0, len(image), 0x9300):
        pack = zlib.compressobj(9, zlib.DEFLATED, -15)
        block = pack.compress(image[n:n + 0x9300].ljust(0x9300, b"\0")) + pack.flush()
        struct.pack_into("<IH", disc, 0x4000 + n // 0x9300 * 32, at, len(block))
        blocks, at = blocks + block, at + len(block)
    keys, values = b"BOOTABLE\0CATEGORY\0", struct.pack("<I", 1) + b"ME\0\0"
    sfo = struct.pack("<4sIIII", b"\0PSF", 0x101, 0x34, 0x34 + len(keys), 2)
    sfo += struct.pack("<HHIII", 0, 0x0404, 4, 4, 0) + struct.pack("<HHIII", 9, 0x0204, 3, 4, 4) + keys + values
    start = 0x28 + len(sfo)
    head = b"\0PBP" + struct.pack("<I", 0x10000) + struct.pack("<8I", 0x28, *[start] * 6, start)
    return head + sfo + bytes(disc) + blocks


one = game("one", b"SLES_999.01")
write("Test Game (Europe).bin", one)
cue("Test Game (Europe)")
write("alone/Alone (Europe).bin", one)
write("eboot/EBOOT.PBP", pbp(one))
write("set/Two Discs (Europe) (Disc 1).bin", game("", b"SLES_999.02"))
cue("set/Two Discs (Europe) (Disc 1)")
write("set/Two Discs (Europe) (Disc 2).bin", game("", b"SLES_999.03"))
cue("set/Two Discs (Europe) (Disc 2)")
write("list/both.m3u", b"../set/Two Discs (Europe) (Disc 1).cue\n../set/Two Discs (Europe) (Disc 2).cue\n")
write("odd/ps2.bin", raw(sectors([(b"SYSTEM.CNF", b"BOOT2 = cdrom0:\\SLES_500.01;1\r\nVER = 1.00\r\n"), (b"SLES_500.01", b"\x7fELF")])))
cue("odd/ps2")
write("odd/ps2.iso", b"".join(sectors([(b"SYSTEM.CNF", b"BOOT2 = cdrom0:\\SLES_500.01;1\r\n")], folder=444)))
write("odd/ps2-plain.bin", b"".join(sectors([(b"SYSTEM.CNF", b"BOOT2 = cdrom0:\\SLES_500.01;1\r\n")], folder=444)))
cue("odd/ps2-plain", "MODE1/2048")
write("odd/flat.iso", b"".join(sectors([(b"SYSTEM.CNF", b"BOOT = cdrom:\\SLES_999.01;1\r\n"), (b"SLES_999.01", program())])))
write("odd/flat.bin", b"".join(sectors([(b"SYSTEM.CNF", b"BOOT = cdrom:\\SLES_999.01;1\r\n"), (b"SLES_999.01", program())])))
cue("odd/flat", "MODE1/2048")
write("odd/other.bin", raw(sectors([(b"README.TXT", b"nothing")], b"LINUX")))
cue("odd/other")
write("odd/no-serial.bin", raw(sectors([(b"PSX.EXE", program())])))
cue("odd/no-serial")
write("odd/cut.bin", one[:2352 * 18 + 100])
cue("odd/cut")
write("odd/empty.bin", b"")
write("odd/noise.bin", bytes(i * 7919 >> 5 & 255 for i in range(2352 * 40)))
write("odd/noise.chd", b"MComprHD" + bytes(i * 7919 >> 5 & 255 for i in range(5000)))
write("odd/noise.pbp", b"\0PBP" + bytes(i * 7919 >> 5 & 255 for i in range(5000)))
write("odd/no-bin.cue", b'FILE "gone.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n')
write("odd/loop.m3u", b"loop.m3u\n")
write("odd/text.txt", b"hello")
