# usage: attrlist, run where in.txt is. Writes getattrlist's reply for it (name,
# type, data length) to stdout: whole, then cut to 20 bytes with the full size
# reported. Exit status 0, or the number of the step that failed.
.macro sys n, step
 li 0,\n
 sc
 b fail\step
.endm
.macro fails step
fail\step:
 li 3,\step
 b die
.endm
.macro addr r, what
 lis \r,\what@ha
 addi \r,\r,\what@l
.endm
.globl _start
_start:
 addr 3,path
 addr 4,list
 addr 5,buf
 li 6,64
 li 7,0
 sys 220,1
 li 3,1
 addr 4,buf
 lwz 5,0(4)             # the reported length
 sys 4,2
 addr 3,path            # into 20 bytes, FSOPT_REPORT_FULLSIZE
 addr 4,list
 addr 5,small
 li 6,20
 li 7,4
 sys 220,3
 li 3,1
 addr 4,small
 li 5,24                # the last 4 must still be zero
 sys 4,4
 li 3,0
die:
 li 0,1
 sc
 nop
 fails 1
 fails 2
 fails 3
 fails 4
.data
path: .asciz "in.txt"
.align 2
list: .short 5, 0
      .long 0x9, 0, 0, 0x200, 0        # NAME|OBJTYPE, DATALENGTH
buf:  .space 64
small: .space 24
