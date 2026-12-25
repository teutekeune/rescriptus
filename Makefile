CROSS  ?= arm-linux-gnueabihf-
CC      = $(CROSS)gcc
CFLAGS  = -std=gnu99 -O2 -Wall -Wextra -marm -march=armv7-a+fp
SRC     = src/main.c src/jit.c src/translate.c src/macho.c

ppcrun: $(SRC) src/ppc.h src/arm.h
	$(CC) $(CFLAGS) -static -o $@ $(SRC)

# needs powerpc binutils and qemu-user
test: ppcrun tests/interrupt tests/trap
	qemu-arm tests/interrupt
	qemu-arm tests/trap
	sh tests/run.sh

tests/interrupt: tests/interrupt.c src/jit.c src/translate.c src/ppc.h src/arm.h
	$(CC) $(CFLAGS) -Isrc -static -o $@ tests/interrupt.c src/jit.c src/translate.c

tests/trap: tests/trap.c src/jit.c src/translate.c src/ppc.h src/arm.h
	$(CC) $(CFLAGS) -Isrc -static -o $@ tests/trap.c src/jit.c src/translate.c

clean:
	rm -rf ppcrun tests/out tests/interrupt tests/trap
