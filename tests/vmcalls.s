# task_info, vm_region and vm_msync as MIG messages. Exit 42, or the failed step.
.set step, 0
.macro call id, a, b, c
    lis 9,0;        ori 9,9,0x1513;  stw 9,0(31)
    li 9,44;        stw 9,4(31)
    li 9,0x103;     stw 9,8(31)
    li 9,0x203;     stw 9,12(31)
    li 9,0;         stw 9,16(31);    stw 9,24(31);   li 9,1;  stw 9,28(31)
    li 9,\id;       stw 9,20(31)
    stw \a,32(31);  li 9,\b;         stw 9,36(31);   li 9,\c; stw 9,40(31)
    mr 3,31;        li 4,3;          li 5,44;        li 6,256
    li 7,0x203;     li 8,0;          li 9,0;         li 0,-31
    sc
.endm
.macro want reg, value
    .set step, step+1
    li 30,step
    lis 9,(\value)>>16
    ori 9,9,(\value)&0xffff
    cmpw \reg,9
    bne fail
.endm
.macro field off, value
    lwz 10,\off(31)
    want 10,\value
.endm
.globl _start
_start:
    lis 31,msg@ha;  addi 31,31,msg@l
    li 20,4;  li 21,2;  li 22,0;  lis 23,0x7000;  li 24,0x2000

    call 3405, 20, 8, 0             # TASK_BASIC_INFO
    want 3,0
    field 20,3505
    field 32,0
    field 36,8
    field 4,72
    call 3405, 21, 8, 0             # TASK_EVENTS_INFO
    field 36,8
    call 3405, 22, 8, 0             # unknown flavor
    field 32,4

    call 3800, 22, 10, 8            # first region from 0: the program
    want 3,0
    field 20,3900
    field 4,92
    field 48,0
    field 56,8
    call 3800, 23, 10, 8            # nothing that high
    field 32,1

    call 3810, 24, 0x1000, 2        # synchronous
    field 20,3910
    field 32,0
    call 3810, 24, 0x1000, 3        # both: invalid
    field 32,4

    li 3,42;  li 0,1;  sc;  nop
fail:
    mr 3,30;  li 0,1;  sc;  nop
.data
msg: .space 256
