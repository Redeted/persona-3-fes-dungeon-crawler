"""Check pnach patch sets for conflicts with each other and with live game RAM.

  python pnach_compat.py A.pnach [B.pnach ...]           static overlap report
  python pnach_compat.py A.pnach --live                   + check target RAM now
  python pnach_compat.py A.pnach --live --watch 10        sample RAM for N seconds

Static: lists every address range each file writes and any overlap between files.
Live:   for each patched range, reports whether RAM currently holds the patch
        bytes (patch active), zeros (free-looking), or other data (the game is
        using that memory right now -> a code cave there would corrupt it,
        or the game would overwrite the cave).
"""
import argparse
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

LINE = re.compile(r"^\s*patch\s*=\s*(\d+)\s*,\s*(EE|IOP)\s*,\s*([0-9A-Fa-f]{8})\s*,\s*(\w+)\s*,\s*([0-9A-Fa-f]+)", re.I)
SIZE = {"0": 1, "1": 2, "2": 4}


def parse(path):
    """Return list of (addr, size, value, place, raw). Handles 'extended' 0/1/2 codes
    and 'word'/'short'/'byte' types."""
    out = []
    for n, line in enumerate(open(path, encoding="utf-8", errors="replace"), 1):
        m = LINE.match(line)
        if not m:
            continue
        place, cpu, addr, typ, val = m.groups()
        a = int(addr, 16)
        v = int(val, 16)
        typ = typ.lower()
        if typ == "extended":
            code = addr[0]
            if code not in SIZE:
                print("  %s:%d unsupported extended code type %s (conditional/multi-write) - skipped" % (path, n, code))
                continue
            size = SIZE[code]
            a &= 0x01FFFFFF
        else:
            size = {"byte": 1, "short": 2, "word": 4, "double": 8}.get(typ, 4)
        out.append((a, size, v, place, line.strip()))
    return out


def ranges(patches):
    spans = sorted((a, a + s) for a, s, *_ in patches)
    merged = []
    for lo, hi in spans:
        if merged and lo <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], hi)
        else:
            merged.append([lo, hi])
    return merged


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("pnach", nargs="+")
    ap.add_argument("--live", action="store_true")
    ap.add_argument("--watch", type=float, default=0)
    a = ap.parse_args()

    sets = {p: parse(p) for p in a.pnach}
    for p, pt in sets.items():
        print("== %s: %d writes" % (os.path.basename(p), len(pt)))
        for lo, hi in ranges(pt):
            print("   0x%08X-0x%08X  (%d bytes)" % (lo, hi - 1, hi - lo))

    names = list(sets)
    for i in range(len(names)):
        for j in range(i + 1, len(names)):
            ri, rj = ranges(sets[names[i]]), ranges(sets[names[j]])
            hits = [(max(a0, b0), min(a1, b1)) for a0, a1 in ri for b0, b1 in rj if a0 < b1 and b0 < a1]
            tag = "CONFLICT" if hits else "ok"
            print("-- %s vs %s: %s" % (os.path.basename(names[i]), os.path.basename(names[j]), tag))
            for lo, hi in hits:
                print("   overlap 0x%08X-0x%08X" % (lo, hi - 1))

    if not a.live:
        return
    from emu import connect
    m = connect()
    end = time.time() + a.watch
    rounds = 0
    stats = {}
    while True:
        rounds += 1
        for p, pt in sets.items():
            for lo, hi in ranges(pt):
                cur = m.read_bytes(lo, hi - lo)
                want = bytearray(cur)
                for ad, sz, v, *_ in pt:
                    if lo <= ad < hi:
                        want[ad - lo:ad - lo + sz] = v.to_bytes(sz, "little")
                key = (p, lo, hi)
                s = stats.setdefault(key, {"active": 0, "zero": 0, "foreign": 0, "first": cur, "changed": 0})
                if cur != s["first"]:
                    s["changed"] = 1
                if cur == bytes(want):
                    s["active"] += 1
                elif not any(cur):
                    s["zero"] += 1
                else:
                    s["foreign"] += 1
        if time.time() >= end:
            break
        time.sleep(0.25)
    print("\nlive RAM check (%d samples):" % rounds)
    for (p, lo, hi), s in stats.items():
        if s["active"] == rounds:
            verdict = "patch present"
        elif s["changed"]:
            verdict = "LIVE DATA (changes while sampling) - game uses this RAM; cave here is unsafe"
        elif s["foreign"]:
            verdict = "static non-patch bytes (original code/data, or heap at rest)"
        else:
            verdict = "zeroed (looks free)"
        print("  %-22s 0x%08X-0x%08X  active=%d zero=%d other=%d  -> %s" % (
            os.path.basename(p)[:22], lo, hi - 1, s["active"], s["zero"], s["foreign"], verdict))


if __name__ == "__main__":
    main()
