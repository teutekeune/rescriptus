CROSS  ?= arm-linux-gnueabihf-
CC      = $(CROSS)gcc
CFLAGS  = -std=gnu99 -O2 -Wall -Wextra -marm -march=armv7-a+neon-vfpv3 -ffp-contract=off
CORE    = src/jit.c src/translate.c src/fallback.c \
          third_party/ptolemy/interp.c third_party/ptolemy/altivec.c
SRC     = src/main.c src/macho.c src/syscall.c src/attrlist.c src/screen.c src/mach.c src/process.c src/ports.c src/nameserver.c src/signals.c src/threads.c src/gmem.c $(CORE)
HDR     = src/gmem.h src/syscall.h src/screen.h src/ppc.h src/cpu.h src/arm.h src/commpage.h src/ports.h src/hostmach.h src/signals.h src/threads.h third_party/ptolemy/ppc.h

ppcrun: $(SRC) $(HDR)
	$(CC) $(CFLAGS) -static -pthread -o $@ $(SRC) -lm

# needs powerpc binutils and qemu-user
test: ppcrun tests/interrupt tests/trap tests/window
	qemu-arm tests/window
	qemu-arm tests/interrupt
	qemu-arm tests/trap
	sh tests/run.sh

tests/interrupt: tests/interrupt.c $(CORE) $(HDR)
	$(CC) $(CFLAGS) -Isrc -static -pthread -o $@ tests/interrupt.c $(CORE) -lm

tests/trap: tests/trap.c $(CORE) $(HDR)
	$(CC) $(CFLAGS) -Isrc -static -pthread -o $@ tests/trap.c $(CORE) -lm

tests/window: tests/window.c src/gmem.c src/gmem.h
	$(CC) $(CFLAGS) -Isrc -static -o $@ tests/window.c src/gmem.c

ppcbench: bench/bench.c bench/kernels.h $(CORE) $(HDR)
	$(CC) $(CFLAGS) -Isrc -static -pthread -o $@ bench/bench.c $(CORE) -lm

# armv7 iOS 8 build, no Apple SDK: checks the toolchain, then builds ios/out
.PHONY: ios
ios:
	sh ios/check.sh && sh ios/build.sh

clean:
	rm -rf ppcrun ppcrun-mock ppcbench tests/out tests/interrupt tests/trap tests/window

# message translation and name server, with a stand-in for Mach
ppcrun-mock: $(SRC) $(HDR) src/ports.h src/hostmach.h tests/machmock.c
	$(CC) $(CFLAGS) -DRC_MOCK_MACH -Isrc -static -pthread -o $@ $(SRC) tests/machmock.c -lm

test-ports:
	sh tests/ports.sh

test-signals:
	sh tests/signals.sh
