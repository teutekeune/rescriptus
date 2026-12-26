#!/usr/bin/env python3
"""List the Darwin syscall numbers a PowerPC Mach-O uses.

For each `sc` in __text, the last `li r0, N` before it gives N. Negative
numbers are Mach traps. Usage: tools/ppc_scan.py file [file...]
Fat files are reduced to their 32-bit PowerPC slice.
Needs capstone (pip install capstone).
"""
import struct
import sys
from collections import Counter

import capstone


def ppc_slice(data):
    if struct.unpack('>I', data[:4])[0] != 0xCAFEBABE:
        return data
    count = struct.unpack('>I', data[4:8])[0]
    for k in range(count):
        cpu, _, off, size, _ = struct.unpack('>iiIII', data[8 + 20 * k:28 + 20 * k])
        if cpu == 18:                       # CPU_TYPE_POWERPC
            return data[off:off + size]
    raise SystemExit('no 32-bit PowerPC slice')


def text_sections(data):
    ncmds = struct.unpack('>I', data[16:20])[0]
    at = 28
    for _ in range(ncmds):
        cmd, size = struct.unpack('>II', data[at:at + 8])
        if cmd == 1:                        # LC_SEGMENT
            nsects = struct.unpack('>I', data[at + 48:at + 52])[0]
            for s in range(nsects):
                sh = at + 56 + 68 * s
                sect = data[sh:sh + 16].rstrip(b'\0').decode()
                addr, sz, off = struct.unpack('>III', data[sh + 32:sh + 44])
                if sect == '__text' and off and sz:
                    yield addr, data[off:off + sz]
        at += size


def scan(path):
    data = ppc_slice(open(path, 'rb').read())
    md = capstone.Cs(capstone.CS_ARCH_PPC, capstone.CS_MODE_32 | capstone.CS_MODE_BIG_ENDIAN)
    md.skipdata = True                      # literal pools would stop the decoder
    found = Counter()
    for base, code in text_sections(data):
        r0 = None
        for ins in md.disasm(code, base):
            if ins.mnemonic == 'sc':
                found[r0 if r0 is not None else 'unresolved'] += 1
            elif ins.mnemonic == 'li' and ins.op_str.startswith('r0,'):
                r0 = int(ins.op_str.split(',')[1], 0)
            elif ins.mnemonic in ('b', 'bl', 'bctr', 'bctrl', 'blr', 'bclr', 'bcctr'):
                r0 = None
            elif ins.op_str.startswith('r0,') and ins.mnemonic not in ('lis',):
                r0 = None
    return found


def main(paths):
    if not paths:
        print(__doc__.strip())
        return 2
    for path in paths:
        found = scan(path)
        nums = sorted(k for k in found if isinstance(k, int))
        unresolved = found.get('unresolved', 0)
        print(f'{path}: {sum(found.values()) - unresolved} sc sites, {unresolved} unresolved')
        print('  ' + ' '.join(str(n) for n in nums))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
