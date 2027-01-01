#!/usr/bin/env python3
"""List every kernel MIG message (mach_msg RPC) and trap a Tiger program can
reach that ppcrun does not handle.

  tools/machscan.py TIGER_ROOT program [plugin ...] [--log rc.log] [--cases]

Paths are inside TIGER_ROOT. A MIG stub is recognised by its code: it stores
the constant ID as msgh_id and compares the reply's ID with ID+100. Calls are
followed from every import, through local calls and symbol stubs.
  --log    mark with * the messages that log shows were hit and unimplemented
  --cases  also print case labels to paste into mach.c's switch
"""
import argparse
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import missing

# kernel subsystems; other IDs go to user space servers over real ports
KERNEL = [(200, 'mach_host'), (400, 'host_priv/bootstrap'), (600, 'host_security'),
          (1000, 'clock'), (1200, 'clock_priv'), (2000, 'memory_object'),
          (2400, 'exc'), (2800, 'device/IOKit'), (3000, 'processor'),
          (3200, 'mach_port'), (3400, 'task'), (3600, 'thread_act'),
          (3800, 'vm_map'), (4000, 'processor_set'), (5000, 'ledger'),
          (617000, 'lock_set')]


def subsystem(n):
    return next((name for base, name in KERNEL if base <= n < base + 100), None)


def symbol_stubs(image):
    """address of a symbol stub -> the name it jumps to."""
    d, at, sections, symtab, indirect = image.data, 28, [], None, None
    for _ in range(struct.unpack('>I', d[16:20])[0]):
        cmd, size = struct.unpack('>2I', d[at:at + 8])
        if cmd == 1:
            for s in range(struct.unpack('>I', d[at + 48:at + 52])[0]):
                sh = at + 56 + 68 * s
                addr, length = struct.unpack('>2I', d[sh + 32:sh + 40])
                flags, first, each = struct.unpack('>3I', d[sh + 56:sh + 68])
                if flags & 0xFF == 8 and each:          # S_SYMBOL_STUBS
                    sections.append((addr, length, first, each))
        elif cmd == 2:
            symtab = struct.unpack('>4I', d[at + 8:at + 24])
        elif cmd == 0xB:                                # LC_DYSYMTAB
            indirect = struct.unpack('>2I', d[at + 56:at + 64])
        at += size
    found = {}
    if not symtab or not indirect:
        return found
    off, count, strings, _ = symtab
    for addr, length, first, each in sections:
        for k in range(length // each):
            if first + k >= indirect[1]:
                break
            p = indirect[0] + 4 * (first + k)
            i = struct.unpack('>I', d[p:p + 4])[0]
            if i < count:                   # not INDIRECT_SYMBOL_LOCAL/ABS
                p = struct.unpack('>I', d[off + 12 * i:off + 12 * i + 4])[0]
                end = d.index(b'\0', strings + p)
                found[addr + each * k] = d[strings + p:end].decode('latin-1')
    return found


def analyse(words):
    """(message IDs, branch targets) of one function."""
    regs, stored, compared, targets = {}, set(), set(), []
    for a, w in words:
        op, rd, ra = w >> 26, w >> 21 & 31, w >> 16 & 31
        imm = (w & 0xFFFF) - ((w & 0x8000) << 1)
        if op == 14:                                    # li, addi
            if ra == 0:
                regs[rd] = imm
            elif ra in regs:
                regs[rd] = regs[ra] + imm
            else:
                regs.pop(rd, None)
        elif op == 15 and ra == 0:                      # lis
            regs[rd] = imm << 16
        elif op == 15 and ra in regs:                   # addis
            regs[rd] = regs[ra] + (imm << 16)
        elif op == 24 and rd in regs:                   # ori
            regs[ra] = regs[rd] | (w & 0xFFFF)
        elif op == 36 and rd in regs:                   # stw
            stored.add(regs[rd])
        elif op in (10, 11):                            # cmpli, cmpi
            compared.add(imm if op == 11 else w & 0xFFFF)
        elif op == 31 and (w >> 1 & 0x3FF) in (0, 32):  # cmpw, cmplw
            compared.update(regs[r] for r in (ra, w >> 11 & 31) if r in regs)
        elif op == 18:                                  # b, bl
            to = (w & 0x03FFFFFC) - ((w & 0x02000000) << 1)
            targets.append(to if w & 2 else a + to)
    ids = {n for n in stored if n + 100 in compared and subsystem(n)}
    return ids, targets


def functions(image):
    """start -> (ids, targets), and exported or local name -> start."""
    starts, names = sorted({v for v, _ in image.symbols}), {}
    for value, name in image.symbols:
        names[name] = value
    ends = dict(zip(starts, starts[1:] + [0xFFFFFFFF]))
    return {s: analyse(image.words(s, ends[s])) for s in starts}, names


def reachable(images, programs):
    """ID -> (stub names, files that import a way to it)."""
    built = {p: functions(i) + (symbol_stubs(i),) for p, i in images.items()}
    exports = {}
    for p, image in images.items():
        for name, start in built[p][1].items():
            if start in built[p][0]:
                exports.setdefault(name, (p, start))
    found = {}
    for user, image in images.items():
        todo = [exports[n] for n in image.imports if n in exports]
        # the program itself may have MIG stubs compiled in
        if user in programs:
            todo += [(user, s) for s, (ids, _) in built[user][0].items() if ids]
        seen = set()
        while todo:
            path, start = todo.pop()
            if (path, start) in seen or start not in built[path][0]:
                continue
            seen.add((path, start))
            funcs, names, stubs = built[path]
            ids, targets = funcs[start]
            for n in ids:
                label = sorted(k for k, v in names.items() if v == start)[0]
                entry = found.setdefault(n, (set(), set()))
                entry[0].add(label.lstrip('_'))
                entry[1].add(os.path.basename(user))
            for to in targets:
                if to in stubs:
                    if stubs[to] in exports:
                        todo.append(exports[stubs[to]])
                else:
                    todo.append((path, to))
    return found


def handled_messages():
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'src')
    text = open(os.path.join(src, 'mach.c')).read()
    text = re.sub(r'^\s*case \d+:\s*/\* TODO.*$', '', text, flags=re.M)
    done = {int(n) for n in re.findall(r'\bcase (\d+):', text)}
    server = open(os.path.join(src, 'nameserver.c')).read()
    return done | {int(n) for n in re.findall(r'\bid == (4\d\d)\b', server)}


