# Guest threads: four threads add to one counter with lwarx/stwcx., each posts a
# semaphore and ends itself. The first thread busy-waits (needs preemption),
# collects the posts, then checks timeout and destroy. Exit status 42 is good.
.set MSG, 0x200000
.set COUNT, 0x201000
.set SEM, 0x201004
.macro trap n
 li 0,\n
 sc
.endm
.macro put reg, off
 stw \reg,\off(31)
.endm
.macro set off, val
 lis 4,\val@h
 ori 4,4,\val@l
 stw 4,\off(31)
.endm
.macro call id, size
 set 0,0x1513
 set 20,\id
 mr 3,31
 li 4,3
 li 5,\size
 li 6,256
 trap -31
 cmpwi 3,0
 bne fail
.endm
.globl _start
_start:
 lis 31,MSG@h
 lis 30,COUNT@h
 ori 30,30,COUNT@l
 set 32,0                       # semaphore_create(policy 0, value 0)
 set 36,0
 call 3418,40
 lwz 29,28(31)
 stw 29,4(30)
 li 28,4
spawn:
 set 32,1                       # thread_create_running(flavor 1, 40 words)
 set 36,40
 li 4,0
 li 5,40
 mtctr 5
 addi 6,31,36
zero:
 stwu 4,4(6)
 bdnz zero
 lis 4,child@h
 ori 4,4,child@l
 put 4,40                       # srr0
 call 3412,200
 addi 28,28,-1
 cmpwi 28,0
 bne spawn
spin:                           # no calls in here
 lwz 4,0(30)
 cmpwi 4,20000
 bne spin
 li 28,4
collect:
 lwz 3,4(30)
 trap -36                       # semaphore_wait
 cmpwi 3,0
 bne fail
 addi 28,28,-1
 cmpwi 28,0
 bne collect
 lwz 3,4(30)
 li 4,0
 lis 5,0x10                     # about 1 ms
 trap -38                       # semaphore_timedwait
 cmpwi 3,49
 bne fail
 set 0,0x80001513               # semaphore_destroy(a port descriptor)
 set 20,3419
 set 24,1
 put 29,28
 mr 3,31
 li 4,3
 li 5,40
 li 6,256
 trap -31
 lwz 3,4(30)
 trap -33                       # now an invalid name
 cmpwi 3,15
 bne fail
 li 3,42
 trap 1
fail:
 li 3,1
 trap 1
child:
 lis 30,COUNT@h
 ori 30,30,COUNT@l
 li 5,5000
 mtctr 5
add:
 lwarx 4,0,30
 addi 4,4,1
 stwcx. 4,0,30
 bne add
 bdnz add
 lwz 3,4(30)
 trap -33                       # semaphore_signal
 trap -27                       # thread_terminate(mach_thread_self())
 lis 31,MSG@h
 ori 31,31,0x800
 stw 3,8(31)
 set 0,0x1513
 set 20,3600
 mr 3,31
 li 4,3
 li 5,24
 li 6,256
 trap -31
 li 3,2                         # not reached
 trap 1
