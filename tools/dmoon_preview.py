"""Live preview of the Death moon icon (fpcam/deathmoon.h) on a running final Nyx battle, no pnach reboot.

  python -I tools/dmoon_preview.py on     write dmoon/dmoon.bin (0x01F52000) and hook "2D Draw Pre End" through it
  python -I tools/dmoon_preview.py off    give the task its previous function back (pturn's pt_draw)
  optional 2nd argument: task name ("etc Draw" = drawn after that task instead)

The module sits in the free tail of the gridb band (the pnach never writes there). Rebuild first:
build_module.py --module dmoon. Not part of the release (fpcam.c draws the icon itself)."""
import json, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TASKS, ORIG, ST, PRE_END = 0x007CE07C, 0x01F54108, 0x01F54100, 0x00198B10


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
    tname = (sys.argv[2] if len(sys.argv) > 2 else "2D Draw Pre End").encode()
    info = json.load(open(os.path.join(ROOT, "dmoon", "dmoon.json")))
    head = info["symbols"]["dm_head"]
    m = connect()
    n = task(m, tname)
    if not n:
        sys.exit("task %r not found" % tname)
    cur = m.read32(n + 0x34)
    was = m.pause_sync()
    try:
        if cmd == "on":
            if cur != head:
                m.write32(ORIG, cur)
            m.write_bytes(info["base"], struct.pack("<%dI" % len(info["words"]), *info["words"]))
            m.write32(ST, 0)
            m.write32(ST + 4, 0)
            m.write32(n + 0x34, head)
            print("hooked: task 0x%08X fn 0x%08X -> dm_head 0x%08X (orig 0x%08X)" % (n, cur, head, m.read32(ORIG)))
        else:
            if cur == head:
                o = m.read32(ORIG)
                m.write32(n + 0x34, o if o else PRE_END)
            print("task fn now 0x%08X" % m.read32(n + 0x34))
    finally:
        if not was:
            m.resume()


if __name__ == "__main__":
    main()
