"""Walkability map of the current field from map geometry in RAM (read-only).

  python walkmap.py OUT.png [--res 20] [--waist 60,160]

Floor = up-facing triangles within 30 of the player's floor height; wall = any map triangle
crossing the waist band (above the floor). Character clumps are excluded (only the clump with
the most atomics, i.e. the map, plus its satellites with map texture names). Red = wall,
grey = floor, dark = nothing; the player is the green dot, facing line in yellow.
"""
import argparse, struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
from collections import deque
import emu, atomics

# Arqa small stairs (2026-11-18, slot 4 17F): the ramp's low end hangs 50-70 above the floor (Thebel's start near 0),
# so the 30-per-pixel flood never climbed it. A step up to RAMP_STEP is allowed onto SLOPED surfaces only (up-facing
# normal y < RAMP_UP): ramps are sloped, object tops / ledges are flat. 0 = off (old behaviour).
RAMP_STEP, RAMP_UP = 80.0, 0.985
# Raised areas (> RAISE_MIN above the ground) stay floor only if they look like stairs + platform: at least AREA_MIN
# pixels, 90 % of them at most RAISE_MAX above the ground (the rest drop to the layer under them). Arqa 17F slot 4: stairs + platform 150-171 (~1950 px); a slanted
# decoration in a side room was climbed to 294 (and a 66 px bit of it to 158): not walkable in the game. Thebel 15F
# slot 2: a raised area 100-190 whose top is NOT flat (a flatness test lost it). Rejected areas keep the ground.
RAISE_MIN, RAISE_MAX, AREA_MIN = 100.0, 260.0, 400   # 260 (was 230): Adamah 256F ramp platform at 240 (2026-11-24)   # wall-base trims reach 65 (not raised)


