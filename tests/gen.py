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
print(" lis 27,fin@ha\n addi 27,27,fin@l")
for r in range(1, 11):
    print(f" lfd {r},{8*(r-1)}(27)")
FR = lambda: random.randint(1, 10)

for n in range(600):
    d, a, b = R(), R(), R()
    dot = random.choice(["", "."])
    k = random.randrange(21)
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
    elif k == 13:                       # floating point arithmetic
        x, y, z, w = FR(), FR(), FR(), FR()
        op = random.choice("fadd fsub fdiv fadds fsubs fdivs".split())
        print(f" {op} {x},{y},{z}")
        print(f" {random.choice(['fmul','fmuls'])} {w},{x},{y}")
        op = random.choice("fmadd fmsub fnmadd fnmsub fmadds fmsubs".split())
        print(f" {op} {z},{w},{x},{y}")
        op = random.choice(['frsp','fneg','fabs','fmr','fctiw','fctiwz'])
        print(f" {op} {y},{x}")
        if op.startswith("fctiw"):      # upper half is undefined: keep the lower
            print(f" addi 27,31,{4*random.randrange(60)}\n stfiwx {y},0,27\n lfd {y},{8*random.randrange(30)}(31)")
        print(f" fcmpu {F()},{x},{w}")
    elif k == 14:                       # floating point loads and stores
        o = 8 * random.randrange(30)
        print(f" stfd {FR()},{o}(31)\n lfs {FR()},{o}(31)\n stfs {FR()},{o+4}(31)\n lfd {FR()},{o}(31)")
    elif k == 15:                       # other things left to the interpreter
        o = 4 * random.randrange(56)
        print(f" addi 27,31,{o}\n lwarx {d},0,27\n stwcx. {a},0,27")
        print(f" {random.choice(['addo','subfo','mullwo','addco','addeo'])}{dot} {d},{a},{b}")
        print(f" mcrf {F()},{F()}\n mfxer {b}")
        if random.random() < 0.3:
            print(f" dcbz 0,27")
    elif k == 16:                       # FP memory forms and conversions
        o = 8 * random.randrange(2, 28)
        x, y = FR(), FR()
        print(f" addi 27,31,{o}\n li 26,{8*random.randrange(-2, 3)}")
        op = random.choice("lfsx lfdx stfsx stfdx lfsux lfdux stfsux stfdux".split())
        print(f" {op} {x},27,26\n {random.choice(['lfsu','lfdu','stfsu','stfdu'])} {y},8(27)")
        print(f" subf 26,31,27")
    elif k == 17:                       # indirect calls, repeated
        print(f" lis 28,5f@ha\n addi 28,28,5f@l\n li 27,{random.randrange(2,9)}")
        print(f"6: mtctr 28\n bctrl\n addic. 27,27,-1\n bne 6b\n b 7f")
        print(f"5: add {d},{d},{a}\n mflr 29\n blr\n7:")
    elif k == 18:                       # non-default rounding modes
        x, y, z = FR(), FR(), FR()
        print(f" mtfsfi 7,{random.randrange(4)}")
        print(f" {random.choice(['fadd','fsub','fmul','fdiv'])} {x},{y},{z}")
        print(f" fctiwz {y},{x}\n addi 27,31,{4*random.randrange(60)}\n stfiwx {y},0,27")
        print(f" lfd {y},{8*random.randrange(30)}(31)\n mtfsfi 7,0")
    elif k == 19:                       # compare directly followed by branch
        f = F()
        first = random.choice([f"cmpw {f},{a},{b}", f"cmplw {f},{a},{b}",
                               f"cmpwi {f},{a},{I()}", f"cmplwi {f},{a},{U()}",
                               f"cmpw {f},{a},{a}", f"andi. {d},{a},{U() & 7}",
                               f"add. {d},{a},{b}"])
        if "." in first:
            f = 0
        cc = random.choice("eq ne lt gt le ge so ns".split())
        if random.random() < 0.8:
            print(f" {first}\n b{cc} {f},1f\n addi {d},{d},11\n1:")
        else:                           # conditional return
            print(f" bl 8f\n b 9f\n8: {first}\n b{cc}lr {f}\n addi {d},{d},13\n blr\n9:")
    elif k == 20:                       # fsel, mffs, stfiwx, mtfsf
        x, y, z, w = FR(), FR(), FR(), FR()
        o = 4 * random.randrange(8, 48)
        print(f" fsel {x},{y},{z},{w}\n mffs {y}\n addi 27,31,{o}\n stfiwx {y},0,27\n lfd {y},8(31)")
        print(f" lwz {d},{o}(31)\n clrlwi {d},{d},30\n stw {d},{o}(31)")  # compare rounding mode only
        print(f" mtfsf {random.randrange(256)&0xfc},{z}\n mtfsfi 7,0")   # no exception enables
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
print(" stmw 14,256(31)")
for r in range(1, 11):
    print(f" stfd {r},{320+8*r}(31)")
print(" li 0,4\n li 3,1\n mr 4,31\n li 5,408\n sc\n nop")
print(" li 0,1\n li 3,0\n sc\n nop")
print(".data\nbuf:")
for _ in range(102): print(f" .long {random.getrandbits(32)}")
print("fin:")
import struct
for _ in range(10):
    v = random.choice([1e-40, -3e-45, 3.5e38, 1e-46, 16777217.0, 0.0, -0.0, 1.0, -1.5, 1e300, 1e-310, float("inf"), float("nan"),
                       2147483648.5, random.uniform(-1e6, 1e6), random.random()])
    hi, lo = struct.unpack(">II", struct.pack(">d", v))
    print(f" .long {hi},{lo}")
