# usage: files INPUT OUTPUT. Exercises the file and memory syscalls.
# Exit status 0, or the number of the step that failed.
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
.globl _start
_start:
 lwz 20,8(1)            # argv[1]
 lwz 21,12(1)           # argv[2]
 li 3,0                 # mmap an 8 KB anonymous buffer
 li 4,8192
 li 5,3
 li 6,0x1002
 li 7,-1
 li 8,0
 li 9,0
 sys 197,1
 mr 22,3
 mr 3,20                # open the input
 li 4,0
 sys 5,2
 mr 23,3
 mr 4,22                # read it all
 li 5,4096
 sys 3,3
 mr 24,3                # length
 mr 3,23                # lseek(fd, -4, SEEK_END)
 li 4,-1
 li 5,-4
 li 6,2
 sys 199,4
 cmpwi 3,0
 bne fail4
 addi 9,24,-4
 cmpw 4,9
 bne fail4
 mr 3,23                # the next read sees the last 4 bytes
 addi 4,22,4096
 li 5,16
 sys 3,5
 cmpwi 3,4
 bne fail5
 li 3,0                 # map the file
 li 4,4096
 li 5,1
 li 6,2
 mr 7,23
 li 8,0
 li 9,0
 sys 197,6
 mr 25,3
 mr 3,23
 sys 6,7
 mr 3,21                # create the output: O_WRONLY|O_CREAT|O_TRUNC
 li 4,0x601
 li 5,420
 sys 5,8
 mr 26,3
 mr 4,25                # from the file mapping
 mr 5,24
 sys 4,9
 mr 3,26                # and the tail from the read buffer
 addi 4,22,4096
 li 5,4
 sys 4,10
 mr 3,26
 sys 6,11
 mr 3,25
 li 4,4096
 sys 73,12
 addi 3,20,0            # open a missing file: must fail with ENOENT
 li 4,0
 stb 4,1(20)
 li 9,0x7e              # one-character name "~"
 stb 9,0(20)
 li 0,5
 sc
 b 1f
 b fail13
1: cmpwi 3,2
 bne fail13
 li 3,0                 # getgroups(0, NULL): how many
 li 4,0
 sys 79,14
 mr 27,3
 li 3,16                # then the list, into the buffer
 mr 4,22
 sys 79,15
 cmpw 3,27
 bne fail15
 li 3,0                 # getfsstat(NULL): one file system
 li 4,0
 li 5,0
 sys 18,16
 cmpwi 3,1
 bne fail16
 mr 3,22                # and its mount point, "/"
 li 4,272
 li 5,0
 sys 18,17
 cmpwi 3,1
 bne fail17
 lhz 3,75(22)
 cmpwi 3,0x2f00
 bne fail17
 li 3,0
die:
 li 0,1
 sc
 nop
 fails 1
 fails 2
 fails 3
 fails 4
 fails 5
 fails 6
 fails 7
 fails 8
 fails 9
 fails 10
 fails 11
 fails 12
 fails 13
 fails 14
 fails 15
 fails 16
 fails 17
