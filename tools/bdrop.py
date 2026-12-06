"""Battle-stage backdrop for first-person Tartarus (bdrop/bdrop.c).

  python bdrop.py load [STAGE]     write module + stage blob (default 251 = Thebel), hook "draw opac field"
  python bdrop.py status           control block, clumps, arena use
  python bdrop.py set KEY VALUE    scale / yoff / yaw_speed / enable / follow / cscaleN (live)
  python bdrop.py swap             write a new module build (loaded objects stay)
  python bdrop.py hook | unhook    (re)attach / detach the draw task wrapper (objects stay loaded)

The module loads the stage once with the game's RenderWare readers into a private arena (0x01F70000-0x01FD0000).
Never rewrite the arena while state == 2 (RW free lists may hold blocks there): a reload needs a savestate
load or a reboot (state resets with RAM).
"""
import json
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "build", "backdrop"))

JSON = os.path.join(ROOT, "bdrop", "bdrop.json")
CTL, BLOB, BLOB_END = 0x01F44000, 0x01F46000, 0x01F70000
MOD_LO, MOD_HI = 0x01F40000, 0x01F44000
MAGIC = 0x31524442
TASK_ROOT = 0x007CE07C
# hooked render task: "3D Draw Begin" (0x00199520) begins the field camera and leaves it open; drawing right
# after it puts the backdrop under every field surface (skybox). "draw opac field" (0x0019D410) ran after some
# map pieces were already drawn.
TASK_NAME, OPAC_FN, AFTER = b"3D Draw Begin\x00\x00\x00", 0x00199520, 1
NCL = 8

# Ctl layout (bdrop.c)
OFF = {"magic": 0, "state": 4, "enable": 8, "tex_off": 12, "tex_len": 16, "nrmd": 20,
       "rmd_off": 24, "rmd_len": 24 + 32, "clump": 24 + 64, "dict": 24 + 96, "arena_cur": 124, "err": 128,
       "frames": 132, "mallocs": 136, "frees_kept": 140, "scale": 144, "yoff": 148, "yaw_speed": 152,
       "yaw": 156, "follow": 160, "wx": 164, "wy": 168, "wz": 172, "rot": 176, "cscale": 176 + NCL * 48}
OFF["orig_malloc"] = OFF["cscale"] + 4 * NCL
OFF["draws"] = OFF["orig_malloc"] + 16
OFF["dbg"] = OFF["draws"] + 4
OFF["cysc"] = OFF["dbg"] + 16
OFF["cyoff"] = OFF["cysc"] + 4 * NCL
OFF["nofog"] = OFF["cyoff"] + 4 * NCL
OFF["copies"] = OFF["nofog"] + 4
OFF["skybox"] = OFF["copies"] + 4 * NCL
OFF["task_fn"] = OFF["skybox"] + 4
OFF["after"] = OFF["task_fn"] + 4
OFF["far"] = OFF["after"] + 4
OFF["bright"] = OFF["far"] + 4
OFF["nprops"] = OFF["bright"] + 4 * NCL
OFF["pbright"] = OFF["nprops"] + 4
OFF["seed"] = OFF["pbright"] + 4
OFF["dict2"] = OFF["seed"] + 4
OFF["props"] = OFF["dict2"] + 4 * NCL
NPROP, PROP_SIZE = 16, 40
OFF["heapmask"] = OFF["props"] + NPROP * PROP_SIZE   # + idle, unloads, loads (2026-11-23)
FLOATS = {"scale", "yoff", "yaw_speed", "yaw", "wx", "wy", "wz", "far"}

