"""Find where the game keeps the controller state (guided, ~30 s).

Run it, then follow the timeline with the controller (the game must be in free roam):
   0- 5 s  hands off
   5-10 s  hold D-pad UP
  10-15 s  hands off
  15-20 s  hold D-pad LEFT
  20-25 s  hands off
  25-30 s  hold the LEFT STICK fully UP
It snapshots the game's static data (0x00100000-0x00A00000) once per phase and reports the
bytes/bits that follow the presses exactly. Result also saved to ../build/padfind.txt.
"""
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
from emu import connect

LO, HI = 0x00100000, 0x00A00000
PHASES = ["idle", "up", "idle", "left", "idle", "stick_up"]
m = connect()
t0 = time.time()
snaps = []
print("timeline: 0-5 off | 5-10 D-pad UP | 10-15 off | 15-20 D-pad LEFT | 20-25 off | 25-30 stick UP", flush=True)
for i, ph in enumerate(PHASES):
    mid = 5 * i + 2.5 - 0.8                      # snapshot centred in the phase
    while time.time() - t0 < mid:
        time.sleep(0.02)
    buf = bytearray()
    for a in range(LO, HI, 0x10000):
        buf += m.read_bytes(a, 0x10000)
    snaps.append(np.frombuffer(bytes(buf), dtype=np.uint8))
    print("%5.1fs snapshot %s" % (time.time() - t0, ph), flush=True)
idle = [snaps[0], snaps[2], snaps[4]]
same_idle = (idle[0] == idle[1]) & (idle[1] == idle[2])
out = []
for name, k in (("D-pad UP", 1), ("D-pad LEFT", 3), ("stick UP", 5)):
    s = snaps[k]
    cand = np.nonzero(same_idle & (s != idle[0]))[0]
    out.append("== %s: %d changed bytes (idle-stable)" % (name, len(cand)))
    for c in cand[:60]:
        out.append("  %08X  idle %02X  pressed %02X  xor %02X" % (LO + c, idle[0][c], s[c], idle[0][c] ^ s[c]))
# bytes that react to more than one input are likely the pad words
both = np.nonzero(same_idle & (snaps[1] != idle[0]) & (snaps[3] != idle[0]))[0]
out.append("== reacts to both UP and LEFT: %d" % len(both))
for c in both[:60]:
    out.append("  %08X  idle %02X  up %02X  left %02X  stick %02X" % (LO + c, idle[0][c], snaps[1][c], snaps[3][c], snaps[5][c]))
txt = "\n".join(out)
print(txt)
open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build", "padfind.txt"), "w").write(txt + "\n")
