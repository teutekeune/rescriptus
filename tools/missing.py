#!/usr/bin/env python3
"""List the syscalls and Mach traps a Tiger program may make that ppcrun does
not handle, all at once.

  tools/missing.py TIGER_ROOT /path/in/root [/path/in/root ...]

Follows the libraries each program links, takes every symbol they import,
looks up which of them are trap stubs in libSystem (or call one directly),
and subtracts the numbers handled in src/. Plug-ins loaded at run time are not
followed: name them too. The list is wider than what will really run, and
misses calls libSystem makes more than one level down.
"""
import os
import re
import struct
import sys

SYSTEM = '/usr/lib/libSystem.B.dylib'
LI_R0, SC = 0x38000000, 0x44000002


def resolve(root, path):
    """The host file for a guest path; absolute links stay inside root."""
    parts, done, links = path.split('/'), [], 0
    while parts:
        part = parts.pop(0)
        if part in ('', '.'):
            continue
        if part == '..':
            done = done[:-1]
            continue
        host = os.path.join(root, *done, part)
        if os.path.islink(host):
            links += 1
            if links > 32:
                return None
            to = os.readlink(host)
            if to.startswith('/'):
                done = []
            parts = to.split('/') + parts
        else:
            done.append(part)
    host = os.path.join(root, *done)
    return host if os.path.isfile(host) else None


class MachO:
    def __init__(self, data):
        if data[:4] == b'\xca\xfe\xba\xbe':
            for k in range(struct.unpack('>I', data[4:8])[0]):
                cpu, _, off, size = struct.unpack('>4I', data[8 + 20 * k:24 + 20 * k])
                if cpu == 18:
                    data = data[off:off + size]
                    break
        if data[:4] != b'\xfe\xed\xfa\xce':
            raise ValueError('no 32-bit PowerPC code')
        self.data, self.libs, self.text = data, [], []
        self.symbols, self.imports = [], set()
        at = 28
        for _ in range(struct.unpack('>I', data[16:20])[0]):
            cmd, size = struct.unpack('>2I', data[at:at + 8])
            if cmd == 1:                                    # LC_SEGMENT
                for s in range(struct.unpack('>I', data[at + 48:at + 52])[0]):
                    sh = at + 56 + 68 * s
                    if data[sh:sh + 16].rstrip(b'\0') == b'__text':
                        self.text.append(struct.unpack('>3I', data[sh + 32:sh + 44]))
            elif cmd == 2:                                  # LC_SYMTAB
                off, n, strings, _ = struct.unpack('>4I', data[at + 8:at + 24])
                for i in range(n):
                    strx, kind, _, _, value = struct.unpack(
                        '>IBBHI', data[off + 12 * i:off + 12 * i + 12])
                    if kind & 0xE0:                         # debugging entry
                        continue
                    end = data.index(b'\0', strings + strx)
                    name = data[strings + strx:end].decode('latin-1')
                    if kind & 0x0E == 0x0E:
                        self.symbols.append((value, name))
                    elif kind & 0x0E in (0, 0x0C) and kind & 1:
                        self.imports.add(name)
            elif cmd in (0xC, 0x80000018, 0x8000001F):      # load, weak, reexport
                name = struct.unpack('>I', data[at + 8:at + 12])[0]
                self.libs.append(data[at + name:at + size].split(b'\0')[0].decode())
            at += size

    def words(self, start, stop):
        """(address, instruction) for the code from start up to stop."""
        for addr, size, off in self.text:
            if addr <= start < addr + size:
                for a in range(start, min(stop, addr + size) - 3, 4):
                    o = off + a - addr
                    yield a, struct.unpack('>I', self.data[o:o + 4])[0]


def trap_number(words):
    """N of the first `li r0, N` that an sc follows closely, else None."""
    n, since = None, 0
    for _, w in words:
        if w & 0xFFFF0000 == LI_R0:
            n, since = (w & 0xFFFF) - ((w & 0x8000) << 1), 0
        elif w == SC and n is not None and since < 3:
            return n
        else:
            since += 1
    return None


def stubs(lib):
    """name -> set of trap numbers, for libSystem's functions."""
    syms = sorted(lib.symbols)
    ends = [a for a, _ in syms[1:]] + [0xFFFFFFFF]
    spans = [(a, next((b for b, _ in syms[i + 1:] if b > a), ends[-1]), name)
             for i, (a, name) in enumerate(syms)]
    direct = {}
    for start, end, name in spans:
        n = trap_number(lib.words(start, min(end, start + 64)))
        if n is not None:
            direct[start] = n
    found = {}
    for start, end, name in spans:
        if start in direct:
            found[name] = {direct[start]}
            continue
        calls = set()
        for a, w in lib.words(start, min(end, start + 1024)):
            if w >> 26 == 18:                               # b, bl
                to = (w & 0x03FFFFFC) - ((w & 0x02000000) << 1)
                to = to if w & 2 else a + to
                if to in direct:
                    calls.add(direct[to])
        if calls:
            found[name] = calls
    return found


def handled():
    """The case labels of the dispatchers' outer switches."""
    here = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'src')
    numbers = {0, 0x7FF1, 0x7FF2}
    for file, function in (('syscall.c', 'darwin_syscall'),
                           ('process.c', 'process_syscall'),
                           ('signals.c', 'signal_syscall')):
        source = open(os.path.join(here, file)).read()
        body = re.search(r'^int %s\(.*?^}' % function, source, re.M | re.S).group()
        for line in body.splitlines():
            if line.startswith('    case '):
                numbers.update(int(n) for n in re.findall(r'case (-?\d+):', line))
    return numbers


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    root, todo = sys.argv[1], [(p, p) for p in sys.argv[2:]] + [(SYSTEM, SYSTEM)]
    seen, loaded = set(), {}
    while todo:
        path, program = todo.pop(0)
        path = path.replace('@executable_path', os.path.dirname(program))
        host = resolve(root, path)
        if not host:
            print('not found: ' + path, file=sys.stderr)
            continue
        if host in seen:
            continue
        seen.add(host)
        try:
            loaded[path] = MachO(open(host, 'rb').read())
        except ValueError as why:
            print('%s: %s' % (path, why), file=sys.stderr)
            continue
        todo += [(lib, program) for lib in loaded[path].libs]
    if SYSTEM not in loaded:
        sys.exit('no ' + SYSTEM + ' under ' + root)

    table, have, missing = stubs(loaded[SYSTEM]), handled(), {}
    for path, image in loaded.items():
        if path == SYSTEM:
            continue
        for name in image.imports:
            for n in table.get(name, ()):
                if n not in have:
                    missing.setdefault(n, {}).setdefault(name, set()).add(path)
    for n in sorted(missing, key=lambda n: (n < 0, abs(n))):
        names = sorted(missing[n])
        users = sorted({os.path.basename(p) for u in missing[n].values() for p in u})
        print('%5d  %-32s %s%s' % (n, ' '.join(names[:3]), ' '.join(users[:3]),
                                   ' ...' if len(users) > 3 else ''))
    print('%d missing, from %d files' % (len(missing), len(loaded)), file=sys.stderr)


if __name__ == '__main__':
    main()
