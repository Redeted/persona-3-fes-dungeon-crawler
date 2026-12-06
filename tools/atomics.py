"""List RenderWare RpClumps / RpAtomics in live RAM (P3 FES), and hide/show atomics.

RpAtomic (RW 3.x, 32-bit):
  +00 u8 type(=1) u8 subType u8 flags(0x04 = rpATOMICRENDER, 0x01 = collision) u8 privFlags
  +04 RwFrame* parent   +08 lFrame link   +10 sync cb   +14 repEntry
  +18 RpGeometry*       +1C bounding sphere (local: x y z r)
  +2C world bounding sphere (x y z r)   +3C RpClump*   +40 inClumpLink (next, prev)
RpClump: +00 type(=2) .. +04 parent frame  +08 atomicList head (link)

  python atomics.py list [--min-r 0]            all clumps and their atomics
  python atomics.py hide ADDR [ADDR...]         clear render flag
  python atomics.py show ADDR [ADDR...]         set render flag
  python atomics.py hide-clump CLUMP / show-clump CLUMP
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect, EE_RAM_SIZE  # noqa: E402

RENDER = 0x04


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def ptr(v):
    return 0x100000 <= v < EE_RAM_SIZE


def find(ram):
    """Clumps -> atomics found by a scan of the RAM copy (numpy pre-filter, 2026-11-14: the pure-Python scan
    took ~0.45 s per floor build; candidates are re-checked by the original tests below)."""
    try:
        import numpy as np
    except ImportError:
        return find_slow(ram)
    n = (len(ram) - 0x50) // 4 * 4
    w = np.frombuffer(ram, "<u4", count=len(ram) // 4)
    b8 = np.frombuffer(ram, np.uint8)
    i = np.arange(0x100000 // 4, (len(ram) - 0x50 + 3) // 4)
    i = i[(w[i] & 0xFFFF) == 1]                      # type 1, subType 0
    fr, geo, clump = w[i + 1], w[i + 6], w[i + 15]
    p = lambda v: (v >= 0x100000) & (v < EE_RAM_SIZE) & (v < len(ram))
    k = p(fr) & p(geo) & p(clump)
    i, fr, clump = i[k], fr[k], clump[k]
    k = (b8[clump] == 2) & (b8[fr] == 0)
    cand = (i[k] * 4).tolist()
    atoms = []
    for a in cand:
        fr, geo, clump = u32(ram, a + 4), u32(ram, a + 0x18), u32(ram, a + 0x3C)
        ws = struct.unpack_from("<4f", ram, a + 0x2C)
        ls = struct.unpack_from("<4f", ram, a + 0x1C)
        if not all(abs(x) < 1e6 for x in ws) or ws[3] < 0:
            continue
        atoms.append({"addr": a, "flags": ram[a + 2], "frame": fr, "geo": geo, "clump": clump,
                      "world": ws, "local": ls})
    clumps = {}
    for at in atoms:
        clumps.setdefault(at["clump"], []).append(at)
    return clumps


def find_slow(ram):
    atoms = []
    for a in range(0x100000, len(ram) - 0x50, 4):
        if ram[a] != 1 or ram[a + 1] != 0:
            continue
        fr, geo, clump = u32(ram, a + 4), u32(ram, a + 0x18), u32(ram, a + 0x3C)
        if not (ptr(fr) and ptr(geo) and ptr(clump)) or ram[clump] != 2:
            continue
        # frame must be a frame (type 0)
        if ram[fr] != 0:
            continue
        ws = struct.unpack_from("<4f", ram, a + 0x2C)
        ls = struct.unpack_from("<4f", ram, a + 0x1C)
        if not all(abs(x) < 1e6 for x in ws) or ws[3] < 0:
            continue
        atoms.append({"addr": a, "flags": ram[a + 2], "frame": fr, "geo": geo, "clump": clump,
                      "world": ws, "local": ls})
    clumps = {}
    for at in atoms:
        clumps.setdefault(at["clump"], []).append(at)
    return clumps


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("action", choices=["list", "hide", "show", "hide-clump", "show-clump"])
    ap.add_argument("addrs", nargs="*")
    ap.add_argument("--min-r", type=float, default=0)
    a = ap.parse_args()
    m = connect()
    if a.action == "list":
        clumps = find(m.dump_ram())
        for c, ats in sorted(clumps.items(), key=lambda kv: -len(kv[1])):
            rmax = max(x["world"][3] for x in ats)
            print("RpClump 0x%08X  %d atomics  max radius %.0f" % (c, len(ats), rmax))
            for at in sorted(ats, key=lambda x: -x["world"][3]):
                if at["world"][3] < a.min_r:
                    continue
                w = at["world"]
                print("   atomic 0x%08X %s geo 0x%08X  world sphere (%8.1f %8.1f %8.1f) r %7.1f" % (
                    at["addr"], "R" if at["flags"] & RENDER else "-", at["geo"], *w))
        return
    targets = [int(x, 0) for x in a.addrs]
    if a.action.endswith("clump"):
        clumps = find(m.dump_ram())
        targets = [x["addr"] for c in targets for x in clumps.get(c, [])]
    for t in targets:
        f = m.read_bytes(t + 2, 1)[0]
        f = (f & ~RENDER) if a.action.startswith("hide") else (f | RENDER)
        m.write_bytes(t + 2, bytes([f]))
    print("%s %d atomics" % (a.action, len(targets)))


if __name__ == "__main__":
    main()
