"""EE grid builder check (release step 5, fpcam/gridb.c).

  python -I gridcheck.py [--force] [--wait 30]

Prints the EE builder's state (GB block at 0x01F30000). --force asks the EE for a rebuild of the current floor
(cfg gb_on = 2) and waits for it to finish. Then pauses the VM, runs the Python builder (walkmap.build +
fpcam.grid_upload, dry run: nothing written) on the same RAM, and diffs the grid flags, header, heights and chest
points against what the EE wrote. Resumes the VM if it paused it.
"""
import os, struct, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import emu, fpcam, walkmap

GB = 0x01F30000
F = (["magic", "layout", "phase", "sig", "cur", "cur2", "err", "ticks", "rebuild", "nchunk"] + ["chunk%d" % k for k in range(128)]
     + ["at", "nat", "at2"] + ["objc%d" % k for k in range(256)] + ["nobjc"] + ["tch%d" % k for k in range(80)] + ["ntile"]
     + ["och%d" % k for k in range(15)] + ["nov", "dir", "wall", "ring", "vals", "comp", "gw", "rh", "rt", "nx", "nz", "tnx", "tnz",
        "lo0", "lo1", "lo2", "hi0", "hi1", "hi2", "P0", "P1", "P2", "fl", "g0", "hmin", "hmax", "pclump", "ntri", "nfin", "anyh",
        "pi0", "pj0", "stable", "last_cur", "field_n", "rebuild_floor", "retries", "retry_wait", "s0", "s1", "s2", "s3",
        "builds", "fails", "last_ticks", "last_cycles", "cyc", "last_err", "nwalk", "nexit", "nguide", "nobj", "ninter",
        "nterm", "ntrig", "ndiag", "lost", "ncp"] + ["cqs%d" % k for k in range(16)] + ["cqn%d" % k for k in range(16)]
     + ["cq_next"] + ["cqid%d" % k for k in range(128)] + ["pcyc%d" % k for k in range(16)] + ["keep"]
     + ["elog_n"] + ["elog%d_%s" % (k, w) for k in range(8) for w in ("err", "sig", "where")] + ["nraise"])
FLOATS = {"lo0", "lo1", "lo2", "hi0", "hi1", "hi2", "P0", "P1", "P2", "fl", "g0", "hmin", "hmax"}
SHOW = ["phase", "sig", "builds", "fails", "last_err", "last_ticks", "last_cycles", "err", "nat", "ntri", "ntile", "nov",
        "nx", "nz", "fl", "g0", "hmin", "hmax", "nfin", "nwalk", "nexit", "nguide", "nobj", "ninter", "nterm", "ntrig",
        "ndiag", "ncp", "nraise", "lost", "retries", "rebuild_floor", "stable", "field_n"]


def gb_state(m):
    raw = m.read_bytes(GB, 4 * len(F))
    d = {}
    for k, n in enumerate(F):
        d[n] = struct.unpack_from("<f" if n in FLOATS else "<I", raw, 4 * k)[0]
    return d


def show(d):
    print("  ".join("%s=%s" % (k, ("%.1f" % d[k]) if k in FLOATS else ("%08X" % d[k] if k in ("sig", "last_err") else d[k]))
                    for k in SHOW))
    n = d.get("elog_n", 0)
    if 0 < n < 1000000:                     # failure log (gridb.c gb_abort): newest first
        for k in range(min(n, 8)):
            i = (n - 1 - k) & 7
            w = d["elog%d_where" % i]
            print("  fail #%d: err %08X sig %08X day %d field %d/%d" % (n - k, d["elog%d_err" % i], d["elog%d_sig" % i],
                  (w >> 16) & 0xFFFF, (w >> 8) & 0xFF, w & 0xFF))


class DryM:
    """passes reads through, records writes (fpcam.grid_upload dry run)"""
    def __init__(self, m):
        self.m, self.w = m, {}

    def __getattr__(self, n):
        return getattr(self.m, n)

    def write32(self, a, v):
        self.write_bytes(a, struct.pack("<I", v & 0xFFFFFFFF))

    def write_bytes(self, a, b):
        for k, x in enumerate(b):
            self.w[a + k] = x

    def get(self, a, n):
        return bytes(self.w.get(a + k, 0) for k in range(n))


