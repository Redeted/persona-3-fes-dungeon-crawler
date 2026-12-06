"""Read-only scan of the P3 field: object lists per category, camera, screenshot.

  python fieldscan.py SLOT [--wait 1.5] [--png OUT]

Field objects: *(*(0x007CD540)+8) = 22 list heads (category = id >> 10), next = +0xF8.
Object: +0 id, +4 pos xyz, +0x14 heading (deg), +0x50 state, +0x54 path, +0x58 speed,
+0x128 model. Nothing is written to the game.
"""
import argparse, math, struct, subprocess, sys, time
sys.path.insert(0, '.')
import emu, pine

FLD_MGR_PTR, CAMFRAME = 0x007CD540, 0x00C34430

ap = argparse.ArgumentParser(); ap.add_argument('slot', type=int)
ap.add_argument('--wait', type=float, default=1.5); ap.add_argument('--png')
a = ap.parse_args()
m = emu.connect(); m.resume()
with pine.Pine() as p: p.load_state(a.slot)
time.sleep(a.wait); m.pause()
if a.png:
    subprocess.run([sys.executable, '-I', 'capture.py', a.png, '--max-width', '640'], capture_output=True)

def ok(p): return 0x00100000 <= p < 0x02000000 and not p & 3
mgr = m.read32(FLD_MGR_PTR); tbl = m.read32(mgr + 8) if ok(mgr) else 0
print('frame %d  mgr %08X  table %08X' % (m.read32(0x007B2638), mgr, tbl))
L = m.read_floats(CAMFRAME + 0x50, 16)
at = L[8:11]
print('camera eye (%.0f %.0f %.0f)  at (%.2f %.2f %.2f)  yaw %.0f pitch %.0f' % (
    *L[12:15], *at, math.degrees(math.atan2(at[0], at[2])), math.degrees(math.asin(max(-1, min(1, -at[1]))))))
for k in range(22):
    o = m.read32(tbl + 4 * k) if ok(tbl) else 0
    n = 0
    while ok(o) and n < 64:
        b = m.read_bytes(o, 0x130)
        oid = struct.unpack_from('<I', b, 0)[0]
        x, y, z = struct.unpack_from('<3f', b, 4); hd = struct.unpack_from('<f', b, 0x14)[0]
        st, path = struct.unpack_from('<II', b, 0x50); spd = struct.unpack_from('<f', b, 0x58)[0]
        model = struct.unpack_from('<I', b, 0x128)[0]
        print('  cat %2d obj %08X id %05X pos (%7.1f %6.1f %7.1f) hd %6.1f st %d path %08X spd %.1f model %08X' % (
            k, o, oid, x, y, z, hd, st, path, spd, model))
        o = struct.unpack_from('<I', b, 0xF8)[0]; n += 1
