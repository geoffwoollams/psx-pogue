"""usage: shorten-kernel-patches.py NUGGET    Writes patches/openbios/03 from a copy of nugget.

Its openbios/patches/*_1.c and so on each have a long comment and a table of bytes (GENERATE_HASHES) that aren't
compiled. The patch adds the files without them."""
import pathlib, re, sys

LISTING = re.compile(r"\*{9}|XREF|\bFUNCTION\b|^\s+(LAB_\w+|assume .*)$|\b[0-9a-f]{8}\s+([0-9a-f]{2} ){2}", re.M)
folder = pathlib.Path(sys.argv[1], "openbios/patches")
patch = """OpenBIOS's files for games that change the console's software, without comments and tables of bytes
that aren't compiled. upstream.txt leaves out the longer ones. Made by scripts/shorten-kernel-patches.py.
"""
for file in sorted(folder.glob("*_[0-9].c")):
    text = file.read_text()
    text, count = re.subn(r"\n#else\n.*?\n#endif\n", "\n#endif\n", text, flags=re.S)
    assert count == 1, file
    found = re.search(r"/\* (Found in .*?)\*/", text, re.S)
    said = [part.strip("\n") for part in re.split(r"\n\s*\n", found[1]) if not LISTING.search(part) and part.strip() and "words are:" not in part]
    text = text.replace(found[0], "/* " + "\n\n".join(said).rstrip() + "\n */")
    assert not re.search(r"\b[0-9a-f]{8} ([0-9a-f]{2} ){3}|0x\w\w, 0x\w\w, 0x\w\w", text), file
    lines = text.splitlines()
    name = file.relative_to(folder.parent.parent)
    patch += f"diff --git a/{name} b/{name}\nnew file mode 100644\n--- /dev/null\n+++ b/{name}\n@@ -0,0 +1,{len(lines)} @@\n"
    patch += "".join("+" + line + "\n" for line in lines)
pathlib.Path(__file__).parent.parent.joinpath("patches/openbios/03-kernel-patches-shortened.patch").write_text(patch)
