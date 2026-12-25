# Self-modifying code must be picked up after icbi, even through chained blocks.
.globl _start
_start:
 li 20,4
 mtctr 20
1: bl f                 # run a few times so the blocks get chained
 bdnz 1b
 mr 21,3
 lis 9,f@ha
 addi 9,9,f@l
 lis 10,0x3860          # encoding of "li 3,..."
 ori 10,10,40
 stw 10,0(9)
 dcbst 0,9
 sync
 icbi 0,9
 isync
 bl f
 add 3,3,21             # 2 + 40
 li 0,1
 sc
 nop
f: li 3,2
 blr
