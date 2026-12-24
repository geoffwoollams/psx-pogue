#!/usr/bin/env python3
"""Two controllers of one model that every program on this computer sees, through /dev/uinput. Reads commands from its input and answers
each with a line: plug N PLACE, unplug N. Nothing is pressed on them, as the desktop would hear it. They are gone when it ends."""
import fcntl
import os
import struct
import sys
import time

KEY, ABS = 1, 3
BUTTONS = [0x130, 0x131, 0x133, 0x134, 0x136, 0x137, 0x13A, 0x13B, 0x13C, 0x13D, 0x13E]
AXES = [0, 1, 2, 3, 4, 5, 16, 17]
CREATE, DESTROY, SETUP, ABS_SETUP = 0x5501, 0x5502, 0x405C5503, 0x401C5504
EVBIT, KEYBIT, ABSBIT, SET_PHYS, NAME = 0x40045564, 0x40045565, 0x40045567, 0x4008556C, 0x8040552C
pads = {}


def plug(number, place):
    pad = os.open("/dev/uinput", os.O_WRONLY | os.O_NONBLOCK | os.O_CLOEXEC)
    for kind in (KEY, ABS):
        fcntl.ioctl(pad, EVBIT, kind)
    for button in BUTTONS:
        fcntl.ioctl(pad, KEYBIT, button)
    for axis in AXES:
        fcntl.ioctl(pad, ABSBIT, axis)
        most, least = (1, -1) if axis > 15 else (255, 0) if axis in (2, 5) else (32767, -32768)
        fcntl.ioctl(pad, ABS_SETUP, struct.pack("<Hxx6i", axis, 0, least, most, 0, 0, 0))
    fcntl.ioctl(pad, SET_PHYS, place.encode() + b"\0")
    fcntl.ioctl(pad, SETUP, struct.pack("<4H80sI", 3, 0xF00D, 0x0001, 1, b"Test Controller", 0))
    fcntl.ioctl(pad, CREATE)
    pads[number] = pad
    folder = "/sys/devices/virtual/input/" + fcntl.ioctl(pad, NAME, bytes(64)).split(b"\0")[0].decode()
    node = "/dev/input/" + next(x for x in os.listdir(folder) if x.startswith("event"))
    for _ in range(100):
        if os.access(node, os.R_OK | os.W_OK):
            return node
        time.sleep(0.05)
    return node + " can't be read"


for line in sys.stdin:
    what, *words = line.split()
    if what == "plug":
        print(plug(words[0], words[1]), flush=True)
    else:
        fcntl.ioctl(pads[words[0]], DESTROY)
        os.close(pads.pop(words[0]))
        print("done", flush=True)
