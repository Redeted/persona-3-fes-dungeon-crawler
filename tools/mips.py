"""Tiny two-pass MIPS (R5900 subset) assembler for pnach hooks.

Supported:
  nop, lui, ori, addiu, addu, subu, or, and, sll, srl, slt, sltu, move
  lw, sw, lh, lhu, sh, lb, lbu, sb, lwc1, swc1
  beq, bne, beqz, bnez, blez, bgtz, bltz, bgez, b, j, jal, jr, jalr
  mtc1, mfc1, add.s, sub.s, mul.s, div.s, mov.s, neg.s, abs.s, sqrt.s (EE: uses ft),
  c.lt.s, c.le.s, c.eq.s, bc1t, bc1f
  li (lui+ori, always 2 words), la (lui+addiu with %hi/%lo, always 2 words)
Directives: .org ADDR, .word V, .float F, label:, ; or # comments, name = value
Expressions: decimal/hex ints, labels, %hi(x), %lo(x), simple + / -.
"""
import re
import struct

REGS = {n: i for i, n in enumerate(
    "zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra".split())}
REGS["s8"] = 30
REGS.update({"$%d" % i: i for i in range(32)})


def reg(s):
    s = s.strip().lstrip("$") if s.strip().lstrip("$") in REGS else s.strip()
    if s in REGS:
        return REGS[s]
    raise ValueError("bad register %r" % s)


def freg(s):
    s = s.strip().lstrip("$")
    m = re.fullmatch(r"f(\d+)", s)
    if not m:
        raise ValueError("bad FPU register %r" % s)
    return int(m.group(1))


def f2u(f):
    return struct.unpack("<I", struct.pack("<f", f))[0]