# base matrices (rows right, up, at, pos) = the battle's root frames (Thebel battle, slot 10 RAM)
ROT_Y90 = (0, 0, -1, 0, 1, 0, 1, 0, 0)
ID = (1, 0, 0, 0, 1, 0, 0, 0, 1)
STAGES = {
    # stage: (pack, [(rmd, base rows, base pos)])  order = clump index = enable bit
    251: ("/FIELD/PACK/F251_001.FPC", "f251_001.rws",
          [("m251_004.RMD", ROT_Y90, (0, -853.7, 0)),      # 0 checkered ring (animated in battle)
           ("m251_031.RMD", ROT_Y90, (0, 0, 0)),           # 1 floating checkered blocks + walls
           ("m251_013.RMD", ID, (0, 0.268, 0)),            # 2 red streaks
           ("m251_001.RMD", ID, (0, 0, 0))]),              # 3 floor light
    # Arqa (2026-11-18, battle field 222/1 seen live, slot 3): one backdrop clump, the dark tunnel (2 halves) + the
    # red "effe" parts ring; root frame identity at y -2.5 (battle RAM). The grey ribbon, arena and purple shards are
    # the stage's RpWorld (not loadable as clumps). F252 = byte-identical copy of F222.
    222: ("/FIELD/PACK/F222_001.FPC", "f222_001.rws",
          [("M222_001.RMD", ID, (0, -2.5, 0))]),
}
# what each stage needs loaded (any slot) and draws as whole clumps; props come from POOL. Names missing from the
# loaded set are appended when they carry their own texdict (Arqa after Thebel); otherwise the backdrop stays off
# until a reboot / state load (Thebel after an Arqa-first boot: the m251 RMDs use the FPC texdict).
STAGE_SET = {251: ["m251_004.RMD", "m251_031.RMD", "m251_013.RMD", "m251_001.RMD",
                   "M221_003.RMD", "M221_033.RMD", "M221_005.RMD"],
             222: ["M222_001.RMD"]}
DRAW = {251: ["m251_004.RMD"], 222: ["M222_001.RMD"]}
CAT, CAT_MAGIC = CTL + 0x1000, 0x31544143       # python-only catalog in the CTL page: magic + NCL x 16-byte names


# look tuned on Thebel 2F (slot 5, 2026-11-07): ring 1.5x taller as the far wall, cube set 3x further out,
# 1500 up and drawn 4 times around the player; far clip 12000 for the frame so field geometry occludes it
# 2026-11-07 user: dimmer (material colour 80, PS2 128 = 1.0) and the hallway end dark again: the ring is raised
# (cyoff0 775) so its transparent bottom rows sit at eye level and the black clear colour shows at the horizon
DEFAULTS = {"enable": 1, "nofog": 1, "far": 12000.0, "cysc0": 1.5, "cyoff0": 775.0, "cscale1": 3.0, "cyoff1": 1500.0,
            "copies1": 4, "bright0": 80, "bright1": 80}
# per stage (load): Thebel = DEFAULTS; other stages only the common keys + their clump look (by clump name, also used
# when the clump is appended to another stage's load)
COMMON = {"enable": 1, "nofog": 1, "far": 12000.0}
# Arqa tunnel: bright 48 (user 2026-11-18, slot 4: "too bright", the top band looked cut; 48 hides it)
LOOK = {"M222_001.RMD": {"bright": 48}}   # keys cscale / cysc / cyoff / copies / bright (tuned live, re-applied)
# ---- scattered props (2026-11-13, user: "too full": fewer items, spaced out, half brightness, other battles' items)
# Thebel battles use stage F251 or F221; F221 adds three prop models (own texdict inside each RMD). They are appended
# to the loaded stage (clumps 4..) in batches that fit the blob, then single atomic groups of every prop clump are
# placed once each around the player, rolled per floor (seed = floor number).
EXTRA = {251: [["M221_003.RMD", "M221_033.RMD"], ["M221_005.RMD"]]}     # append batches (blob is 168 KB)
# prop pool: (rmd file, atomic indices in the file's atomic list, scale). Indices from rwmodel.parse_clump.
POOL = {251: [("m251_031.RMD", (0,), 2.6),          # checkered floor cluster
              ("m251_031.RMD", (1, 2), 2.6),        # floor cluster + small wall
              ("m251_031.RMD", (4,), 3.0),          # wall piece
              ("m251_031.RMD", (3,), 4.0),          # thin wall slab
              ("M221_003.RMD", (0,), 3.0),          # broken pillar
              ("M221_003.RMD", (1,), 3.0),          # cyan crystal
              ("M221_005.RMD", (0, 1, 2, 3), 2.2),  # platform + cyan crystals
              ("M221_005.RMD", (4, 5, 6, 7), 2.2),  # second platform + crystals
              ("M221_033.RMD", (0, 1, 2), 2.4)]}    # checkered block cluster
