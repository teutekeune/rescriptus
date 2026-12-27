.section .text.start,"ax"
.globl _start
_start:
    stwu 1,-64(1)
    bl main
    li 0,1
    sc
