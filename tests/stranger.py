#!/usr/bin/env python3
"""Sends the copies of psx-pogue on this computer what they shouldn't trust: stranger.py SECONDS. Noise, their own greetings cut
short, lengthened and with bytes changed, and greetings of consoles that aren't there."""
import random
import signal
import socket
import sys
import time

FIRST, PORTS = 45380, 8
random.seed(1)
signal.signal(signal.SIGTERM, lambda *_: globals().update(until=0))
until = time.monotonic() + float(sys.argv[1])
mine = None
for port in range(FIRST + PORTS - 1, FIRST - 1, -1):  # where greetings go to
    try:
        mine = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        mine.bind(("", port))
        break
    except OSError:
        mine = None
mine.setblocking(False)
heard, sent = [], 0
while time.monotonic() < until:
    try:
        while True:
            data, at = mine.recvfrom(4096)
            if at[1] != port and len(data) > 40:
                heard = (heard + [data])[-50:]
    except OSError:
        pass
    for to in range(FIRST, FIRST + PORTS - 1):
        kind = random.randrange(5)
        if kind == 0 or not heard:
            data = random.randbytes(random.randrange(1500))
        else:
            data = bytearray(random.choice(heard))
            if kind == 1:
                data = data[:random.randrange(len(data) + 1)]
            elif kind == 2:
                data += random.randbytes(random.randrange(1200))
            elif kind == 3:  # another console, of any stage and size
                data[11:19] = random.randbytes(8)
                for _ in range(random.randrange(4)):
                    data[random.randrange(19, len(data))] = random.randrange(256)
            else:  # any kind of message from the one that was heard
                data[10] = random.randrange(8)
                for _ in range(random.randrange(8)):
                    data[random.randrange(19, len(data))] = random.randrange(256)
        try:
            mine.sendto(data, ("127.0.0.1", to))
            sent += 1
        except OSError:
            pass
    time.sleep(0.004)
print(sent, "sent,", len(heard), "greetings heard")
