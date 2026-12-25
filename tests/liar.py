#!/usr/bin/env python3
"""Another console at the end of the link cable that says what isn't so: liar.py SECONDS. It greets as the copy it
hears does, is taken for the other player's, and then sends parts of a console that don't fit what it said, at every stage and for as
long as it is listened to; then it leaves, and comes again as someone else."""
import random
import signal
import socket
import struct
import sys
import time

FIRST, PORTS = 45380, 8
HEAD, STATE = struct.Struct("<QHBQQII"), struct.Struct("<QBBQQBBIIIQBQ")
STARTING, READY, MOVING, LOADED = 2, 3, 4, 5
random.seed(2)
until = time.monotonic() + float(sys.argv[1])
signal.signal(signal.SIGTERM, lambda *_: globals().update(until=0))
mine = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
mine.bind(("", FIRST))
mine.settimeout(0.02)
SIZES = 2401, 5000, 40001, 90001, 1, 1200
met = moved = lives = 0


def life():
    """From one greeting to the end of what comes of it"""
    global met, moved, lives
    me, other, at, theirs, stage, seen = random.getrandbits(64) | 1, 0, None, None, STARTING - 1, 0
    began, linked, size, number = time.monotonic(), 0, SIZES[lives % len(SIZES)], 0
    before = SIZES[lives % len(SIZES) - 1]  # what the last one said
    lives += 1
    lost = random.choice((size // 1200,) * 5 + (-1,))  # mostly a part never comes, so that it isn't finished
    while time.monotonic() < until and time.monotonic() - began < 12:
        try:
            data, sender = mine.recvfrom(4096)
            mark, version, kind, who, to, _, _ = HEAD.unpack_from(data)
            if kind == 1 and to in (0, me) and (not other or who == other):
                other, at, theirs = who, sender, STATE.unpack_from(data, HEAD.size)
                seen, number = theirs[5], theirs[7]
            elif kind == 5 and who == other:
                return
        except (TimeoutError, struct.error, ConnectionError):
            pass
        if not other: continue

        def send(kind, body): mine.sendto(HEAD.pack(mark, version, kind, me, other, 0, 0) + body, at)
        def state(stage, size, whole):
            send(1, STATE.pack(*theirs[:4], other, stage, 3, number, size, whole, random.getrandbits(64), 0, theirs[12]))

        if seen >= STARTING and not linked:
            linked = time.monotonic()
            met += 1
        stage = max(stage, min(seen, MOVING))
        state(stage, size, 100000)
        if not linked: continue
        for _ in range(8):
            index = random.choice((0, 1, 2, size // 1200, before // 1200, before // 1200, size // 1200 + 1, 1 << 20, (1 << 32) - 1))
            length = random.choice((0, 200, 1200, 1200, size % 1200))
            if index != lost or seen < MOVING:
                send(2, struct.pack("<II", random.choice((0, number, number + 1)), index) + random.randbytes(length))
            send(3, struct.pack("<II", random.choice((0, number)), random.choice((0, 1, 1 << 30))) + random.randbytes(64))
        if seen < MOVING: continue
        moved += 1
        # another size than the first, once that has been taken: one that is too large ends it for a minute
        if moved % 40 > 10 and random.random() < 0.5: state(MOVING, random.choice((1, 1200, 90000, (1 << 32) - 1)), random.choice((1, 1 << 24, (1 << 32) - 1)))
        if moved % 40 == 39:
            send(5, b"")
            return


while time.monotonic() < until: life()
print(met, "times taken for the other one,", moved, "messages while the consoles moved")