PROPS_N = 6                 # items per floor (was 4 copies x 5 pieces = 20)
PROP_DIST = (7500.0, 10000.0)
PROP_H = (900.0, 3600.0)
PROP_BRIGHT = 40            # half of the ring's 80 (user)
# /FIELD/RMD copies first: they carry their own texdict (appendable); the battle packs (f25x/x) hold same-named
# RMDs without one (F222_001.FPC m222_001.RMD 29620 B vs /FIELD/RMD/M222_001.RMD 40820 B, same clump)
RMD_CACHE = os.path.join(ROOT, "build", "backdrop", "battle", "rmd_cache")
RAW_DIRS = [os.path.join(ROOT, "build", "backdrop", "battle", "stages", "F222", "raw"),
            os.path.join(ROOT, "build", "backdrop", "battle", "stages", "F221", "raw"),
            RMD_CACHE,
            os.path.join(ROOT, "build", "backdrop", "battle", "f25x", "x")]


def rmd_bytes(name):
    for d in RAW_DIRS:
        p = os.path.join(d, name)
        if os.path.exists(p):
            return open(p, "rb").read()
    from cvm import Cvm, ISO
    d = Cvm(ISO, "DATA.CVM").get("/FIELD/RMD/" + name.upper())
    os.makedirs(RMD_CACHE, exist_ok=True)
    open(os.path.join(RMD_CACHE, name), "wb").write(d)
    return d


def clump_names(stage):
    return [r[0] for r in STAGES[stage][2]] + [n for b in EXTRA.get(stage, []) for n in b]


_atoms_cache = {}


def file_atoms(name):
    """per file atomic: (key, tris, bbox lo, bbox hi in root-frame space). key = rounded local pos of its frame
    and of its parent frame (frames 7/9 of M221_005 share a local pos; their parents differ)"""
    if name in _atoms_cache:
        return _atoms_cache[name]
    sys.path.insert(0, os.path.join(ROOT, "build", "backdrop", "battle", "scripts"))
    import numpy as np
    import rwmodel
    d = rmd_bytes(name)
    out = []
    for t, sz, v, b in rwmodel.chunks(d, rwmodel.rmd_start(d), len(d)):
        if t != 0x10:
            continue
        frames, geoms, atoms = rwmodel.parse_clump(d, b, b + sz)
        for a in atoms:
            fi, gi = a[0], a[1]
            M, i = np.eye(4), fi
            while i > 0:                                  # chain up to (not incl.) the root frame 0
                mm, par = frames[i]
                T = np.eye(4); T[:3, :3] = mm[:3]; T[3, :3] = mm[3]
                M = M @ T; i = par
            V = np.c_[geoms[gi]["V"], np.ones(len(geoms[gi]["V"]))] @ M
            par = frames[fi][1]
            key = tuple(int(round(x)) for x in frames[fi][0][3]) + \
                (tuple(int(round(x)) for x in frames[par][0][3]) if par >= 0 else ())
            out.append((key, len(geoms[gi]["tris"]), V[:, :3].min(0), V[:, :3].max(0)))
        break
    _atoms_cache[name] = out
    return out


def ram_atoms(m, cl):
    """clump atomic list in RAM order (reverse of the file): key (frame + parent local pos), tris"""
    out, head = [], cl + 8
    l = m.read32(head)
    for _ in range(64):
        if l == head or not (0x100000 <= l < 0x2000000):
            break
        a = l - 0x40
        fr, g = m.read32(a + 4), m.read32(a + 0x18)
        pos = struct.unpack("<3f", m.read_bytes(fr + 0x40, 12))       # RwFrame modelling matrix pos
        par = m.read32(fr + 4)
        ppos = struct.unpack("<3f", m.read_bytes(par + 0x40, 12)) if 0x100000 <= par < 0x2000000 else None
        key = tuple(int(round(x)) for x in pos) + (tuple(int(round(x)) for x in ppos) if ppos else ())
        out.append((key, m.read32(g + 0x10)))                          # RpGeometry +0x10 numTriangles
        l = m.read32(l)
    return out


def _close(a, b):
    return len(a) == len(b) and all(abs(x - y) <= 2 for x, y in zip(a, b))


