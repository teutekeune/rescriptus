# Guest commpage at 0xffff8000, written for rescriptus (no XNU code).
# Addresses and register contracts follow xnu-792 (Mac OS X 10.4).
# Reports one CPU, 32-byte cache lines, no AltiVec, no 64-bit.
.text
base:
 .ascii "commpage 32-bit"
.org 0x01e
 .short 2
.org 0x020
 .long 0x10018004            # stfiwx, 1 CPU, UP, 32-byte lines
.org 0x026
 .short 32
.org 0x040
 .long 0x43300000,0          # 2^52
 .long 0x412e8480,0          # 10^6
 .long 0xfefefefe,0xfefefeff
 .long 0x80808080,0x80808080

.org 0x080                   # compare_and_swap32(old, new, ptr)
cas32:
1: lwarx 7,0,5
 cmplw 7,3
 bne 2f
 stwcx. 4,0,5
 bne 1b
 li 3,1
 blr
2: li 3,0
 blr
.org 0x180                   # memory barrier
 sync
 blr
.org 0x1a0                   # atomic_add32(amount, ptr) -> new value
1: lwarx 5,0,4
 add 6,3,5
 stwcx. 6,0,4
 bne 1b
 mr 3,6
 blr
.org 0x200                   # mach_absolute_time
1: mftbu 3
 mftb 4
 mftbu 5
 cmplw 3,5
 bne 1b
 blr
.org 0x220                   # spin_lock_try(lock)
 mr 5,3
 li 3,1
1: lwarx 4,0,5
 cmpwi 4,0
 bne 2f
 li 6,-1
 stwcx. 6,0,5
 beqlr
 b 1b
2: li 3,0
 blr
.org 0x260                   # spin_lock(lock): yield while it is held
 mr 5,3
1: lwarx 4,0,5
 cmpwi 4,0
 bne 2f
 li 6,-1
 stwcx. 6,0,5
 bne 1b
 blr
2: li 0,-59                  # swtch_pri
 li 3,0
 sc
 b 1b
.org 0x2a0                   # spin_unlock
 li 4,0
 stw 4,0(3)
 blr
.org 0x2c0                   # pthread_getspecific(index, tsd_offset)
 slwi 5,3,2
 li 0,0x7ff2
 sc
 add 5,5,4
 lwzx 3,3,5
 blr
.org 0x2e0                   # gettimeofday: "not here", libc makes the call
 li 3,1
 blr
.org 0x4e0                   # dcache flush
 blr
.org 0x520                   # icache_invalidate(start, len)
 cmpwi 4,0
 beqlr
 add 4,3,4
 rlwinm 3,3,0,0,26
1: icbi 0,3
 addi 3,3,32
 cmplw 3,4
 blt 1b
 sync
 isync
 blr
.org 0x580                   # pthread_self
 li 0,0x7ff2
 sc
 blr
.org 0x5c0                   # relinquish
 li 0,-60
 sc
 blr
.org 0x600                   # bzero(ptr, len)
 li 5,0
 cmplwi 4,0
 beqlr
 addi 6,3,-1
1: andi. 0,6,3              # until the next store would be word aligned
 cmpwi 1,0,3
 beq 1,2f
 stbu 5,1(6)
 addic. 4,4,-1
 bne 1b
 blr
2: cmplwi 4,4
 blt 4f
 addi 6,6,-3
3: stwu 5,4(6)
 addi 4,4,-4
 cmplwi 4,4
 bge 3b
 addi 6,6,3
4: cmplwi 4,0
 beqlr
 stbu 5,1(6)
 addi 4,4,-1
 b 4b
.org 0x780                   # bcopy(src, dst, len)
 mr 0,3
 mr 3,4
 mr 4,0
 b copy
.org 0x7a0                   # memcpy/memmove(dst, src, len): r3 preserved
copy:
 cmplwi 5,0
 beqlr
 cmplw 3,4
 beqlr
 bgt 5f
 addi 6,3,-1                 # forwards
 addi 7,4,-1
 srwi. 0,5,2
 beq 2f
 mtctr 0
 addi 6,6,-3
 addi 7,7,-3
1: lwzu 8,4(7)
 stwu 8,4(6)
 bdnz 1b
 addi 6,6,3
 addi 7,7,3
2: andi. 0,5,3
 beqlr
 mtctr 0
3: lbzu 8,1(7)
 stbu 8,1(6)
 bdnz 3b
 blr
5: add 6,3,5                 # backwards, for overlap
 add 7,4,5
 mtctr 5
6: lbzu 8,-1(7)
 stbu 8,-1(6)
 bdnz 6b
 blr
.org 0xf80                   # compare_and_swap32 with barrier
 b cas32
.org 0x1000                  # memset_pattern: r4 count, r8 dst, r9 pattern
 lfd 0,0(9)
 lfd 1,8(9)
1: cmplwi 4,16
 bltlr
 stfd 0,0(8)
 stfd 1,8(8)
 addi 8,8,16
 addi 4,4,-16
 b 1b
.org 0x1700