def load(root, programs):
    todo = [(p, p) for p in programs] + [(missing.SYSTEM, missing.SYSTEM)]
    seen, loaded = set(), {}
    while todo:
        path, program = todo.pop(0)
        path = path.replace('@executable_path', os.path.dirname(program))
        host = missing.resolve(root, path)
        if not host:
            print('not found: ' + path, file=sys.stderr)
            continue
        if host in seen:
            continue
        seen.add(host)
        try:
            loaded[path] = missing.MachO(open(host, 'rb').read())
        except ValueError as why:
            print('%s: %s' % (path, why), file=sys.stderr)
            continue
        todo += [(lib, program) for lib in loaded[path].libs]
    return loaded


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('root')
    ap.add_argument('programs', nargs='+')
    ap.add_argument('--log')
    ap.add_argument('--cases', action='store_true')
    args = ap.parse_args()
    images = load(args.root, args.programs)
    if missing.SYSTEM not in images:
        sys.exit('no ' + missing.SYSTEM + ' under ' + args.root)
    hit = set()
    if args.log:
        with open(args.log, errors='replace') as f:
            hit = {int(n) for n in re.findall(r'unimplemented mach message (\d+)', f.read())}

    found, done = reachable(images, args.programs), handled_messages()
    for image in images.values():
        funcs, names = functions(image)
        for name, start in names.items():
            for n in funcs.get(start, (set(),))[0]:
                if n in hit and n not in found:
                    found[n] = ({name.lstrip('_')}, set())
    for n in list(found):
        if all(x.startswith(('bootstrap_', 'netname_')) for x in found[n][0]):
            del found[n]
    todo = sorted((set(found) | hit) - done)
    print('MIG messages (* = seen in log)')
    for n in todo:
        names, users = found.get(n, ({'?'}, set()))
        print('%s %6d %-14s %-40s %s' % ('*' if n in hit else ' ', n, subsystem(n) or '-',
              ' '.join(sorted(names)), ' '.join(sorted(users)[:4])))
    print('%d missing of %d reachable, from %d files' %
          (len(todo), len(found), len(images)))

    table, have, traps = missing.stubs(images[missing.SYSTEM]), missing.handled(), {}
    for path, image in images.items():
        if path != missing.SYSTEM:
            for name in image.imports:
                for n in table.get(name, ()):
                    if n not in have:
                        traps.setdefault(n, set()).add(name.lstrip('_'))
    print('\nSyscalls and traps')
    for n in sorted(traps, key=lambda n: (n < 0, abs(n))):
        print('  %6d %s' % (n, ' '.join(sorted(traps[n])[:3])))

    if args.cases:
        print()
        for n in todo:
            print('    case %d:  /* TODO %s */' % (n, ' '.join(sorted(found.get(n, ({'?'},))[0]))))
        print('        rc_log("TODO mach message %u\\n", id);\n'
              '        ret = (uint32_t)MIG_BAD_ID;\n        break;')


if __name__ == '__main__':
    main()