def roll_props(m, stage, seed):
    import random
    import numpy as np
    names = loaded_names(m)
    nrmd = m.read32(CTL + OFF["nrmd"])
    clumps = struct.unpack("<%dI" % NCL, m.read_bytes(CTL + OFF["clump"], 4 * NCL))
    items = []
    for name, idx, sc in POOL[stage]:
        ci = names.index(name)
        if ci >= nrmd or not (0x100000 <= clumps[ci] < 0x2000000):
            return False
        fa, ra = file_atoms(name), ram_atoms(m, clumps[ci])
        mask, lo, hi = 0, None, None
        for i in idx:
            key, tris, a0, a1 = fa[i]
            ks = [k for k, (rk, rt) in enumerate(ra) if rt == tris and _close(rk, key)]
            if len(ks) != 1:
                raise RuntimeError("%s atomic %d: %d RAM matches" % (name, i, len(ks)))
            mask |= 1 << ks[0]
            lo = a0 if lo is None else np.minimum(lo, a0)
            hi = a1 if hi is None else np.maximum(hi, a1)
        items.append((ci, mask, (lo + hi) / 2, sc))
    rng = random.Random(seed * 7919 + stage)
    pick = rng.sample(items, min(PROPS_N, len(items)))
    base = rng.uniform(-3.1, 3.1)
    raw = bytearray()
    for k, (ci, mask, c, sc) in enumerate(pick):
        ang = base + k * 6.2831853 / len(pick) + rng.uniform(-0.3, 0.3)
        ang = (ang + 3.14159265) % 6.2831853 - 3.14159265
        raw += struct.pack("<II3f5f", ci, mask, *[float(x) for x in c], ang, rng.uniform(*PROP_DIST),
                           rng.uniform(*PROP_H), rng.uniform(-3.1, 3.1), sc)
    m.write32(CTL + OFF["nprops"], 0)
    m.write_bytes(CTL + OFF["props"], bytes(raw))
    m.write32(CTL + OFF["pbright"], PROP_BRIGHT)
    m.write32(CTL + OFF["seed"], seed)
    m.write32(CTL + OFF["nprops"], len(pick))
    return True


def append_next(m, stage, log):
    """loaded (state 2) with fewer clumps than the stage list: write the next batch of RMDs into the blob (the loaded
    objects no longer read it) and ask the module to read them (state 4). Returns True when one was started."""
    names = clump_names(stage)
    nrmd = m.read32(CTL + OFF["nrmd"])
    if nrmd >= len(names) or nrmd >= NCL:
        return False
    done, batch = len(STAGES[stage][2]), None
    for b in EXTRA.get(stage, []):
        if nrmd < done + len(b):
            batch = b
            break
        done += len(b)
    if batch is None or nrmd != done:
        return False
    blob, offs = bytearray(), []
    for n in batch:
        d = rmd_bytes(n)
        blob += bytes((-len(blob)) % 64)
        offs.append((len(blob), len(d)))
        blob += d
    if BLOB + len(blob) > BLOB_END:
        raise RuntimeError("append batch too big: %d" % len(blob))
    m.write_bytes(BLOB, bytes(blob))
    for k, (o, n) in enumerate(offs):
        i = nrmd + k
        m.write32(CTL + OFF["rmd_off"] + 4 * i, o)
        m.write32(CTL + OFF["rmd_len"] + 4 * i, n)
        m.write32(CTL + OFF["clump"] + 4 * i, 0)
    set_names(m, loaded_names(m) + list(batch))
    m.write32(CTL + OFF["nrmd"], nrmd + len(batch))
    m.write32(CTL + 4, 4)
    log("backdrop: appending %s" % ", ".join(batch))
    return True


# Tartarus field (major id) -> battle stage. Thebel: 251 (and 221) battles; Arqa: 222/1 seen live 2026-11-18 (slot 3).
FIELD_STAGE = {21: 251, 22: 222}


def loaded_names(m):
    """clump file per slot: the catalog, else (loads before 2026-11-18 were always Thebel) clump_names(251)"""
    if m.read32(CTL) != MAGIC or m.read32(CTL + 4) not in (2, 4):
        return []
    n = min(m.read32(CTL + OFF["nrmd"]), NCL)
    if m.read32(CAT) == CAT_MAGIC:
        raw = m.read_bytes(CAT + 4, 16 * NCL)
        return [raw[16 * i:16 * i + 16].split(bytes(1))[0].decode("latin1") for i in range(n)]
    return clump_names(251)[:n]


