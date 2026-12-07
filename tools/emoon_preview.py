"""Live preview of the Abyss eclipse moon (fpcam/eclipse.h) on a running Abyss floor, no pnach reboot.

  python -I tools/emoon_preview.py on        write emoon/emoon.bin (0x01F52000), hook "etc Draw" through it
  python -I tools/emoon_preview.py off       give the task its previous function back (fpcam's fp_hud)
  python -I tools/emoon_preview.py fix P     hold phase P (0 = ECLIPSE, 8 = FULL); "cycle" = all 16, 1.5 s each
  python -I tools/emoon_preview.py mode M    bit 0: draw over the real plate, bit 1: partial phases "n/8 ECLIPSE"

A copy of the moon plate is drawn below the real one. Turn it off before a battle or leaving the floor. The module
sits in the free tail of the gridb band (the pnach never writes there). Rebuild first: build_module.py --module emoon.
Not part of the release (fpcam.c draws the eclipse itself)."""
import json, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TASKS, ORIG, FIX, ETC = 0x007CE07C, 0x01F54108, 0x01F54110, 0x00198F90


def task(m, name):
    n = m.read32(TASKS)
    for _ in range(512):
        if not (0x00100000 <= n < 0x02000000):
            return 0
        if m.read_bytes(n, 16).split(b"\0")[0] == name:
            return n
        n = m.read32(n + 0x40)
    return 0


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "on"
    m = connect()
    if cmd == "mode":                  # bit 0 replace the real plate, bit 1 partial phases read "n/8 ECLIPSE"
        m.write32(FIX + 4, int(sys.argv[2]))
        print("mode %d" % m.read32(FIX + 4))
        return
    if cmd in ("fix", "cycle"):
        m.write32(FIX, 0x100 | (int(sys.argv[2]) & 15) if cmd == "fix" else 0)
        print("phase word 0x%X" % m.read32(FIX))
        return
    info = json.load(open(os.path.join(ROOT, "emoon", "emoon.json")))
    head = info["symbols"]["em_head"]
    n = task(m, b"etc Draw")
    if not n:
        sys.exit("task 'etc Draw' not found")
    cur = m.read32(n + 0x34)
    was = m.pause_sync()
    try:
        if cmd == "on":
            if cur != head:
                m.write32(ORIG, cur)
            m.write_bytes(info["base"], struct.pack("<%dI" % len(info["words"]), *info["words"]))
            m.write32(FIX, 0)
            m.write32(n + 0x34, head)
            print("hooked: task 0x%08X fn 0x%08X -> em_head 0x%08X (orig 0x%08X)" % (n, cur, head, m.read32(ORIG)))
        else:
            if cur == head:
                o = m.read32(ORIG)
                m.write32(n + 0x34, o if o else ETC)
            print("task fn now 0x%08X" % m.read32(n + 0x34))
    finally:
        if not was:
            m.resume()


if __name__ == "__main__":
    main()
