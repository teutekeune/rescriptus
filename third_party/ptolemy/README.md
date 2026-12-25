Code from Ptolemy, https://github.com/dadanobel/ptolemy, commit 38e5607, files
from epicycle/. Ptolemy's own code is GPL-2.0-or-later (text in LICENSE here).

interp.c, altivec.c, ppc.h, smp.h

Changed for rescriptus (December 2026): in interp.c, a __uint128_t product is
computed with 64-bit arithmetic so that it builds on 32-bit ARM. In interp.c
and ppc.h, __APPLE__ sections replace clock_gettime() and thread-local storage
for old iOS.
Ptolemy's MMU is not used; src/fallback.c supplies flat guest memory.
