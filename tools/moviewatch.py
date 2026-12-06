"""Anime movie (CRI Sofdec, task "H_SfdPlay", proc 0x0010A860) watcher: read-only, DebugServer polling.

Task data (record +0x3C):
  +0x1E4 state (jump table 0x007B5250): 0 idle, 2 start, 3/4/5 playing, 6 stop requested (Start, see below),
         7-11 shutdown; the cleanup paths write 0 to +0x1E4 and +0x1EE
  +0x1EA movie index (table 0x005D4B74, 40 B per entry, name at +0: 12 = sfd/P3CT010.sfd), +0x1E6 entry +0x22 (set
         once playback starts), +0x4 Sofdec handle, +0x1E0 / +0x200 work buffers (RW malloc 0x40040 / calloc 0x118000;
         either one 0 -> silent abort to idle: flag 0x141A makes an out-of-memory malloc return 0)
Skip: while playing, pad word u16 0x007E094E & 0x0800 (Start; mask 0x09FF for movies 1 and 0x23) -> state 6.
Logs every change (state, handle, buffers, pad bits, newlib break 0x0077F494, frame buffers 0x009ACB18) with a time
stamp to build/movie_watch.log. usage: moviewatch.py [seconds]   (default 3600)"""
import os, sys, struct, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect

TASK_ROOT = 0x007CE07C
LOG = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build", "movie_watch.log")
NAMES = 0x005D4B74


def find_task(m, name=b"H_SfdPlay"):
    n, k = m.read32(TASK_ROOT), 0
    while 0x00100000 <= n < 0x02000000 and k < 512:
        if m.read_bytes(n, 16).split(bytes(1))[0] == name:
            return n
        n = m.read32(n + 0x40); k += 1
    return None


def movie_name(m, idx):
    p = m.read32(NAMES + 40 * idx) if 0 <= idx < 44 else 0
    return m.read_bytes(p, 24).split(bytes(1))[0].decode("latin1") if 0x00100000 <= p < 0x02000000 else "?"


def snap(m, d):
    b = m.read_bytes(d + 0x1E0, 0x24)
    w = struct.unpack("<I4hHHI", b[:0x14])          # +0x1E0 buf1, +0x1E4 state, +0x1E6, +0x1E8, +0x1EA idx, +0x1EC, +0x1EE, +0x1F0
    return {"state": w[1], "e6": w[2], "idx": w[4], "ee": w[6], "buf1": w[0],
            "buf2": struct.unpack_from("<I", b, 0x20)[0], "handle": m.read32(d + 4),
            "pad": m.read32(0x007E094C) >> 16, "brk": m.read32(0x0077F494),
            "fb": tuple(m.read32(0x009ACB18 + 4 * i) for i in range(4))}


def main():
    secs = float(sys.argv[1]) if len(sys.argv) > 1 else 3600.0
    m = connect()
    t0 = time.time(); prev = None; task = None; log = open(LOG, "a", buffering=1)
    def out(s):
        line = "%8.2f %s" % (time.time() - t0, s); print(line); log.write(line + "\n")
    out("---- moviewatch start %s" % time.strftime("%Y-%m-%d %H:%M:%S"))
    while time.time() - t0 < secs:
        try:
            if task is None or m.read_bytes(task, 9) != b"H_SfdPlay":
                task = find_task(m)
                if task is None:
                    time.sleep(0.5); continue
            d = m.read32(task + 0x3C)
            s = snap(m, d)
            key = {k: v for k, v in s.items() if k not in ("pad", "brk")}
            if s["state"]:
                key["start"] = bool(s["pad"] & 0x0800)     # Start held while playing = the game's skip
            if key != prev:
                day = m.read32(0x0083679C) & 0xFFFF
                out("day %d state %d idx %d (%s) e6 %d ee %d handle %08X bufs %08X/%08X pad %04X brk %08X fb %s"
                    % (day, s["state"], s["idx"], movie_name(m, s["idx"]), s["e6"], s["ee"], s["handle"], s["buf1"],
                       s["buf2"], s["pad"], s["brk"], " ".join("%08X" % x for x in s["fb"])))
                prev = key
            time.sleep(0.005 if s["state"] or s["ee"] else 0.1)
        except Exception as e:                          # state loads / socket hiccups: keep watching
            out("error %r" % (e,)); time.sleep(1.0); task = None
    out("---- moviewatch end")


if __name__ == "__main__":
    main()