def build(m, res=20.0, waist=(60.0, 160.0), ram=None):
    """Walkability arrays of the loaded map (dict: floor wall lo res player facing sig h, + 'info' text), or None
    when the map changed / a state was loaded during the read. In-process for the keeper (2026-11-14: two
    interpreter starts per floor were part of the new-floor delay)."""
    w0, w1 = waist
    # read while the game runs: map geometry is static, characters are excluded anyway, and a 5 s pause
    # froze the game on every grid rebuild (new floor, chest opened)
    from fpcam import map_sig
    sig0 = map_sig(m)                                  # same map before and after the read, or no output
    if ram is None:
        ram = emu.dump_ram_fast()                      # parallel: ~1 s (was ~5 s)
    if map_sig(m) != sig0 or m.read32(0x007B2638) < struct.unpack_from('<I', ram, 0x007B2638)[0]:
        return None
    u = lambda o: struct.unpack_from('<I', ram, o)[0]
    ok = lambda p: 0x100000 <= p < len(ram) and not p & 3
    mgr = u(0x007CD540); obj = u(u(u(mgr + 8) + 4)) if False else u(u(mgr + 8) + 4)
    model = u(obj + 0x128)
    P = np.array(struct.unpack_from('<3f', ram, model + 0x30)); F = np.array(struct.unpack_from('<3f', ram, model + 0x20))
    player_clump = u(model + 0xDC)
    clumps = atomics.find(ram)
    obj_clumps = set()                                     # clumps of every field object's model
    chars = []                                             # party / Shadow positions (category 1)
    tbl = u(mgr + 8)
    for cat in range(22):
        o = u(tbl + 4 * cat); n = 0
        while ok(o) and n < 128:
            mdl = u(o + 0x128)
            if ok(mdl) and ok(u(mdl + 0xDC)): obj_clumps.add(u(mdl + 0xDC))
            wpn = u(mdl + 0x3B8) if ok(mdl) and cat == 1 else 0   # party/Shadow weapon model: not a wall either
            if ok(wpn) and ok(u(wpn + 0xDC)): obj_clumps.add(u(wpn + 0xDC))
            if cat == 1 and ok(mdl):
                chars.append(struct.unpack_from('<3f', ram, mdl + 0x30))
            o = u(o + 0xF8); n += 1
    chars = np.array(chars).reshape(-1, 3)
    tris_all = []
    # bdrop loads into the game heap since 2026-11-23: skip its clumps by pointer like gridb.c gb_bd_clump
    # (Ctl 'BDR1' at 0x01F44000, clump[8] at +0x58); without it gridcheck's Python grid grew on Arqa 37F (2026-11-24)
    bd_clumps = set(struct.unpack_from('<8I', ram, 0x01F44058)) - {0} if u(0x01F44000) == 0x31524442 else set()
    for c, ats in clumps.items():
        if c == player_clump or c in bd_clumps: continue
        for at in ats:
            # backdrop clumps (bdrop module/blob/arena 0x01F40000-0x01FE0000) are not the map: bdrop moves them every
            # frame (2026-11-18: fpcam.c gridb.c saw them jump mid-build; they also shifted this walkmap's bounds)
            if 0x01F40000 <= at['addr'] < 0x01FE0000 or 0x01F40000 <= at['geo'] < 0x01FE0000:
                continue
            g = at['geo']
            mats, nm = u(g + 0x20), u(g + 0x24)
            names = []
            if ok(mats) and 0 < nm < 64:
                for i in range(nm):
                    mt = u(mats + 4 * i); tx = u(mt) if ok(mt) else 0
                    if ok(tx): names.append(ram[tx + 0x10:tx + 0x30].split(b'\0')[0].decode('latin1'))
            if c in obj_clumps:
                continue                                   # characters: player, party, NPCs, Shadows
            if all('light' in n or '_red0' in n for n in names):
                continue                                   # translucent light shafts / Yabbashah red glow sheets
                                                           # (f023_red01, 88F 2026-11-24) are not solid
            if names and all('_check' in n for n in names):
                continue                                   # Tartarus floating checker decoration (f221_check01): it moves
                                                           # with the hero and dips into the waist band (stray walls, 3F)
            nt, nv = u(g + 0x10), u(g + 0x14)
            tri, mt = u(g + 0x2C), u(g + 0x5C)
            if not (ok(tri) and ok(mt) and 0 < nt < 30000 and 0 < nv < 30000): continue
            vtx = u(mt + 0x14)
            if not ok(vtx): continue
            fr = at['frame']; L = np.array(struct.unpack_from('<16f', ram, fr + 0x50)).reshape(4, 4)
            V = np.frombuffer(ram[vtx:vtx + 12 * nv], dtype='<f4').reshape(nv, 3)
            W = V @ L[:3, :3] + L[3, :3]
            ix = np.frombuffer(ram[tri:tri + 8 * nt], dtype='<u2').reshape(nt, 4)[:, :3]
            ix = ix[(ix < nv).all(1)]
            if not names and len(ix) and len(chars):
                # untextured per-character proxies (hero 120 x 180 box, allies ~70 boxes; they follow the characters):
                # not walls. A stairs arrival puts the allies in front of the hero and their proxies blocked the step
                # ahead (Thebel 3F, slots 2/3, 2026-11-07).
                bmin, bmax = W[ix].reshape(-1, 3).min(0), W[ix].reshape(-1, 3).max(0)
                cen = (bmin + bmax) / 2
                if (bmax - bmin)[[0, 2]].max() < 300 and                     np.hypot(chars[:, 0] - cen[0], chars[:, 2] - cen[2]).min() < 250:
                    continue
            tris_all.append(W[ix])
    T = np.concatenate(tris_all)
    fl = P[1]
    lo = T.reshape(-1, 3).min(0); hi = T.reshape(-1, 3).max(0)
    res = float(res)
    nx, nz = int((hi[0] - lo[0]) / res) + 1, int((hi[2] - lo[2]) / res) + 1
    floor = np.zeros((nz, nx), bool); wall = np.zeros((nz, nx), bool)
    n = np.cross(T[:, 1] - T[:, 0], T[:, 2] - T[:, 0]); nn = np.linalg.norm(n, axis=1) + 1e-9
    up = n[:, 1] / nn
    y0s, y1s, ym = T[:, :, 1].min(1), T[:, :, 1].max(1), T[:, :, 1].mean(1)
    # floor: up-facing surfaces as height layers per pixel, then a flood fill from the player that only
    # crosses small height changes (ramps / small stairs: ~8 per pixel; a step of 20-40 at most), so
    # raised platforms reached by stairs are floor too, while object tops and ledges are not.
    K = 6
    H = np.full((K, nz, nx), np.nan, np.float32)
    S = np.zeros((K, nz, nx), bool)                     # layer comes from a sloped triangle (ramp)
    # up-facing triangles -> height layers, all triangles at once (2026-11-14: was one numpy pass per triangle,
    # ~1 s). Same result as the per-triangle loop: samples keep triangle order, and the layer insertion runs per
    # "rank" (n-th triangle covering a pixel), so each pass touches a pixel once, in the original order.
    sel_up = (up > 0.7) & (np.abs(ym - fl) < 1500)
    tris = T[sel_up].astype(np.float64)
    tslope = up[sel_up] < RAMP_UP
    if len(tris):
        xs, zs = tris[:, :, 0], tris[:, :, 2]
        ti0 = np.maximum(((xs.min(1) - lo[0]) / res).astype(int), 0); ti1 = np.minimum(((xs.max(1) - lo[0]) / res).astype(int), nx - 1)
        tj0 = np.maximum(((zs.min(1) - lo[2]) / res).astype(int), 0); tj1 = np.minimum(((zs.max(1) - lo[2]) / res).astype(int), nz - 1)
        ax, az, bx, bz, cx, cz = xs[:, 0], zs[:, 0], xs[:, 1], zs[:, 1], xs[:, 2], zs[:, 2]
        dd = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz)
        keep = (np.abs(dd) >= 1e-6) & (ti1 >= ti0) & (tj1 >= tj0)
        tw, th = np.where(keep, ti1 - ti0 + 1, 0), np.where(keep, tj1 - tj0 + 1, 0)
        cnt = tw * th
        t_end = np.cumsum(cnt)
        CH = 3_000_000                                 # samples per chunk (memory), whole triangles per chunk
        t = 0
        while t < len(tris):
            base = t_end[t - 1] if t else 0
            u = int(np.searchsorted(t_end, base + CH, side="right")); u = max(u, t + 1)
            tid = np.repeat(np.arange(t, u), cnt[t:u])
            off = np.arange(len(tid)) - (np.repeat(t_end[t:u] - cnt[t:u], cnt[t:u]) - 0)
            ii = ti0[tid] + off % np.maximum(tw[tid], 1); jj = tj0[tid] + off // np.maximum(tw[tid], 1)
            gx, gz = lo[0] + (ii + .5) * res, lo[2] + (jj + .5) * res
            d_ = dd[tid]
            l1 = ((bz[tid] - cz[tid]) * (gx - cx[tid]) + (cx[tid] - bx[tid]) * (gz - cz[tid])) / d_
            l2 = ((cz[tid] - az[tid]) * (gx - cx[tid]) + (ax[tid] - cx[tid]) * (gz - cz[tid])) / d_
            ins = (l1 >= -0.02) & (l2 >= -0.02) & (l1 + l2 <= 1.02)
            tt = tris[tid[ins]]; l1, l2 = l1[ins], l2[ins]
            yv_all = l1 * tt[:, 0, 1] + l2 * tt[:, 1, 1] + (1 - l1 - l2) * tt[:, 2, 1]
            jj_all, ii_all = jj[ins], ii[ins]
            sl_all = tslope[tid[ins]]
            pix = jj_all * nx + ii_all
            order = np.argsort(pix, kind="stable")         # by pixel, triangle order kept inside a pixel
            ps = pix[order]
            start = np.r_[0, np.nonzero(np.diff(ps))[0] + 1] if len(ps) else np.array([], int)
            rank = np.empty(len(ps), int)
            if len(ps):
                grp = np.repeat(start, np.diff(np.r_[start, len(ps)]))
                rank[order] = np.arange(len(ps)) - grp
            for r in range(int(rank.max()) + 1 if len(ps) else 0):
                sel = rank == r
                jj_, ii_, yv, sl = jj_all[sel], ii_all[sel], yv_all[sel], sl_all[sel]
                for k in range(K):                     # first free layer (or same height: dedupe)
                    cur = H[k, jj_, ii_]
                    put = np.isnan(cur) | (np.abs(cur - yv) < 5)
                    H[k, jj_[put], ii_[put]] = yv[put]
                    S[k, jj_[put], ii_[put]] |= sl[put]
                    jj_, ii_, yv, sl = jj_[~put], ii_[~put], yv[~put], sl[~put]
                    if not len(jj_): break
            t = u
    STEP = 30
    h = np.full((nz, nx), np.nan, np.float32)
    pi0, pj0 = int((P[0] - lo[0]) / res), int((P[2] - lo[2]) / res)
    c0 = H[:, pj0, pi0]; k0 = np.nanargmin(np.abs(c0 - fl)) if np.isfinite(c0).any() else None
    if k0 is not None and abs(c0[k0] - fl) < 300:          # nearest layer (the hero's y can lag behind a step)
        fl = float(c0[k0])
        h[pj0, pi0] = c0[k0]
        # breadth-first fill over (layer, pixel) nodes, one whole frontier per numpy pass (2026-11-14: the per-pixel
        # deque took seconds). A neighbour layer is reached within STEP, or within RAMP_STEP when it is a sloped
        # surface. 2026-11-18 (Arqa 17F, slot 4): layers, not pixels: the ground runs on UNDER a ramp, and a
        # one-layer-per-pixel fill kept to the ground and never got onto the ramp. Each pixel then keeps its
        # highest reached layer (the ramp / platform the hero walks on).
        V = np.zeros(H.shape, bool)
        V[k0, pj0, pi0] = True
        fk, fj, fi = np.array([k0]), np.array([pj0]), np.array([pi0])
        Hinf = np.where(np.isnan(H), np.inf, H)
        while len(fj):
            y = H[fk, fj, fi]; nk_, nj_, ni_ = [], [], []
            for dj, di in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                jj, ii = fj + dj, fi + di
                k = (jj >= 0) & (jj < nz) & (ii >= 0) & (ii < nx)
                jj, ii, yy = jj[k], ii[k], y[k]
                if not len(jj): continue
                c = np.abs(Hinf[:, jj, ii] - yy)                         # (K, n)
                ok_ = ((c <= STEP) | ((c <= RAMP_STEP) & S[:, jj, ii])) & ~V[:, jj, ii]
                ks, idx = np.nonzero(ok_)
                if not len(ks): continue
                nk_.append(ks); nj_.append(jj[idx]); ni_.append(ii[idx])
            if not nk_: break
            fk, fj, fi = np.concatenate(nk_), np.concatenate(nj_), np.concatenate(ni_)
            _, first = np.unique((fk * nz + fj) * nx + fi, return_index=True)
            fk, fj, fi = fk[first], fj[first], fi[first]
            V[fk, fj, fi] = True
        Hhi = np.where(V, Hinf, -np.inf)
        kmax = Hhi.argmax(0)
        Hv = Hhi.max(0)
        h = np.where(np.isfinite(Hv), Hv, np.nan).astype(np.float32)
        Hlo = np.where(V, Hinf, np.inf).min(0)
        low = np.where(np.isfinite(Hlo), Hlo, np.nan).astype(np.float32)
        if np.isfinite(h).any():
            # platforms: connected areas of the highest reached layer more than RAISE_MIN above the ground, with a
            # flat part (FLAT_MIN px) and at most RAISE_MAX high. Each pixel then stands on the ground (lowest
            # reached layer) unless a raised layer there is connected to such a platform through raised layers
            # going down or level only (the ramp down to the ground; uphill would climb decorations through the
            # wall-base trims); decorations / trims / object tops keep the ground.
            g0 = float(np.nanpercentile(h, 5))
            jj_, ii_ = np.indices(h.shape)
            flat = ~S[kmax, jj_, ii_]
            raised = np.nan_to_num(h, nan=-1e9) > g0 + RAISE_MIN
            seen = np.zeros(h.shape, bool)
            seeds = []
            for sj, si in zip(*np.nonzero(raised)):
                if seen[sj, si]: continue
                comp, dq = [], deque([(sj, si)]); seen[sj, si] = True
                while dq:
                    j, i = dq.popleft(); comp.append((j, i))
                    for j2, i2 in ((j + 1, i), (j - 1, i), (j, i + 1), (j, i - 1)):
                        if 0 <= j2 < nz and 0 <= i2 < nx and raised[j2, i2] and not seen[j2, i2]:
                            seen[j2, i2] = True; dq.append((j2, i2))
                cj, ci = np.array(comp).T
                # p90, not max: things standing on a platform are climbed too (Thebel 15F: median 160, max 308)
                if np.percentile(h[cj, ci], 90) <= g0 + RAISE_MAX and len(comp) >= AREA_MIN:
                    seeds += [(kmax[j, i], j, i) for j, i in comp if h[j, i] <= g0 + RAISE_MAX]
            # raised nodes: reached layers above the pixel's ground (or the only layer, above RAISE_MIN)
            E = V & ((Hinf > low[None] + 5) | (Hinf > g0 + RAISE_MIN))
            A = np.zeros(H.shape, bool)
            dq = deque(seeds)
            for k, j, i in seeds: A[k, j, i] = True
            while dq:
                k, j, i = dq.popleft(); y = H[k, j, i]
                for j2, i2 in ((j + 1, i), (j - 1, i), (j, i + 1), (j, i - 1)):
                    if not (0 <= j2 < nz and 0 <= i2 < nx): continue
                    for k2 in range(K):
                        if E[k2, j2, i2] and not A[k2, j2, i2]:
                            c = abs(Hinf[k2, j2, i2] - y)
                            if Hinf[k2, j2, i2] > y + 5: continue      # downhill / level only: a ramp descends
                            if c <= STEP or (c <= RAMP_STEP and S[k2, j2, i2]):
                                A[k2, j2, i2] = True; dq.append((k2, j2, i2))
            Ha = np.where(A, Hinf, -np.inf).max(0)
            h = np.where(np.isfinite(Ha), Ha, np.where(low <= g0 + RAISE_MIN, low, np.nan)).astype(np.float32)
    # 1-pixel holes in a ramp (Arqa 17F, 2026-11-18): the riser between two stair pieces can fall between pixel
    # centres, so one row sees only the ground under the ramp (h 30 -> 0 -> 50) and the grid's ledge test refused the
    # step onto the platform. A pixel more than HOLE below both neighbours along z (else x), whose neighbours are within
    # HOLE of each other, takes their mean. Decided on the unfilled heights (fpcam.c gridb.c gb_holes: same rule).
    HOLE = 25.0
    pad = np.pad(h, 1, constant_values=np.nan)
    hz0, hz1, hx0, hx1 = pad[:-2, 1:-1], pad[2:, 1:-1], pad[1:-1, :-2], pad[1:-1, 2:]
    with np.errstate(invalid="ignore"):
        # neighbours within 2 x HOLE: the mean splits the riser into two steps the ledge test passes (2026-11-18,
        # Arqa 17F second layout: 113 -> 0 -> 147, a 34-high riser)
        fz = (hz0 - h > HOLE) & (hz1 - h > HOLE) & (np.abs(hz1 - hz0) <= 2 * HOLE)
        fx = (hx0 - h > HOLE) & (hx1 - h > HOLE) & (np.abs(hx1 - hx0) <= 2 * HOLE)
    h = np.where(fz, (hz0 + hz1) / 2, np.where(fx, (hx0 + hx1) / 2, h)).astype(np.float32)
    floor = np.isfinite(h)
    # local floor height for the wall test: h, spread 3 pixels into gaps, else the player's floor
    hw = h.copy()
    for _ in range(3):
        m_ = np.isnan(hw); sh = np.full_like(hw, np.nan)
        for dj, di in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            s_ = np.roll(np.roll(hw, dj, 0), di, 1); sh = np.where(np.isnan(sh), s_, np.fmax(sh, s_))
        hw[m_] = sh[m_]
    hw[np.isnan(hw)] = fl
    # walls: thin vertical tris -> their edges sampled at 40 points, kept inside the waist band (vectorised)
    hmin, hmax = float(np.nanmin(hw)), float(np.nanmax(hw))
    # step risers (short faces above a stair's collision ramp) are not walls: real walls are taller
    Wt = T[(y1s > hmin + w0) & (y0s < hmax + w1) & (np.abs(up) < 0.7) & (y1s - y0s >= 50)]
    if len(Wt):
        A = np.concatenate([Wt[:, 0], Wt[:, 1], Wt[:, 2]]); B = np.concatenate([Wt[:, 1], Wt[:, 2], Wt[:, 0]])
        sg = np.linspace(0, 1, 40)[None, :, None]
        Pp = (A[:, None, :] + (B - A)[:, None, :] * sg).reshape(-1, 3)
        ii = ((Pp[:, 0] - lo[0]) / res).astype(int); jj = ((Pp[:, 2] - lo[2]) / res).astype(int)
        k = (ii >= 0) & (ii < nx) & (jj >= 0) & (jj < nz)
        Pp, ii, jj = Pp[k], ii[k], jj[k]
        loc = hw[jj, ii]                                   # band relative to the local floor (stairs, platforms)
        k = (Pp[:, 1] >= loc + w0 - 40) & (Pp[:, 1] <= loc + w1 + 400)
        wall[jj[k], ii[k]] = True
    info = 'map x %.0f..%.0f  z %.0f..%.0f  (%dx%d @%g)  player (%.0f %.0f %.0f) floor y %.0f  tris %d' % (
        lo[0], hi[0], lo[2], hi[2], nx, nz, res, *P, fl, len(T))
    return dict(floor=floor, wall=wall, lo=lo, res=res, player=P, facing=F, sig=sig0, h=h, info=info, fl=fl, H=H, S=S)


