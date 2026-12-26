# Each kernel: r3 = iterations in, r3 = result out, ends with sc.
# r4 = 0x20000, a scratch area (zeroed, then filled by the harness).
.globl int_k, br_k, mem_k, call_k, fp_k, end_k
int_k:
 mtctr 3
 li 3,1
 li 5,0
1: addi 5,5,13
 add 3,3,5
 xor 3,3,5
 rotlwi 3,3,5
 mulli 6,5,7
 add 3,3,6
 bdnz 1b
 sc
br_k:
 mtctr 3
 li 3,0
 li 5,0
1: addi 5,5,1
 andi. 6,5,1
 beq 2f
 addi 3,3,3
2: andi. 6,5,6
 bne 3f
 addi 3,3,5
3: cmpwi 5,1000
 blt 4f
 li 5,0
4: bdnz 1b
 sc
mem_k:
 mtctr 3
 li 3,0
 li 5,0
1: lwzx 6,4,5
 add 3,3,6
 addi 6,6,1
 stwx 6,4,5
 addi 5,5,4
 andi. 5,5,0x3ffc
 bdnz 1b
 sc
call_k:
 mtctr 3
 li 3,0
1: bl 2f
 bdnz 1b
 sc
2: addi 3,3,7
 blr
fp_k:
 mtctr 3
 lfd 1,0(4)             # x = 0
 lfd 2,8(4)             # k = 0.5
 lfd 3,16(4)            # step = 1.25
1: fmul 1,1,2
 fadd 1,1,3
 stfd 1,24(4)
 lfd 1,24(4)
 bdnz 1b
 fctiwz 4,1
 li 5,32
 stfiwx 4,4,5
 lwz 3,32(4)
 sc
end_k:
