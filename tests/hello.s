# Static program: print argv[1] and a newline, exit with argc.
.globl _start
_start:
 lwz 20,0(1)            # argc
 lwz 21,8(1)            # argv[1]
 mr 22,21
1: lbz 5,0(22)
 cmpwi 5,0
 beq 2f
 addi 22,22,1
 b 1b
2: li 5,10
 stb 5,0(22)
 li 0,4
 li 3,1
 mr 4,21
 subf 5,21,22
 addi 5,5,1
 sc
 b 3f                   # skipped on success
 li 0,1
 mr 3,20
 sc
 nop
3: li 0,1
 li 3,99
 sc
