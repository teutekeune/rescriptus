# rescriptus: PowerPC (32-bit) to ARMv7 user-mode translator

    make            # CROSS= for a native ARM build
    make test       # differential test against qemu-ppc
    qemu-arm ./ppcrun program [args...]   # static PPC Mach-O, or flat binary

## Layout
- bench/           native ARM against translated loops (make ppcbench)
- src/translate.c  decodes a PPC basic block and emits A32 code
- src/arm.h        ARM instruction encoders
- src/jit.c        code cache, dispatcher and block chaining
- src/fallback.c   runs untranslated instructions in Ptolemy's interpreter
- third_party/     code from other projects, with its licenses
- src/macho.c      static Mach-O loader (thin and fat)
- src/main.c       runner
- src/syscall.c    exit, read, write, open, close, lseek, mmap, munmap
- src/gmem.c       sparse guest address space

## iOS display bridge (armv7)

On iOS 8, the display path is split at the guest/native ABI boundary:

1. Tiger's PowerPC WindowServer sends IOKit MIG requests through Rescriptus.
2. `src/mach.c` implements the guest-facing IOKit subset used for the synthetic
   `IOFramebuffer` and its `IODisplay` child. `io_connect_map_memory` exposes
   a 768x1024, 32-bit xRGB guest framebuffer.
3. When that VRAM mapping is created, `screen_show()` hands its guest address
   to `src/screen.c`.
4. On the ARMv7 host, `src/screen.c` dynamically loads CoreFoundation,
   IOSurface, and IOMobileFramebuffer. It copies xRGB pixels into a BGRA
   IOSurface and presents that surface as framebuffer layer 0.

The guest IOKit objects are synthetic; guest Mach port names and PowerPC
structures are never passed to the native frameworks. The native presenter
uses IOSurface and IOMobileFramebuffer directly; it does not need to call the
public IOKit.framework API to submit each frame. Set `RC_SCREEN=1` to enable
presentation. The current bridge is specific to the 768x1024 iPad mini panel
and does not yet implement general display modes, scaling, or input.

`ios/fill.c` is the standalone native presentation test. The `takeover.sh`
wrapper can stop SpringBoard/backboardd for an isolated takeover, but that is
not a requirement of the IOSurface/IOMobileFramebuffer presentation path.

## Works
Integer arithmetic, logic, shifts/rotates, compares, CR logic, carry,
branches, integer loads/stores (incl. update, indexed, byte-reversed,
multiple, string immediate), traps, LR/CTR/XER, icbi.

## Missing, roughly in the order Mac OS X userspace will need it
1. Native atomics (lwarx/stwcx. are interpreted and only safe with one thread)
2. mftb, mfspr VRSAVE, dcbz (32 bytes on the CPUs OS X expects), lswx/stswx
3. FPU: single-precision and fused arithmetic are still interpreted
4. Dynamic Mach-O: Tiger dyld starts (RC_ROOT=tree ppcrun program) but needs
   the commpage and many more syscalls and Mach traps
5. The other Darwin syscalls (stat, ioctl, ...) and Mach traps, with
   byte-swapping of every structure
6. The commpage at 0xffff8000
7. Signals, threads (per-thread cpu state, locked code cache)
8. AltiVec on NEON (interpreted today)
9. Speed: cache CR and FPRs in registers, better use of cached GPRs

## Known limits
- jit_interrupt() stops guest code at the next backward or indirect branch.
  Guest signal delivery and thread scheduling are not built on it yet, and
  the block table and code cache are still not thread safe.
- Translated FP arithmetic and compares do not update the FPSCR status bits,
  and NaN selection can differ when one operand is a signalling NaN.
- The block table is direct mapped; collisions retranslate until a flush.
- Self-modifying code is only noticed through icbi.
- The code cache is mapped RWX. A Mach-O kernel that enforces code signing
  or W^X will need that relaxed (or an mprotect RW/RX scheme).
- Syscall pointers are bounds-checked, translated loads and stores are not.
- Guest programs open host files directly; do not run untrusted ones.
- mmap copies file contents (no shared writable mappings) and ignores page
  protections.
