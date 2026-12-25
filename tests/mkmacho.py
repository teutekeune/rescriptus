#!/usr/bin/env python3
"""Wrap a linked code image and data into a static PPC Mach-O, thin or fat.
There is no PowerPC Mach-O linker on Linux, so the tests build the container."""
import struct, sys
text, out, kind = sys.argv[1:4]
code = open(text, "rb").read()
P = struct.pack
def segment(name, addr, vsize, off, fsize, prot):
    return P(">II16s8I", 1, 56, name, addr, vsize, off, fsize, prot, prot, 0, 0)
state = [0x2000] + [0] * 39
cmds = (segment(b"__PAGEZERO", 0, 0x1000, 0, 0, 0)
        + segment(b"__TEXT", 0x2000, len(code), 0x1000, len(code), 5)
        + P(">4I40I", 5, 176, 1, 40, *state))
head = P(">7I", 0xfeedface, 18, 0, 2, 3, len(cmds), 1) + cmds
image = head.ljust(0x1000, b"\0") + code
if kind == "fat":
    image = P(">7I", 0xcafebabe, 1, 18, 0, 0x1000, len(image), 12).ljust(0x1000, b"\0") + image
open(out, "wb").write(image)
