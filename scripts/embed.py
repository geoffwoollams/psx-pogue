"""usage: embed.py openbios.bin openbios.bin.h    The BIOS as the C++ array SwanStation includes."""
import os, sys

data = open(sys.argv[1], "rb").read()
assert len(data) == 512 * 1024
lines = (",".join(map(str, data[i:i + 32])) for i in range(0, len(data), 32))
text = "inline constexpr unsigned char openbios[] = {\n" + ",\n".join(lines) + "\n};\n"
if not os.path.exists(sys.argv[2]) or open(sys.argv[2]).read() != text:
    open(sys.argv[2], "w").write(text)