class Asm:
    def __init__(self):
        self.syms = {}

    def ev(self, expr):
        expr = expr.strip()
        m = re.fullmatch(r"%(hi|lo)\((.+)\)", expr)
        if m:
            v = self.ev(m.group(2)) & 0xFFFFFFFF
            if m.group(1) == "lo":
                return v & 0xFFFF
            return ((v + 0x8000) >> 16) & 0xFFFF
        tokens = re.findall(r"[+-]|[^+-]+", expr.replace(" ", ""))
        total, sign = 0, 1
        for t in tokens:
            if t == "+":
                sign = 1
            elif t == "-":
                sign = -1
            else:
                if t in self.syms:
                    v = self.syms[t]
                else:
                    v = int(t, 0)
                total += sign * v
                sign = 1
        return total

    @staticmethod
    def split(line):
        line = re.split(r"[;#]", line, 1)[0].strip()
        if not line:
            return None, []
        parts = line.split(None, 1)
        op = parts[0].lower()
        args = [a.strip() for a in parts[1].split(",")] if len(parts) > 1 else []
        return op, args

    def size(self, op):
        return 8 if op in ("li", "la") else 4

    def assemble(self, src):
        lines = src.splitlines()
        # pass 1: labels and equates
        pc = 0
        for ln in lines:
            body = re.split(r"[;#]", ln, 1)[0].strip()
            m = re.fullmatch(r"(\w+)\s*=\s*(.+)", body)
            if m:
                self.syms[m.group(1)] = self.ev(m.group(2))
                continue
            while True:
                m = re.match(r"(\w+):\s*(.*)", body)
                if not m:
                    break
                self.syms[m.group(1)] = pc
                body = m.group(2)
            op, args = self.split(body)
            if op is None:
                continue
            if op == ".org":
                pc = self.ev(args[0])
            else:
                pc += self.size(op)
        # pass 2
        out = []
        pc = 0
        for ln in lines:
            body = re.split(r"[;#]", ln, 1)[0].strip()
            if re.fullmatch(r"(\w+)\s*=\s*(.+)", body):
                continue
            body = re.sub(r"^(\w+:\s*)+", "", body)
            op, args = self.split(body)
            if op is None:
                continue
            if op == ".org":
                pc = self.ev(args[0])
                continue
            for w in self.encode(op, args, pc):
                out.append((pc, w & 0xFFFFFFFF))
                pc += 4
        return out

    def mem(self, s):
        m = re.fullmatch(r"(.*)\((\$?\w+)\)", s.strip())
        off = self.ev(m.group(1)) if m.group(1).strip() else 0
        return off & 0xFFFF, reg(m.group(2))

    def br(self, target, pc):
        off = (self.ev(target) - (pc + 4)) >> 2
        assert -0x8000 <= off < 0x8000, "branch out of range"
        return off & 0xFFFF

    def encode(self, op, a, pc):
        R = lambda rs, rt, rd, sh, fn: (rs << 21) | (rt << 16) | (rd << 11) | (sh << 6) | fn
        I = lambda o, rs, rt, imm: (o << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF)
        F = lambda ft, fs, fd, fn: (0x11 << 26) | (0x10 << 21) | (ft << 16) | (fs << 11) | (fd << 6) | fn
        ITYPE = {"addiu": 9, "slti": 10, "sltiu": 11, "andi": 12, "ori": 13, "xori": 14}
        MEM = {"lb": 0x20, "lh": 0x21, "lw": 0x23, "lbu": 0x24, "lhu": 0x25, "sb": 0x28, "sh": 0x29, "sw": 0x2B,
               "lwc1": 0x31, "swc1": 0x39}
        RTYPE = {"addu": 0x21, "subu": 0x23, "and": 0x24, "or": 0x25, "xor": 0x26, "nor": 0x27, "slt": 0x2A, "sltu": 0x2B}
        FOPS = {"add.s": 0, "sub.s": 1, "mul.s": 2, "div.s": 3}
        if op == "nop":
            return [0]
        if op == ".word":
            return [self.ev(a[0])]
        if op == ".float":
            return [f2u(float(a[0]))]
        if op == "lui":
            return [I(0xF, 0, reg(a[0]), self.ev(a[1]))]
        if op in ITYPE:
            return [I(ITYPE[op], reg(a[1]), reg(a[0]), self.ev(a[2]))]
        if op in RTYPE:
            return [R(reg(a[1]), reg(a[2]), reg(a[0]), 0, RTYPE[op])]
        if op == "move":
            return [R(reg(a[1]), 0, reg(a[0]), 0, 0x25)]
        if op in ("sll", "srl", "sra"):
            return [R(0, reg(a[1]), reg(a[0]), self.ev(a[2]), {"sll": 0, "srl": 2, "sra": 3}[op])]
        if op in MEM:
            off, base = self.mem(a[1])
            rt = freg(a[0]) if op.endswith("c1") else reg(a[0])
            return [I(MEM[op], base, rt, off)]
        if op == "li":
            v = self.ev(a[1]) & 0xFFFFFFFF
            r = reg(a[0])
            return [I(0xF, 0, r, v >> 16), I(0xD, r, r, v & 0xFFFF)]
        if op == "la":
            r = reg(a[0])
            v = self.ev(a[1]) & 0xFFFFFFFF
            return [I(0xF, 0, r, ((v + 0x8000) >> 16) & 0xFFFF), I(9, r, r, v & 0xFFFF)]
        if op in ("beq", "bne"):
            return [I(4 if op == "beq" else 5, reg(a[0]), reg(a[1]), self.br(a[2], pc))]
        if op in ("beqz", "bnez"):
            return [I(4 if op == "beqz" else 5, reg(a[0]), 0, self.br(a[1], pc))]
        if op == "b":
            return [I(4, 0, 0, self.br(a[0], pc))]
        if op in ("blez", "bgtz"):
            return [I(6 if op == "blez" else 7, reg(a[0]), 0, self.br(a[1], pc))]
        if op in ("bltz", "bgez"):
            return [I(1, reg(a[0]), 0 if op == "bltz" else 1, self.br(a[1], pc))]
        if op in ("j", "jal"):
            return [((2 if op == "j" else 3) << 26) | ((self.ev(a[0]) >> 2) & 0x3FFFFFF)]
        if op == "jr":
            return [R(reg(a[0]), 0, 0, 0, 8)]
        if op == "jalr":
            return [R(reg(a[0]), 0, 31, 0, 9)]
        if op == "mtc1":
            return [(0x11 << 26) | (4 << 21) | (reg(a[0]) << 16) | (freg(a[1]) << 11)]
        if op == "mfc1":
            return [(0x11 << 26) | (0 << 21) | (reg(a[0]) << 16) | (freg(a[1]) << 11)]
        if op in FOPS:
            return [F(freg(a[2]), freg(a[1]), freg(a[0]), FOPS[op])]
        if op == "mov.s":
            return [F(0, freg(a[1]), freg(a[0]), 6)]
        if op == "neg.s":
            return [F(0, freg(a[1]), freg(a[0]), 7)]
        if op == "abs.s":
            return [F(0, freg(a[1]), freg(a[0]), 5)]
        if op == "sqrt.s":  # R5900: fd = sqrt(ft)
            return [F(freg(a[1]), 0, freg(a[0]), 4)]
        if op in ("c.eq.s", "c.lt.s", "c.le.s"):
            return [F(freg(a[1]), freg(a[0]), 0, {"c.eq.s": 0x32, "c.lt.s": 0x34, "c.le.s": 0x36}[op])]
        if op in ("bc1f", "bc1t"):
            return [(0x11 << 26) | (8 << 21) | ((1 if op == "bc1t" else 0) << 16) | self.br(a[0], pc)]
        raise ValueError("unknown op %s" % op)


def assemble(src):
    return Asm().assemble(src)


if __name__ == "__main__":
    import sys
    for pc, w in assemble(open(sys.argv[1]).read()):
        print("%08X %08X" % (pc, w))
