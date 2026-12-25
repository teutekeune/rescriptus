CROSS  ?= arm-linux-gnueabihf-
CC      = $(CROSS)gcc
CFLAGS  = -std=gnu99 -O2 -Wall -Wextra -marm -march=armv7-a+fp
SRC     = src/main.c src/jit.c src/translate.c

ppcrun: $(SRC) src/ppc.h src/arm.h
	$(CC) $(CFLAGS) -static -o $@ $(SRC)

# needs powerpc binutils and qemu-user
test: ppcrun
	sh tests/run.sh

clean:
	rm -rf ppcrun tests/out
