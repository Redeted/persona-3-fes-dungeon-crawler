"""Find unreferenced (dead) functions in a PS2 ELF to use as code caves.

A function start = 'addiu sp, sp, -N'. References counted:
  * jal / j targets
  * 32-bit words anywhere in the image equal to the address (pointer tables)
  * lui/addiu or lui/ori pairs (within 12 instrs) that build the address
A function is "dead" if nothing references it. Prints strings it touches so you
can confirm it belongs to debug tooling.

usage: python deadcode.py SLUS_216.21 [--min 0x200] [--text-end 0x600000]
"""
import argparse
import re
import struct


def load(path):
    d = open(path, "rb").read()
    phoff = struct.unpack_from("<I", d, 0x1C)[0]
    _, off, va, _, fs, ms, _, _ = struct.unpack_from("<8I", d, phoff)
    return d[off:off + fs], va


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("elf")
    ap.add_argument("--min", type=lambda x: int(x, 0), default=0x200)
    ap.add_argument("--text-end", type=lambda x: int(x, 0), default=None)
    ap.add_argument("--top", type=int, default=40)
    a = ap.parse_args()
    img, base = load(a.elf)
    n = len(img) // 4
    W = struct.unpack("<%dI" % n, img[:n * 4])
    text_end = a.text_end or base + len(img)

    starts = []
    for i, w in enumerate(W):
        va = base + i * 4
        if va >= text_end:
            break
        if (w >> 16) == 0x27BD and (w & 0x8000):
            # skip if previous instr is not a return/nop boundary (prologue usually after jr ra; nop)
            starts.append(va)
    # merge: functions boundaries = consecutive starts
    starts = sorted(set(starts))
    refs = {}

    def add(t):
        refs[t] = refs.get(t, 0) + 1

    lui = {}
    for i, w in enumerate(W):
        op = w >> 26
        va = base + i * 4
        if op in (2, 3):  # j / jal
            add(((va + 4) & 0xF0000000) | ((w & 0x3FFFFFF) << 2))
        if op == 0x0F:  # lui rt, imm
            lui[(w >> 16) & 31] = (w & 0xFFFF, i)
        elif op in (0x09, 0x0D):  # addiu / ori rt, rs, imm
            rs = (w >> 21) & 31
            if rs in lui and i - lui[rs][1] <= 12:
                hi = lui[rs][0] << 16
                lo = w & 0xFFFF
                add((hi + (lo - 0x10000 if (op == 9 and lo & 0x8000) else lo)) & 0xFFFFFFFF)
        add(w)  # raw pointer words

    # function extents and string refs
    strs = {}
    for m in re.finditer(rb"[\x20-\x7e]{5,}\x00", img):
        strs[base + m.start()] = m.group()[:-1].decode()

    dead = []
    for k, s in enumerate(starts):
        e = starts[k + 1] if k + 1 < len(starts) else text_end
        size = e - s
        if refs.get(s, 0) == 0 and size >= a.min:
            # strings referenced via lui/addiu inside body
            touched = []
            lu = {}
            for i in range((s - base) // 4, (e - base) // 4):
                w = W[i]
                op = w >> 26
                if op == 0x0F:
                    lu[(w >> 16) & 31] = w & 0xFFFF
                elif op == 0x09 and ((w >> 21) & 31) in lu:
                    lo = w & 0xFFFF
                    t = ((lu[(w >> 21) & 31] << 16) + (lo - 0x10000 if lo & 0x8000 else lo)) & 0xFFFFFFFF
                    if t in strs:
                        touched.append(strs[t])
            dead.append((size, s, e, touched))
    dead.sort(reverse=True)
    print("%d function starts, %d unreferenced >= 0x%X bytes" % (len(starts), len(dead), a.min))
    for size, s, e, touched in dead[:a.top]:
        print("0x%08X-0x%08X  %6d bytes  strings: %s" % (s, e, size, " | ".join(touched[:4])[:150]))


if __name__ == "__main__":
    main()