def set_names(m, names):
    raw = b"".join(x.encode("latin1")[:15].ljust(16, bytes(1)) for x in names[:NCL]).ljust(16 * NCL, bytes(1))
    m.write32(CAT, 0); m.write_bytes(CAT + 4, raw); m.write32(CAT, CAT_MAGIC)


def own_dict(name):
    """the RMD carries its own texdict (chunk 0x16 before the clump): it can be appended to any loaded stage"""
    sys.path.insert(0, os.path.join(ROOT, "build", "backdrop", "battle", "scripts"))
    import rwmodel
    d = rmd_bytes(name)
    for t, sz, v, b in rwmodel.chunks(d, rwmodel.rmd_start(d), len(d)):
        return t == 0x16
    return False


def write_look(m, k, name, R, P):
    """slot k: base matrix + LOOK[name] (cscale / cysc / cyoff / copies / bright; 0 = module default)"""
    look = LOOK.get(name, {})
    m.write_bytes(CTL + OFF["rot"] + 48 * k, struct.pack("<12f", *R, *P))
    for key in ("cscale", "cysc", "cyoff", "copies", "bright"):
        v = look.get(key, 0)
        m.write_bytes(CTL + OFF[key] + 4 * k, struct.pack("<f", v) if key in ("cscale", "cysc", "cyoff")
                      else struct.pack("<I", int(v)))


JOB, JOB_MAGIC, JOB_MAX = CTL + 0x800, 0x31424A46, 4   # bdrop.c file job (release step 4, 2026-11-18)


def job_busy(m):
    return m.read32(JOB) == JOB_MAGIC and m.read32(JOB + 4) in (1, 2, 3)


def append_names(m, names, log):
    """state 2: own-texdict RMDs appended. Since 2026-11-18 the EE reads them from the disc itself (bdrop.c file job:
    the game's file manager, no bytes from Python); the blob path below stays for >4 names."""
    have = loaded_names(m)
    nrmd = len(have)
    if nrmd + len(names) > NCL:
        return False
    if len(names) <= JOB_MAX:
        base = {r[0]: (r[1], r[2]) for st in STAGES.values() for r in st[2]}
        for i, n in enumerate(names):
            write_look(m, nrmd + i, n, *base.get(n, (ID, (0, 0, 0))))
        set_names(m, have + list(names))             # read as [:nrmd]: they count once the EE has loaded them
        m.write32(JOB + 4, 0)
        raw = b"".join(("field/rmd/" + n).encode("latin1")[:47].ljust(48, bytes(1)) for n in names)
        m.write_bytes(JOB + 0x24, raw.ljust(48 * JOB_MAX, bytes(1)))
        m.write_bytes(JOB + 8, struct.pack("<II", len(names), nrmd))
        m.write32(JOB, JOB_MAGIC)
        m.write32(JOB + 4, 1)
        log("backdrop: EE file job for %s" % ", ".join(names))
        return True
    base = {r[0]: (r[1], r[2]) for st in STAGES.values() for r in st[2]}
    blob, offs = bytearray(), []
    for n in names:
        d = rmd_bytes(n)
        blob += bytes((-len(blob)) % 64)
        offs.append((len(blob), len(d)))
        blob += d
    if BLOB + len(blob) > BLOB_END:
        raise RuntimeError("append batch too big: %d" % len(blob))
    m.write_bytes(BLOB, bytes(blob))
    for i, (o, n) in enumerate(offs):
        k = nrmd + i
        m.write32(CTL + OFF["rmd_off"] + 4 * k, o)
        m.write32(CTL + OFF["rmd_len"] + 4 * k, n)
        m.write32(CTL + OFF["clump"] + 4 * k, 0)
        write_look(m, k, names[i], *base.get(names[i], (ID, (0, 0, 0))))
    set_names(m, have + list(names))
    m.write32(CTL + OFF["nrmd"], nrmd + len(names))
    m.write32(CTL + 4, 4)
    log("backdrop: appending %s" % ", ".join(names))
    return True