def save(d, out):
    """PNG (red = wall, grey = floor, brighter = higher, green dot = player) + .npz next to it."""
    from PIL import Image, ImageDraw
    floor, wall, h, fl, lo, res, P, F = (d[k] for k in ("floor", "wall", "h", "fl", "lo", "res", "player", "facing"))
    nz, nx = floor.shape
    img = np.zeros((nz, nx, 3), np.uint8)
    img[floor] = np.stack([np.clip(120 + (h[floor] - fl) * 0.5, 60, 250).astype(np.uint8)] * 3, 1)
    img[wall] = (220, 40, 40)
    im = Image.fromarray(img[::-1]).resize((nx * 2, nz * 2), Image.NEAREST)
    dr = ImageDraw.Draw(im)
    px, pz = (P[0] - lo[0]) / res * 2, (nz - (P[2] - lo[2]) / res) * 2
    dr.ellipse([px - 4, pz - 4, px + 4, pz + 4], fill=(0, 255, 0))
    dr.line([px, pz, px + F[0] * 30, pz - F[2] * 30], fill=(255, 255, 0), width=2)
    im.save(out)
    np.savez(os.path.splitext(out)[0] + '.npz', floor=floor, wall=wall, lo=lo, res=res, player=P, facing=F,
             sig=d["sig"], h=h)


if __name__ == "__main__":
    ap = argparse.ArgumentParser(); ap.add_argument('out'); ap.add_argument('--res', type=float, default=20)
    ap.add_argument('--waist', default='60,160'); a = ap.parse_args()
    d = build(emu.connect(), a.res, tuple(map(float, a.waist.split(','))))
    if d is None:
        sys.exit('map changed or state loaded during the RAM read: no walkmap written')
    save(d, a.out)
    print(d["info"])
