"""MIPS III instruction fields. Never dispatch on a guest opcode at runtime."""
from __future__ import annotations

from dataclasses import dataclass


def table(s):
    return {n: key for n, key in enumerate(s.split()) if key != "-"}


MAJOR = table("""
-     -     j     jal    beq    bne     blez  bgtz
addi  addiu slti  sltiu  andi   ori     xori  lui
-     -     -     -      beql   bnel    blezl bgtzl
daddi daddiu ldl  ldr    -      -       -     -
lb    lh    lwl   lw     lbu    lhu     lwr   lwu
sb    sh    swl   sw     sdl    sdr     swr   cache
ll    lwc1  -     -      lld    ldc1    -     ld
sc    swc1  -     -      scd    sdc1    -     sd
""")
SPECIAL = table("""
sll   -     srl   sra   sllv   -      srlv   srav
jr    jalr  -     -     syscall break -      sync
mfhi  mthi  mflo  mtlo  dsllv  -      dsrlv  dsrav
mult  multu div   divu  dmult  dmultu ddiv   ddivu
add   addu  sub   subu  and    or     xor    nor
-     -     slt   sltu  dadd   daddu  dsub   dsubu
tge   tgeu  tlt   tltu  teq    -      tne    -
dsll  -     dsrl  dsra  dsll32 -      dsrl32 dsra32
""")
REGIMM = table("""
bltz bgez bltzl bgezl - - - -
tgei tgeiu tlti tltiu teqi - tnei -
bltzal bgezal bltzall bgezall
""")
SYS = {1: "tlbr", 2: "tlbwi", 6: "tlbwr", 8: "tlbp", 24: "eret"}
FOPS = table("""
add sub mul div sqrt abs mov neg
round_l trunc_l ceil_l floor_l round_w trunc_w ceil_w floor_w
""") | {32: "cvt_s", 33: "cvt_d", 36: "cvt_w", 37: "cvt_l"}
LIKELY = set("beql bnel blezl bgtzl bltzl bgezl bltzall bgezall bc1fl bc1tl".split())
LINK = {"bltzal", "bgezal", "bltzall", "bgezall", "jal", "jalr"}
BRANCH = set("beq bne blez bgtz bltz bgez bgezal bltzal bc1f bc1t".split()) | LIKELY
JUMP = {"j", "jal", "jr", "jalr"}
DELAYED = BRANCH | JUMP
TERMINAL = {"eret", "syscall", "break", "unknown"}


@dataclass(frozen=True, slots=True)
class Insn:
    pc: int
    op: str
    rs: int
    rt: int
    rd: int
    sa: int
    imm: int
    target: int | None

    @property
    def uimm(self):
        return self.imm & 65535


def decode(pc, word):
    k, fn = word >> 26, word & 63
    rs, rt, rd, sa = (word >> shift & 31 for shift in (21, 16, 11, 6))
    imm = (word & 65535) - (65536 if word & 32768 else 0)
    op = MAJOR.get(k)
    if k == 0:
        op = SPECIAL.get(fn)
    elif k == 1:
        op = REGIMM.get(rt)
    elif k == 16:
        op = SYS.get(fn) if rs == 16 else {0: "mfc0", 4: "mtc0"}.get(rs)
    elif k == 17:
        op = {0: "mfc1", 1: "dmfc1", 2: "cfc1",
              4: "mtc1", 5: "dmtc1", 6: "ctc1"}.get(rs)
        if rs == 8 and rt < 4:
            op = ("bc1f", "bc1t", "bc1fl", "bc1tl")[rt]
        elif rs in (16, 17, 20, 21):
            if fn >= 48 and rs < 20:
                op = "fcmp" + str(fn & 15)
            elif fn in FOPS and (rs < 20 or fn in (32, 33)):
                op = "f" + FOPS[fn]
    if op in ("blez", "bgtz", "blezl", "bgtzl") and rt:
        op = None
    if op == "lui" and rs:
        op = None
    target = None
    if op in BRANCH:
        target = (pc + 4 + imm * 4) & 0xffffffff
    if op in ("j", "jal"):
        target = ((pc + 4) & 0xf0000000) | ((word & 0x03ffffff) << 2)
    return Insn(pc, op or "unknown", rs, rt, rd, sa, imm, target)
