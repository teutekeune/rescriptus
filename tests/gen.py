#!/usr/bin/env python3
"""Random differential test. Same code runs natively under qemu-ppc and
through the translator; both dump registers and memory, which must match."""
import random, sys
random.seed(int(sys.argv[1]))
R = lambda: random.randint(14, 25)
I = lambda: random.randint(-32768, 32767)
U = lambda: random.randint(0, 65535)
S = lambda: random.randint(0, 31)
F = lambda: random.randint(0, 7)

print(""".globl _start
_start:
 lis 31,buf@ha
 addi 31,31,buf@l
 li 0,0
 mtxer 0
 mtcr 0""")
for r in range(14, 26):
    v = random.choice([0, 1, 0xffffffff, 0x80000000, 0x7fffffff, random.getrandbits(32)])
    print(f" lis {r},{v>>16}\n ori {r},{r},{v&65535}")

for n in range(600):
    d, a, b = R(), R(), R()
    dot = random.choice(["", "."])
    k = random.randrange(13)
    if k == 0:
        op = random.choice("add addc adde subf subfc subfe mullw mulhw mulhwu and andc or orc nor xor nand eqv slw srw sraw".split())
        print(f" {op}{dot} {d},{a},{b}")
    elif k == 1:
        op = random.choice("neg addze subfze addme subfme cntlzw extsb extsh".split())
        print(f" {op}{dot} {d},{a}")
    elif k == 2:
        op = random.choice("addi addis addic subfic mulli addic.".split())
        v = I()
        if op in ("addi", "addis"): a = random.choice([a, a, 31]) if op == "addi" else a
        print(f" {op} {d},{a},{v}")
    elif k == 3:
        print(f" {random.choice(['ori','oris','xori','xoris','andi.','andis.'])} {d},{a},{U()}")
    elif k == 4:
        print(f" {random.choice(['rlwinm','rlwimi'])}{dot} {d},{a},{S()},{S()},{S()}")
        print(f" rlwnm {d},{a},{b},{S()},{S()}")
        print(f" srawi{dot} {b},{d},{S()}")
    elif k == 5:
        print(f" cmpw {F()},{a},{b}\n cmplw {F()},{a},{b}\n cmpwi {F()},{a},{I()}\n cmplwi {F()},{a},{U()}")
    elif k == 6:
        op = random.choice("crand cror crxor crnor creqv crandc crorc crnand".split())
        print(f" {op} {S()},{S()},{S()}\n mfcr {d}\n mtcrf {random.randrange(256)},{a}")
    elif k == 7:
        op = random.choice("lwz lbz lhz lha stw stb sth".split())
        print(f" {op} {d},{random.randrange(0,250)}(31)")
    elif k == 8:
        op = random.choice("lwzx lbzx lhzx lhax lwbrx stwx stbx sthx stwbrx".split())
        print(f" andi. 26,{a},252\n {op} {d},31,26")
    elif k == 9:
        print(f" mr 27,31\n {random.choice(['lwzu','stwu','lbzu','sthu'])} {d},8(27)\n subf {a},31,27")
        o = 4*random.randrange(40)
        print(f" mr 13,31\n stmw 20,128(31)\n stmw 24,{o}(13)\n lmw 24,{o}(13)")
    elif k == 12:
        nb, r = random.randint(1, 32), random.randint(14, 18)
        print(f" addi 27,31,{random.randrange(200)}\n {random.choice(['lswi','stswi'])} {r},27,{nb}")
        print(f" tw 27,{a},{a}")           # every condition but "equal": never fires
    elif k == 10:
        # forward conditional branch, then a counted loop
        c = random.choice("beq bne blt bgt ble bge".split())
        print(f" {c} {F()},1f\n addi {d},{d},7\n1:")
        print(f" li 28,{random.randrange(1,6)}\n mtctr 28\n2: add {d},{d},{a}\n bdnz 2b")
    else:
        print(f" bl 3f\n b 4f\n3: mflr 29\n addi {d},{d},3\n blr\n4:")
        print(f" divwu {d},{a},28\n" if False else f" ori 28,{b},1\n divwu {d},{a},28")

# divw: avoid the architecturally undefined cases
print(" li 28,-7\n divw 14,15,28\n li 0,0")
print(" mfcr 26\n li 29,0\n li 30,0\n addze 30,30\n mr 27,31")
print(" stmw 14,256(31)\n li 0,4\n li 3,1\n mr 4,31\n li 5,328\n sc\n nop")
print(" li 0,1\n li 3,0\n sc\n nop")
print(".data\nbuf:")
for _ in range(82): print(f" .long {random.getrandbits(32)}")