def stage_files(stage):
    pack, rws, rmds = STAGES[stage]
    cache = os.path.join(ROOT, "build", "backdrop", "battle", "f25x", "x")
    files = {}
    for n in [rws] + [r[0] for r in rmds]:
        p = os.path.join(cache, n)
        if not os.path.exists(p):
            from cvm import Cvm, ISO  # the respective helper (not published; legacy keeper path only)
            import pac
            d = Cvm(ISO, "DATA.CVM").get(pack)
            for name, o, s in pac.parse(d)[0]:
                os.makedirs(cache, exist_ok=True)
                open(os.path.join(cache, name), "wb").write(d[o:o + s])
        files[n] = open(p, "rb").read() if os.path.exists(p) else rmd_bytes(n)
    # texdict: only the first chunk (0x16) of the .rws (the rest is the battle floor RpWorld)
    t, size = struct.unpack_from("<II", files[rws], 0)
    assert t == 0x16
    return files[rws][:12 + size], [(files[r[0]], r[1], r[2]) for r in rmds]


def find_task(m):
    n = m.read32(TASK_ROOT)
    for _ in range(512):
        if not (0x100000 <= n < 0x2000000):
            return None
        if m.read_bytes(n, 16).split(bytes(1))[0] == TASK_NAME.split(bytes(1))[0]:
            return n
        n = m.read32(n + 0x40)
    return None


def hook(m, on=True):
    n = find_task(m)
    if n is None:
        print("task not found")
        return False
    entry = json.load(open(JSON))["symbols"]["bd_opac"]
    entry = int(entry, 16) if isinstance(entry, str) else entry
    fn = m.read32(n + 0x34)
    want, have = (entry, OPAC_FN) if on else (OPAC_FN, entry)
    if fn == have:
        if on:
            m.write32(CTL + OFF["task_fn"], OPAC_FN)
            m.write32(CTL + OFF["after"], AFTER)
        m.write32(n + 0x34, want)
    print("task %08X fn %08X -> %08X" % (n, fn, m.read32(n + 0x34)))
    return True


def wctl(m, key, val):
    if key in FLOATS or key.startswith(("cscale", "cysc", "cyoff")):
        m.write_bytes(CTL + OFF_of(key), struct.pack("<f", float(val)))
    else:
        m.write32(CTL + OFF_of(key), int(val, 0) if isinstance(val, str) else int(val))


def OFF_of(key):
    for arr in ("cscale", "cysc", "cyoff", "copies", "bright"):
        if key.startswith(arr):
            return OFF[arr] + 4 * int(key[len(arr):])
    return OFF[key]


def load(m, stage):
    if m.read32(CTL) == MAGIC and m.read32(CTL + 4) == 2:
        sys.exit("already loaded (state 2): reload needs a savestate load / reboot")
    info = json.load(open(JSON))
    code = struct.pack("<%dI" % len(info["words"]), *info["words"])
    tex, rmds = stage_files(stage)
    blob = bytearray(tex)
    offs = []
    for d, _, _ in rmds:
        blob += bytes((-len(blob)) % 64)
        offs.append((len(blob), len(d)))
        blob += d
    assert BLOB + len(blob) <= BLOB_END, len(blob)
    hook(m, False)
    m.write32(CTL, 0)
    time.sleep(0.15)
    m.code_write(info["base"], code)
    m.write_bytes(BLOB, bytes(blob))
    ctl = bytearray(OFF["props"] + NPROP * PROP_SIZE)
    struct.pack_into("<IIIIII", ctl, 0, 0, 0, (1 << len(rmds)) - 1 & 0x3, 0, len(tex), len(rmds))
    for i, (o, n) in enumerate(offs):
        struct.pack_into("<I", ctl, OFF["rmd_off"] + 4 * i, o)
        struct.pack_into("<I", ctl, OFF["rmd_len"] + 4 * i, n)
    struct.pack_into("<3f", ctl, OFF["scale"], 1.0, 0.0, 0.0005)
    struct.pack_into("<I", ctl, OFF["follow"], 1)
    for k, v in (DEFAULTS if stage == 251 else COMMON).items():
        o = OFF_of(k)
        struct.pack_into("<f" if (k in FLOATS or k.startswith(("cscale", "cysc", "cyoff"))) else "<I", ctl, o, v)
    for i, (_, R, P) in enumerate(rmds):
        struct.pack_into("<12f", ctl, OFF["rot"] + 48 * i, *R, *P)
    m.write_bytes(CTL, bytes(ctl))
    if stage != 251:
        for i, (name, R, P) in enumerate(STAGES[stage][2]):
            write_look(m, i, name, R, P)
    set_names(m, [r[0] for r in STAGES[stage][2]])
    m.write32(CTL + 4, 1)
    m.write32(CTL, MAGIC)
    hook(m, True)
    for _ in range(40):
        time.sleep(0.1)
        if m.read32(CTL + 4) != 1:
            break
    status(m)


