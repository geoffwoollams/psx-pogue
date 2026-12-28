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
    return executable(code)


def executable(code):
    body = b"".join(struct.pack("<I", w) for w in code)
    body = body.ljust(-(-len(body) // 2048) * 2048, b"\0")
    head = bytearray(2048)
    head[:8] = b"PS-X EXE"
    struct.pack_into("<IIII", head, 0x10, 0x80010000, 0, 0x80010000, len(body))
    struct.pack_into("<I", head, 0x30, 0x801FFF00)
    return bytes(head) + body


class Code:
    """Just enough of an assembler. Branches and loads get a nop after them"""
    names = {n: i for i, n in enumerate("zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra".split())}

    def __init__(self): self.words, self.labels, self.later, self.unique = [], {}, [], 0
    def word(self, w): self.words.append(w & 0xFFFFFFFF)
    def imm(self, op, rs, rt, value): self.word(op << 26 | self.names[rs] << 21 | self.names[rt] << 16 | value & 0xFFFF)
    def reg(self, funct, rd, rs, rt): self.word(self.names[rs] << 21 | self.names[rt] << 16 | self.names[rd] << 11 | funct)
    def label(self, name): self.labels[name] = len(self.words)
    def new(self): self.unique += 1; return f"_{self.unique}"
    def li(self, r, value):
        self.imm(15, "zero", r, value >> 16)
        self.imm(13, r, r, value)
    def addiu(self, rt, rs, value): self.imm(9, rs, rt, value)
    def andi(self, rt, rs, value): self.imm(12, rs, rt, value)
    def sltiu(self, rt, rs, value): self.imm(11, rs, rt, value)
    def load(self, op, rt, base, offset): self.imm(op, base, rt, offset); self.word(0)
    def lbu(self, rt, base, offset): self.load(36, rt, base, offset)
    def lhu(self, rt, base, offset): self.load(37, rt, base, offset)
    def sb(self, rt, base, offset): self.imm(40, base, rt, offset)
    def sh(self, rt, base, offset): self.imm(41, base, rt, offset)
    def sw(self, rt, base, offset): self.imm(43, base, rt, offset)
    def branch(self, op, rs, rt, to): self.later.append((len(self.words), to)); self.imm(op, rs, rt, 0); self.word(0)
    def beq(self, rs, rt, to): self.branch(4, rs, rt, to)
    def bne(self, rs, rt, to): self.branch(5, rs, rt, to)
    def go(self, to): self.beq("zero", "zero", to)
    def call(self, to): self.later.append((len(self.words), to)); self.word(0x04110000); self.word(0)  # bal
    def back(self): self.word(31 << 21 | 8); self.word(0)
    def done(self):
        for at, to in self.later: self.words[at] |= self.labels[to] - at - 1 & 0xFFFF
        return self.words


def cable_program():
    """For two consoles with a link cable. Looks at the serial port alone, waits for the other console, looks at what only
    two can show, and then swaps rounds of eight bytes for ever: a mark, the round, the buttons held, and a sum.
    The screen is yellow while it waits, green in the rounds, blue while the other holds cross, and red with some blue, 16
    for each step, where something was wrong"""
    c = Code()
    DATA, STAT, MODE, CTRL, BAUD, I_STAT, TIMER = 0x1050, 0x1054, 0x1058, 0x105A, 0x105E, 0x1070, 0x1120
    GREEN, YELLOW, BLUE = 0x0000C000, 0x0000FFFF, 0x00FF0000
    BUFFER = 0x80018000
    # s0: the registers, s1: the colour, s2: the round, s3: the step, s4: where the buttons are, s5: the other's

    def value(r, address): c.lhu(r, "s0", address)
    def put(address, number): c.addiu("t0", "zero", number); c.sh("t0", "s0", address)
    def expect(r, number): c.addiu("t9", "zero", number); c.bne(r, "t9", "wrong")
    def step(n): c.addiu("s3", "zero", n)
    def wait(ticks):  # some 2 for each time round
        again = c.new(); c.li("t8", ticks // 2); c.label(again); c.addiu("t8", "t8", -1); c.bne("t8", "zero", again)
    def show(colour): c.li("s1", colour); c.call("draw")
    def send(r):  # once there is room, for as long as the other is there
        again = c.new(); c.label(again); value("t0", STAT); c.andi("t1", "t0", 0x180); c.addiu("t2", "zero", 0x180)
        c.bne("t1", "t2", "start"); c.andi("t0", "t0", 1); c.beq("t0", "zero", again); c.sb(r, "s0", DATA)
    def receive(r):
        again, there = c.new(), c.new(); c.label(again); value("t0", STAT); c.andi("t1", "t0", 2); c.bne("t1", "zero", there)
        c.andi("t1", "t0", 0x180); c.addiu("t2", "zero", 0x180); c.bne("t1", "t2", "start"); c.go(again)
        c.label(there); c.lbu(r, "s0", DATA)

    c.li("s0", 0x1F800000)
    c.li("s4", BUFFER)
    c.addiu("a0", "zero", 2); c.word(0x0C)  # interrupts on
    for call in (0x12, 0x13):  # the BIOS reads the controllers into two buffers
        c.addiu("a0", "s4", 0); c.addiu("a1", "zero", 0x22); c.addiu("a2", "s4", 0x40); c.addiu("a3", "zero", 0x22)
        c.addiu("t1", "zero", call); c.word(0x0C000000 | 0xB0 >> 2); c.word(0)
    for port, words in ((0x1814, (0, 0x03000000, 0x08000009)),):
        for w in words: c.li("t0", w); c.sw("t0", "s0", port)
    step(1); put(CTRL, 0x40); value("v0", CTRL); expect("v0", 0)
    put(MODE, 0x4E); value("v0", MODE); expect("v0", 0x4E)
    put(BAUD, 0x40); value("v0", BAUD); expect("v0", 0x40)
    step(2); put(CTRL, 5); value("v0", CTRL); expect("v0", 5)
    value("v0", STAT); c.andi("v0", "v0", 0x3F); expect("v0", 5)
    # with nobody there a character stays where it is
    step(3); put(DATA, 0x11); wait(40000); value("v0", STAT); c.andi("v0", "v0", 5); expect("v0", 0)

    c.label("start")
    put(CTRL, 0x40); put(MODE, 0x4E); put(BAUD, 0x40)
    show(YELLOW); wait(300000)
    put(CTRL, 0x27)
    c.label("wait")
    wait(20000); value("t0", STAT); c.andi("t0", "t0", 0x180); c.addiu("t1", "zero", 0x180); c.bne("t0", "t1", "wait")
    # both are here within a moment. How long a character takes: ten bits of 16 times 0x40 ticks
    wait(400000)
    step(4); put(TIMER + 4, 0); c.addiu("t0", "zero", 0x77); c.sb("t0", "s0", DATA); put(TIMER, 0)
    again = c.new(); c.label(again); value("t0", STAT); c.andi("t0", "t0", 4); c.beq("t0", "zero", again)
    value("v0", TIMER); c.addiu("v0", "v0", -10000); c.andi("v0", "v0", 0xFFFF); c.sltiu("v0", "v0", 700); expect("v0", 1)
    wait(400000); receive("v0"); expect("v0", 0x77)
    # nine into a queue of eight: the last is written over
    step(5)
    for n in range(1, 10): c.addiu("a0", "zero", n); send("a0")
    wait(600000); value("v0", STAT); c.andi("v0", "v0", 0x3A); expect("v0", 0x12)
    for n in (1, 2, 3, 4, 5, 6, 7, 9): c.lbu("v0", "s0", DATA); expect("v0", n)
    step(6); value("v0", STAT); c.andi("v0", "v0", 0x1A); expect("v0", 0x10)
    put(CTRL, 0x37); value("v0", STAT); c.andi("v0", "v0", 0x1A); expect("v0", 0)
    # an interrupt at the fourth of four, and none before
    step(7); wait(400000)
    put(CTRL, 0xA37); put(I_STAT, 0xFEFF)
    for n in range(3): c.addiu("a0", "zero", n); send("a0")
    # the other may be ahead by as much as it takes to see each other, so its fourth has to be long after this look
    wait(200000); value("v0", I_STAT); c.andi("v0", "v0", 0x100); expect("v0", 0)
    wait(200000); send("a0")
    wait(400000); value("v0", I_STAT); c.andi("v0", "v0", 0x100); expect("v0", 0x100)
    value("v0", STAT); c.andi("v0", "v0", 0x200); expect("v0", 0x200)
    step(8)
    for n in (0, 1, 2, 2): receive("v0"); expect("v0", n)
    put(CTRL, 0x37); put(I_STAT, 0xFEFF); value("v0", STAT); c.andi("v0", "v0", 0x23A); expect("v0", 0)
    wait(400000)

    step(9)
    c.addiu("s2", "zero", 0); c.addiu("s5", "zero", 0xFF)
    c.label("round")
    c.addiu("a0", "zero", 0xA5); send("a0"); c.addiu("s6", "a0", 0)
    def part(): send("a0"); c.reg(0x21, "s6", "s6", "a0")
    c.andi("a0", "s2", 0xFF); part()
    c.lbu("a0", "s4", 3); part()  # select to left, then L2 to square: 0 for what is held
    c.lbu("a0", "s4", 3); part()
    c.addiu("a0", "s2", 0x5A); part(); part(); part()
    c.andi("a0", "s6", 0xFF); send("a0")
    receive("v0"); expect("v0", 0xA5); c.addiu("s6", "v0", 0)
    def take(): receive("v0"); c.reg(0x21, "s6", "s6", "v0")
    take(); c.andi("t9", "s2", 0xFF); c.bne("v0", "t9", "wrong")
    take(); c.addiu("s5", "v0", 0)
    for _ in range(4): take()
    receive("v0"); c.andi("t9", "s6", 0xFF); c.bne("v0", "t9", "wrong")
    c.addiu("s2", "s2", 1)
    held = c.new(); drawn = c.new()
    c.andi("t0", "s5", 0x40); c.beq("t0", "zero", held); show(GREEN); c.go(drawn)
    c.label(held); show(BLUE); c.label(drawn)
    wait(100000)
    c.go("round")

    # red, for as long as the other is there: one that has gone has cut something short
    c.label("wrong")
    value("t0", STAT); c.andi("t0", "t0", 0x180); c.addiu("t1", "zero", 0x180); c.sltiu("t2", "s3", 4); c.bne("t2", "zero", "red")
    c.bne("t0", "t1", "start")
    c.label("red")
    c.word(shift_left("t0", "s3", 20)); c.addiu("s1", "t0", 0xFF); c.call("draw"); wait(1000000); c.go("wrong")

    c.label("draw")
    c.li("t0", 0x02000000); c.reg(0x25, "t0", "t0", "s1"); c.sw("t0", "s0", 0x1810); c.sw("zero", "s0", 0x1810)
    c.li("t0", 0x00F00140); c.sw("t0", "s0", 0x1810); c.back()
    return c.done()


def cache_program():
    """What a program does with the cache cut off from memory, and how long a load takes while the GTE is busy. The screen is
    green in the end, or red with some blue, 16 for each step, where something was wrong"""
    c = Code()
    MODE, TIMER = 0x1124, 0x1120
    BUFFER, CODE, SCRATCH, WORDS, KEPT = 0x80020000, 0x80030000, 0x1F800000, 1024, 0xAAAA5555
    # s0: the registers, s1: the colour, s2: the status register as it was, s3: the step

    def step(n): c.addiu("s3", "zero", n)
    def status(r): c.word(0x40806000 | Code.names[r] << 16); c.word(0); c.word(0)
    def isolated(): c.li("t0", 0x10000); c.reg(0x25, "a0", "s2", "t0")
    def fill(name, value): c.li("t0", BUFFER); c.li("t1", value); c.li("t2", WORDS); c.call(name)
    def anew(): c.word(Code.names["s5"] << 21 | 31 << 11 | 9); c.word(0)
    def kept():
        again = c.new()
        c.li("t0", BUFFER); c.li("t1", KEPT); c.li("t2", WORDS); c.label(again)
        c.load(35, "t3", "t0", 0); c.bne("t3", "t1", "red"); c.addiu("t0", "t0", 4); c.addiu("t2", "t2", -1); c.bne("t2", "zero", again)

    c.li("s0", 0x1F800000)
    # no interrupts, and the GTE on
    c.word(0x40006000 | Code.names["s2"] << 16); c.word(0)
    c.li("t0", 0x40000001); c.reg(0x25, "s2", "s2", "t0"); c.word(14 << 26 | Code.names["s2"] << 21 | Code.names["s2"] << 16 | 1); status("s2")
    for w in (0, 0x03000000, 0x08000009): c.li("t0", w); c.sw("t0", "s0", 0x1814)

    # what is written while the cache is cut off doesn't reach memory, also by code that ran before
    step(1)
    fill("fill", KEPT); isolated(); status("a0"); fill("fill", 0); status("s2"); kept()
    # nor if it was cut off by code that is written anew again and again
    step(2)
    c.addiu("s4", "zero", 64); c.li("s5", CODE); c.label("anew")
    c.li("t1", 0x34090000); c.reg(0x25, "t1", "t1", "s4"); c.sw("t1", "s5", 0)
    for at, w in enumerate((0x40846000, 0, 0, 0x03E00008, 0)): c.li("t1", w); c.sw("t1", "s5", 4 + at * 4)
    c.addiu("a0", "s2", 0); anew()
    c.addiu("s4", "s4", -1); c.bne("s4", "zero", "anew")
    fill("another", KEPT); isolated(); anew()
    fill("another", 0); c.addiu("a0", "s2", 0); anew(); kept()
    # a command of the GTE takes as long as it does, whatever is read meanwhile: from memory, and from the scratchpad
    c.addiu("t0", "zero", 0); c.sh("t0", "s0", MODE)
    for n, place, loads, ticks in ((3, BUFFER, 1, 30), (4, BUFFER, 3, 31), (5, SCRATCH, 1, 30), (6, SCRATCH, 3, 30)):
        again = c.new()
        step(n); c.li("t2", place); c.addiu("t5", "zero", 3); c.label(again)
        c.lhu("t6", "s0", TIMER); c.word(0x4A280030)
        for _ in range(loads): c.load(35, "t1", "t2", 0)
        c.word(0x48097000); c.word(0); c.lhu("t7", "s0", TIMER)
        c.addiu("t5", "t5", -1); c.bne("t5", "zero", again)
        c.reg(0x23, "t7", "t7", "t6"); c.andi("t7", "t7", 0xFFFF); c.addiu("t6", "zero", ticks); c.bne("t7", "t6", "red")

    c.li("s1", 0x0000C000)
    c.label("shown"); c.call("draw"); c.li("t8", 1000000); c.label("rest"); c.addiu("t8", "t8", -1); c.bne("t8", "zero", "rest"); c.go("shown")
    c.label("red"); status("s2")
    c.word(shift_left("t0", "s3", 20)); c.addiu("s1", "t0", 0xFF); c.go("shown")

    for name in ("fill", "another"):  # t2 words at t0, all t1
        c.label(name); c.sw("t1", "t0", 0); c.addiu("t0", "t0", 4); c.addiu("t2", "t2", -1); c.bne("t2", "zero", name); c.back()
    c.label("draw")
    c.li("t0", 0x02000000); c.reg(0x25, "t0", "t0", "s1"); c.sw("t0", "s0", 0x1810); c.sw("zero", "s0", 0x1810)
    c.li("t0", 0x00F00140); c.sw("t0", "s0", 0x1810); c.back()
    return c.done()


def bounds_program():
    """What lies past the registers of the memory controller, RAM seen from its mirrors, and a jump to where there is no memory.
    The screen is green in the end, or red with some blue, 16 for each step, where something was wrong"""
    c = Code()
    VECTOR, NOWHERE = 0x80000080, 0xBF000100

    def step(n): c.addiu("s3", "zero", n)
    c.li("s0", 0x1F800000)
    # no interrupts, as the exceptions are this program's own from here on
    c.word(0x40006000 | Code.names["s2"] << 16); c.word(0)
    c.word(13 << 26 | Code.names["s2"] << 21 | Code.names["s2"] << 16 | 1); c.word(14 << 26 | Code.names["s2"] << 21 | Code.names["s2"] << 16 | 1)
    c.word(0x40806000 | Code.names["s2"] << 16); c.word(0); c.word(0)
    for w in (0, 0x03000000, 0x08000009): c.li("t0", w); c.sw("t0", "s0", 0x1814)

    step(1)
    c.li("t1", 0x12345678)
    for at in range(0x1024, 0x1040, 4): c.sw("t1", "s0", at)
    for at in range(0x1024, 0x1040, 4): c.load(35, "t2", "s0", at); c.beq("t1", "t2", "red")
    step(2)
    for base in (0x00000000, 0x80000000, 0xA0000000):
        for mirror in range(0x200000, 0x800000, 0x200000):
            c.li("t0", VECTOR); c.li("t1", base + mirror + 0x80)
            for at in (0, 4, 8): c.load(35, "t2", "t0", at); c.load(35, "t3", "t1", at); c.bne("t2", "t3", "red")
    # its cause and address, and that the handler's first instruction isn't left out
    step(3)
    handler = Code()
    handler.addiu("t5", "t5", 0x55)
    handler.word(0x40006800 | Code.names["t3"] << 16); handler.word(0)
    handler.word(0x40007000 | Code.names["t4"] << 16); handler.word(0)
    handler.word(Code.names["s5"] << 21 | 8); handler.word(0)
    c.li("t0", VECTOR | 0x20000000)
    for at, w in enumerate(handler.words): c.li("t1", w); c.sw("t1", "t0", at * 4)
    c.word(0x04110001); c.word(0)  # bal over the next: where this is
    c.addiu("s5", "ra", 0); came = len(c.words); c.addiu("s5", "s5", 0)
    c.addiu("t5", "zero", 0); c.li("t0", NOWHERE); c.word(Code.names["t0"] << 21 | 8); c.word(0)
    c.words[came] |= (len(c.words) - came + 1) * 4
    c.li("t0", NOWHERE); c.bne("t4", "t0", "red")
    c.andi("t3", "t3", 0x7C); c.addiu("t0", "zero", 6 << 2); c.bne("t3", "t0", "red")
    c.addiu("t0", "zero", 0x55); c.bne("t5", "t0", "red")

    c.li("s1", 0x0000C000)
    c.label("shown"); c.call("draw"); c.li("t8", 1000000); c.label("rest"); c.addiu("t8", "t8", -1); c.bne("t8", "zero", "rest"); c.go("shown")
    c.label("red")
    c.word(shift_left("t0", "s3", 20)); c.addiu("s1", "t0", 0xFF); c.go("shown")
    c.label("draw")
    c.li("t0", 0x02000000); c.reg(0x25, "t0", "t0", "s1"); c.sw("t0", "s0", 0x1810); c.sw("zero", "s0", 0x1810)
    c.li("t0", 0x00F00140); c.sw("t0", "s0", 0x1810); c.back()
    return c.done()


def shift_left(rd, rt, by): return Code.names[rt] << 16 | Code.names[rd] << 11 | by << 6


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


def game(name, serial, boot=None, does=None):
    line = boot or b"BOOT = cdrom:\\" + serial + b";1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801FFF00\r\n"
    return raw(sectors([(b"SYSTEM.CNF", line), (serial, does or program())]))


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
write("cache/Cache Test (Europe).bin", game("", b"SLES_999.06", does=executable(cache_program())))
cue("cache/Cache Test (Europe)")
write("bounds/Bounds Test (Europe).bin", game("", b"SLES_999.07", does=executable(bounds_program())))
cue("bounds/Bounds Test (Europe)")
write("cable/Cable Test (Europe).bin", game("", b"SLES_999.04", does=executable(cable_program())))
cue("cable/Cable Test (Europe)")
write("cable/Another Test (Europe).bin", game("", b"SLES_999.05", does=executable(cable_program())))
cue("cable/Another Test (Europe)")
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
# a table of contents and a list of names that are too long, places outside of the file, a cue file without a place
whole = bytearray(pbp(one))
tracks, names = bytearray(whole), bytearray(whole)
tracks[whole.index(b"PSISOIMG0000") + 0x800 + 10 + 7] = 0xFF
names[0x28 + 16:0x28 + 20] = b"\xff" * 4
write("odd/tracks.pbp", bytes(tracks))
write("odd/names.pbp", bytes(names))
write("odd/far.mds", b"MEDIA DESCRIPTOR".ljust(0x50, b"\0") + b"\xf0\xff\xff\xff" + bytes(64))
write("odd/far.mdf", one)
write("odd/far.ecm", b"ECM\0" + b"\xfd\xff\xff\x7f" + bytes(5000))
write("odd/no-bin.cue", b'FILE "gone.bin" BINARY\n  TRACK 01 MODE2/2352\n    INDEX 01 00:00:00\n')
write("odd/loop.m3u", b"loop.m3u\n")
write("odd/text.txt", b"hello")
