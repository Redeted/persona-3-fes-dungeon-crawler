"""Inject pad buttons from Python (PCSX2 pad 1 is bound to a controller only).

Hooks the game's `jal scePadRead` (0x001033F0, the same site fpcam uses) with a stub at 0x01FE0000 that ANDs a
button mask into the raw frame (active-low, buf[2..3]) and can override the left stick. Do NOT use while fpcam is
installed (same hook site); `install` refuses if the site is not vanilla.

usage: padinj.py install | uninstall | hold BUTTONS... [--frames N] | release | status
  BUTTONS: up down left right cross circle square triangle start select l1 r1 l2 r2 l3 r3 stick-up stick-down
  hold with --frames N releases after N game frames (frame counter 0x007B2638), else stays held.
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect  # noqa: E402
from mips import assemble  # noqa: E402

SITE, ORIG = 0x001033F0, 0x0C144678
STUB = 0x01FE0000
DATA = 0x01FE0100          # +0 enable, +4 and-mask (u16 over buf[2..3]), +8 ly override (-1 none)
FRAME = 0x007B2638
BITS = {"select": 0, "l3": 1, "r3": 2, "start": 3, "up": 4, "right": 5, "down": 6, "left": 7,
        "l2": 8, "r2": 9, "l1": 10, "r1": 11, "triangle": 12, "circle": 13, "cross": 14, "square": 15}

SRC = """
.org 0x01FE0000
    addiu sp, sp, -32
    sw ra, 16(sp)
    sw a2, 20(sp)
    jal 0x005119E0
    nop
    lw a2, 20(sp)
    lui t0, 0x01FE
    lw t1, 0x100(t0)
    beq t1, zero, done
    nop
    lw t2, 0x104(t0)
    lhu t3, 2(a2)
    and t3, t3, t2
    sh t3, 2(a2)
    lw t4, 0x108(t0)
    bltz t4, done
    nop
    sb t4, 7(a2)
done:
    lw ra, 16(sp)
    jr ra
    addiu sp, sp, 32
"""


def install(m):
    cur = m.read32(SITE)
    jal = (3 << 26) | (STUB >> 2)
    if cur == jal:
        return
    if cur != ORIG:
        sys.exit("pad site is %08X (fpcam installed?), refusing" % cur)
    m.write_bytes(DATA, (0).to_bytes(4, "little") + (0xFFFF).to_bytes(4, "little") + (0xFFFFFFFF).to_bytes(4, "little"))
    for pc, w in assemble(SRC):
        m.write32(pc, w)
    was = m.pause_sync()                    # game-code word: only while the VM is really paused
    m.write32(SITE, jal)
    if not was: m.resume()


def set_hold(m, names):
    mask, ly = 0xFFFF, -1
    for n in names:
        if n == "stick-up":
            ly = 0
        elif n == "stick-down":
            ly = 255
        else:
            mask &= ~(1 << BITS[n])
    m.write32(DATA + 4, mask)
    m.write32(DATA + 8, ly & 0xFFFFFFFF)
    m.write32(DATA, 1)


def release(m):
    m.write32(DATA, 0)


def main():
    a = sys.argv[1:]
    m = connect()
    cmd = a[0] if a else "status"
    if cmd == "install":
        install(m)
    elif cmd == "uninstall":
        release(m)
        if m.read32(SITE) == (3 << 26) | (STUB >> 2):
            was = m.pause_sync(); m.write32(SITE, ORIG)
            if not was: m.resume()
    elif cmd == "release":
        release(m)
    elif cmd == "hold":
        install(m)
        frames = None
        if "--frames" in a:
            i = a.index("--frames")
            frames = int(a[i + 1])
            a = a[:i] + a[i + 2:]
        set_hold(m, a[1:])
        if frames:
            f0 = m.read32(FRAME)
            t0 = time.time()
            while (m.read32(FRAME) - f0) & 0xFFFFFFFF < frames and time.time() - t0 < 60:
                time.sleep(0.005)
            release(m)
    print("site %08X enable %d mask %04X ly %d frame %d" % (m.read32(SITE), m.read32(DATA), m.read32(DATA + 4),
                                                            m.read32(DATA + 8) - (1 << 32) * (m.read32(DATA + 8) >> 31),
                                                            m.read32(FRAME)))


if __name__ == "__main__":
    main()