def ee_raster(m, d):
    """EE tiles (GB_HELD) -> dense arrays h, n (layer count), y0 (layer 0), f0 (layer-0 flags), wall"""
    import numpy as np
    nx, nz, tnx, tnz = d["nx"], d["nz"], d["tnx"], d["tnz"]
    D = np.frombuffer(m.read_bytes(d["dir"], tnx * tnz * 2), "<u2").reshape(tnz, tnx)
    chunks = {}
    TS, TCH = 3328, 16                  # GTile {y, h f32[256]; ov u16[256]; ovh, f, n u8[256]}; tiles per chunk (gridb.c GB_TCH)
    h = np.full((tnz * 16, tnx * 16), np.nan, np.float32); n = np.zeros(h.shape, np.uint8)
    y0 = np.full(h.shape, np.nan, np.float32); f0 = np.zeros(h.shape, np.uint8)
    for tj, ti in zip(*np.nonzero(D)):
        t = int(D[tj, ti]) - 1
        c = t // TCH
        if c not in chunks:
            chunks[c] = m.read_bytes(d["tch%d" % c], TCH * TS)
        b = chunks[c][(t % TCH) * TS:(t % TCH) * TS + TS]
        yy = np.frombuffer(b[0:1024], "<f4").reshape(16, 16); hh = np.frombuffer(b[1024:2048], "<f4").reshape(16, 16)
        ff = np.frombuffer(b[2816:3072], np.uint8).reshape(16, 16); nn = np.frombuffer(b[3072:3328], np.uint8).reshape(16, 16)
        sl = (slice(tj * 16, tj * 16 + 16), slice(ti * 16, ti * 16 + 16))
        h[sl] = np.where(hh > -1e29, hh, np.nan); n[sl] = nn; y0[sl] = np.where(nn > 0, yy, np.nan); f0[sl] = ff
    wb = np.frombuffer(m.read_bytes(d["wall"], (nx * nz + 7) // 8), np.uint8)
    wall = np.unpackbits(wb, bitorder="little")[:nx * nz].reshape(nz, nx).astype(bool)
    return h[:nz, :nx], n[:nz, :nx], y0[:nz, :nx], f0[:nz, :nx], wall


def raster_diff(m, d, wm):
    import numpy as np
    h, n, y0, f0, wall = ee_raster(m, d)
    H = wm["H"]
    if h.shape != wm["h"].shape:
        print("raster shape EE %s python %s" % (h.shape, wm["h"].shape)); return
    pn = np.isfinite(H).sum(0)
    print("layer counts differ at %d px; layer 0 differs (>0.5) at %d px" % ((pn != n).sum(),
          (np.abs(np.nan_to_num(H[0], nan=-9e9) - np.nan_to_num(y0, nan=-9e9)) > 0.5).sum()))
    ph = wm["h"]
    fe, fp = np.isfinite(h), np.isfinite(ph)
    print("floor px EE %d python %d, only EE %d, only python %d, both but |dh|>0.5 %d" % (fe.sum(), fp.sum(),
          (fe & ~fp).sum(), (fp & ~fe).sum(), (fe & fp & (np.abs(np.nan_to_num(h) - np.nan_to_num(ph)) > 0.5)).sum()))
    bad = np.argwhere((fe != fp) | (fe & fp & (np.abs(np.nan_to_num(h) - np.nan_to_num(ph)) > 0.5)))
    for j, i in bad[:12]:
        print("  px (%d,%d) world (%.0f,%.0f): EE h %s python h %s  layers %s  S %s  EE f0 %02X" % (i, j,
              wm["lo"][0] + (i + .5) * 20, wm["lo"][2] + (j + .5) * 20, h[j, i], ph[j, i],
              np.round(H[:, j, i], 1).tolist(), wm["S"][:, j, i].astype(int).tolist(), f0[j, i]))
    print("wall px EE %d python %d, differ %d" % (wall.sum(), wm["wall"].sum(), (wall != wm["wall"]).sum()))
    np.savez(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "gridcheck_raster.npz"),
             h=h, n=n, y0=y0, f0=f0, wall=wall, ph=ph, pwall=wm["wall"])


def main():
    m = emu.connect()
    info = fpcam.load()
    cfg = info["symbols"]["cfg"]
    keep = "--keep" in sys.argv
    if "--force" in sys.argv or keep:
        b0 = gb_state(m)["builds"]
        m.write32(cfg + fpcam.OFF["gb_on"], 3 if keep else 2)
        wait = float(sys.argv[sys.argv.index("--wait") + 1]) if "--wait" in sys.argv else 30.0
        t0 = time.time()
        while time.time() - t0 < wait:
            d = gb_state(m)
            if d["builds"] != b0 and d["phase"] in (0, 14):
                if keep:
                    m.pause_sync()                       # read the same RAM the one-tick build saw
                break
            time.sleep(0.05)
        print("EE build done in %.1f s wall" % (time.time() - t0))
    d = gb_state(m)
    show(d)
    names = ["idle", "scan", "order", "bounds", "alloc", "raster", "flood0", "flood", "hpass", "comp", "final", "wall0",
             "wall", "grid", "held", "holes"]
    print("Mcycles per phase:", " ".join("%s %.1f" % (names[k], d["pcyc%d" % k] / 1e6) for k in range(16) if d["pcyc%d" % k]))
    was = m.status().get("paused") and not keep
    if not m.status().get("paused"):
        m.pause_sync()
    try:
        wm = walkmap.build(m)
        if wm is None:
            sys.exit("map changed during the read")
        dm = DryM(m)
        import io, contextlib
        with contextlib.redirect_stdout(io.StringIO()):
            fpcam.grid_upload(dm, info, wm, 800.0, 0.0, 0.0, dry=True)
        G = fpcam.GRID_ADDR
        py_g = dm.get(G, 32 + 64 * 64 * 2)
        ee_g = m.read_bytes(G, 32 + 64 * 64 * 2)
        hp = struct.unpack("<Iii3f2I", py_g[:32]); he = struct.unpack("<Iii3f2I", ee_g[:32])
        print("python grid", hp[1:]) ; print("EE grid    ", he[1:])
        nx, nz = hp[1], hp[2]
        fp = struct.unpack("<%dH" % (64 * 64), py_g[32:]); fe = struct.unpack("<%dH" % (64 * 64), ee_g[32:])
        diffs = [(k % nx, k // nx, fp[k], fe[k]) for k in range(nx * nz) if fp[k] != fe[k]] if hp[1:3] == he[1:3] else None
        if diffs is None:
            print("GRID SIZE DIFFERS")
        else:
            print("grid flags: %d of %d cells differ" % (len(diffs), nx * nz), diffs[:20])
            walk_p = sum(1 for k in range(nx * nz) if fp[k] & 1); walk_e = sum(1 for k in range(nx * nz) if fe[k] & 1)
            print("walkable cells python %d EE %d" % (walk_p, walk_e))
        H = fpcam.HGT_ADDR
        n = 16 + nx * nz * 32
        hpb, heb = dm.get(H, n), m.read_bytes(H, n)
        if hpb[:16] != heb[:16]:
            print("heights header differs", hpb[:16].hex(), heb[:16].hex())
        a = struct.unpack("<%dh" % (nx * nz * 16), hpb[16:]); b = struct.unpack("<%dh" % (nx * nz * 16), heb[16:])
        hd = [(k // 16, k % 16, a[k], b[k]) for k in range(len(a)) if a[k] != b[k]]
        print("heights: %d of %d samples differ, max |d| %s" % (len(hd), len(a),
              max((abs(x[2] - x[3]) for x in hd if -32768 not in x[2:]), default=0)), hd[:10])
        C = fpcam.CHPT_ADDR
        cp, ce = dm.get(C, 12 + 20 * 16), m.read_bytes(C, 12 + 20 * 16)
        print("chest points:", "same" if cp == ce else "DIFFER %s / %s" % (cp[:12 + 20 * 2].hex(), ce[:12 + 20 * 2].hex()))
        if keep and d["phase"] == 14:
            raster_diff(m, d, wm)
    finally:
        if keep:
            m.write32(cfg + fpcam.OFF["gb_on"], 1)     # frees the held scratch
        if not was:
            m.resume()


if __name__ == "__main__":
    main()