def status(m):
    raw = m.read_bytes(CTL, OFF["draws"] + 4)
    g = lambda k: struct.unpack_from("<I", raw, OFF[k])[0]
    f = lambda k: struct.unpack_from("<f", raw, OFF[k])[0]
    print("magic %08X state %d enable %X err %X frames %d draws %d mallocs %d kept-frees %d arena %08X (%d KB)" % (
        g("magic"), g("state"), g("enable"), g("err"), g("frames"), g("draws"), g("mallocs"), g("frees_kept"),
        g("arena_cur"), (g("arena_cur") - 0x01F70000) // 1024 if g("arena_cur") else 0))
    print("dict %08X clumps %s" % (g("dict"), " ".join("%08X" % struct.unpack_from("<I", raw, OFF["clump"] + 4 * i)[0]
                                                        for i in range(g("nrmd") if g("nrmd") <= NCL else 0))))
    print("scale %.3f yoff %.1f yaw_speed %.5f yaw %.3f follow %d" % (
        f("scale"), f("yoff"), f("yaw_speed"), f("yaw"), g("follow")))
    # per-block loader (bdrop.c 2026-11-23): after props[16]
    hm, idle, unl, lds = struct.unpack("<4I", m.read_bytes(CTL + OFF["heapmask"], 16))
    mb = struct.unpack("<10I", m.read_bytes(CTL + 0xC00, 40))
    cat = m.read_bytes(CAT + 4, 16 * NCL)
    names = [cat[16 * i:16 * i + 16].split(b"\0")[0].decode(errors="replace") for i in range(min(g("nrmd"), NCL))]
    print("heapmask %02X idle %d unloads %d loads %d | mbox want %d stage %d floor %d nroll %d retries %d | job %d"
          % (hm, idle, unl, lds, mb[1], mb[2], mb[3], mb[8], mb[9], m.read32(JOB + 4)))
    print("catalog", names, "| newlib break %08X | gridb phase %d" % (m.read32(0x0077F494), m.read32(0x01F30008)))


MEMFUNCS = 0x00960178


def unfilter_mem(m):
    """put RenderWare's own free/realloc back (the module re-installs its filter next frame); needed before the
    module code is rewritten, else the table would point into code being replaced"""
    if m.read32(CTL) != MAGIC:
        return
    of, orr = m.read32(CTL + OFF["orig_malloc"] + 4), m.read32(CTL + OFF["orig_malloc"] + 8)
    if MOD_LO <= m.read32(MEMFUNCS + 4) < MOD_HI and 0x100000 <= of < 0x600000:
        m.write32(MEMFUNCS + 4, of)
    if MOD_LO <= m.read32(MEMFUNCS + 8) < MOD_HI and 0x100000 <= orr < 0x600000:
        m.write32(MEMFUNCS + 8, orr)


def code_differs(m):
    info = json.load(open(JSON))
    code = struct.pack("<%dI" % len(info["words"]), *info["words"])
    return m.read_bytes(info["base"], len(code)) != code


def hooked(m):
    n = find_task(m)
    return n is not None and MOD_LO <= m.read32(n + 0x34) < MOD_HI


# Tartarus guardian (mini-boss) floors: no backdrop, the plain dark sky suits a boss floor (user, 2026-11-13).
# Same list as pturn.c GUARDIANS / the respective notes file (field script f051 tartaros_battle_check).
GUARDIAN_FLOORS = {5, 10, 14, 25, 36, 47, 59, 72, 85, 98, 110, 122, 135, 146, 160, 171, 180, 190, 201, 211,
                   220, 228, 236, 244, 252}


def keep(m, active, field=None, log=print, floor=None):
    """called by the fpcam keeper every ~0.5 s. active = fpcam installed on a Tartarus floor. floor = Tartarus
    floor number (fpcam.tartarus_floor); guardian floors keep no backdrop."""
    if active and floor in GUARDIAN_FLOORS:
        active = False
    if not active:
        if hooked(m):
            hook(m, False)
            log("backdrop unhooked")
        return
    stage = FIELD_STAGE.get(field)
    if stage is None:
        if hooked(m):
            hook(m, False)
        return
    st = m.read32(CTL + 4) if m.read32(CTL) == MAGIC else 0
    if st == 2:
        if code_differs(m):
            hook(m, False); unfilter_mem(m); time.sleep(0.2)
            info = json.load(open(JSON))
            m.code_write(info["base"], struct.pack("<%dI" % len(info["words"]), *info["words"]))
            log("backdrop module swapped")
        if job_busy(m):
            return                                  # the EE is reading files for an append
        if m.read32(JOB) == JOB_MAGIC and m.read32(JOB + 4) == 5:
            if hooked(m):
                hook(m, False)
                log("backdrop: EE file job FAILED (request / 30 s timeout): off until a reboot / state load")
            return
        names = loaded_names(m)
        prim = [r[0] for r in STAGES[stage][2]]
        own = names[:len(prim)] == prim                 # this stage was the boot load: its EXTRA batches append
        missing = [n for n in STAGE_SET[stage] if n not in names]
        if missing and not own and not all(own_dict(n) for n in missing):
            if hooked(m):
                hook(m, False)
                log("backdrop: stage %d needs %s (not appendable here): off until a reboot / state load" % (
                    stage, ", ".join(missing)))
            return
        if not hooked(m):
            hook(m, True)
        if code_differs(m):
            return
        if own and append_next(m, stage, log):
            return
        if missing:
            append_names(m, missing, log)
            return
        for n in DRAW[stage]:                       # LOOK edits reach slots appended by older runs / savestates
            if n in LOOK:
                k = names.index(n)
                for key, v in LOOK[n].items():
                    want = struct.pack("<f", v) if key in ("cscale", "cysc", "cyoff") else struct.pack("<I", int(v))
                    if m.read_bytes(CTL + OFF[key] + 4 * k, 4) != want:
                        m.write_bytes(CTL + OFF[key] + 4 * k, want)
        mask = sum(1 << names.index(n) for n in DRAW[stage])
        if m.read32(CTL + OFF["enable"]) != mask:
            m.write32(CTL + OFF["enable"], mask)
            log("backdrop: stage %d drawn (enable %X)" % (stage, mask))
        seed = floor if floor else 0
        if POOL.get(stage):
            if m.read32(CTL + OFF["seed"]) != seed or m.read32(CTL + OFF["nprops"]) == 0:
                if roll_props(m, stage, seed):
                    log("backdrop props rolled for floor %s" % floor)
        elif m.read32(CTL + OFF["nprops"]):
            m.write32(CTL + OFF["nprops"], 0)
    elif st == 4:
        if not hooked(m):
            hook(m, True)
    elif st == 3:
        pass                                        # failed (err field); a reload needs a state load / reboot
    elif st == 1:
        if not hooked(m):
            hook(m, True)
    else:
        f0 = m.read32(0x007B2638); time.sleep(0.25)
        if m.read32(0x007B2638) - f0 < 4:
            return                                  # not running (state load in progress)
        load(m, stage)
        log("backdrop stage %d loaded" % stage)


def main():
    m = connect()
    act = sys.argv[1] if len(sys.argv) > 1 else "status"
    if act == "load":
        load(m, int(sys.argv[2]) if len(sys.argv) > 2 else 251)
    elif act == "status":
        status(m)
    elif act == "set":
        for k, v in zip(sys.argv[2::2], sys.argv[3::2]):
            wctl(m, k, v)
        status(m)
    elif act == "swap":                       # new module build on a loaded game (objects stay)
        info = json.load(open(JSON))
        hook(m, False)
        unfilter_mem(m)
        time.sleep(0.2)
        m.code_write(info["base"], struct.pack("<%dI" % len(info["words"]), *info["words"]))
        hook(m, True)
    elif act == "hook":
        hook(m, True)
    elif act == "unhook":
        hook(m, False)


if __name__ == "__main__":
    main()
