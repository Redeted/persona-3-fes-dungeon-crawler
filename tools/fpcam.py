"""First-person Tartarus for P3 FES: dev keeper and live tools for the fpcam module.

  python fpcam.py install      write fpcam/fpcam.bin, hook the field camera, hide the player model
  python fpcam.py uninstall    restore the camera callback and the player's render callbacks
  python fpcam.py status
  python fpcam.py set NAME VALUE   live tuning: eye_h, pitch (deg), fov (vertical deg), fwd, near, enable
  python fpcam.py keep [NPZ CELL OX OZ]   background: re-install after map/state loads (+ grid)
  python fpcam.py grid NPZ [CELL OX OZ]   grid movement from walkmap.py output; nogrid = off
  python fpcam.py press BTN[+BTN] N | stick DIR N   inject input for N pad reads (testing)

How it hooks (no game code is patched):
  RwCamera+0x18 is the camera's beginUpdate callback. It is replaced by fp_begin (fpcam.c), which
  sets the camera frame to the player's eye and then calls the original. The player's own atomics
  get fp_norender as render callback (RpAtomic+0x48). The field camera is found through the
  draw-camera pointer *0x00960070 (perspective camera).
"""
import json, math, os, struct, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect  # noqa: E402
import emu  # noqa: E402
import party  # noqa: E402
import combat  # noqa: E402
import notired  # noqa: E402
import pturn  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
JSON = os.path.join(ROOT, "fpcam", "fpcam.json")
CURCAM = 0x00960070
FLD_MGR_PTR = 0x007CD540
CFG_FIELDS = ["enable", "orig_begin", "eye_h", "sin_p", "cos_p", "fwd", "vw_x", "vw_y", "near_clip",
              "frames", "last_model", "inj_mask", "inj_stick", "inj_frames", "pad_reads",
              "grid_on", "step_frames", "turn_frames", "cooldown", "turn_repeat", "exit_frames",
              "ctl_node", "ctl_seen", "x_block", "shadows_off", "ally_scale", "orig_end", "reach",
              "enc_on", "enc_div", "enc_cool", "gate_ee", "gate_state", "gate_off", "gate_field",
              "hook_cam", "nr_pass", "gb_on", "gb_budget", "gb_budget_live", "bd_ee", "far_clip",
              "hand_moon", "hand_pct", "hand_rec", "hand_orig", "hand_count",
              "red_moon", "red_pct", "red_count"]
CFG_FMT = "<II7fII4I10IfIf3I4I2I4If5I3I"
# --ee-gate (release route A, 2026-11-18): fpcam.c gate_tick decides (pad hook stays installed everywhere; the EE
# switches the swing / battle start type / full party words and the task hooks). Camera, render callbacks, HUD
# init, minimap, grid and bdrop are still the keeper's.
EE_GATE = "--ee-gate" in sys.argv
if EE_GATE:
    sys.argv.remove("--ee-gate")
# --ee-grid (release step 5, 2026-11-18): fpcam.c gridb.c builds every floor's grid on the EE (cfg gb_on = 1); the
# keeper builds none. Without it the keeper writes gb_on = 0 and builds the grids itself (walkmap.py + grid_upload).
EE_GRID = "--ee-grid" in sys.argv
if EE_GRID:
    sys.argv.remove("--ee-grid")
# --ee-bdrop (release step 4, 2026-11-18): fpcam.c bd_tick + bdrop.c stage_tick load / append / draw the backdrop
# (cfg bd_ee = 1); the keeper only writes the bdrop module code. Without it: tools/bdrop.py keep, bd_ee = 0.
EE_BDROP = "--ee-bdrop" in sys.argv
if EE_BDROP:
    sys.argv.remove("--ee-bdrop")
GRID_MAGIC = 0x32495247          # 'GRI2' (u16 flags + map signature)


def map_sig(m):
    """Same hash as fpcam.c map_sig(): category-10 objects (doors/exits) of the loaded map."""
    mgr = m.read32(FLD_MGR_PTR)
    tbl = m.read32(mgr + 8) if ok(mgr) else 0
    h, n = 0x811C9DC5, 0
    for cat in (10, 12):
        o = m.read32(tbl + cat * 4) if ok(tbl) else 0
        k = 0
        while ok(o) and k < 64:
            oid = m.read32(o)
            if (oid & 0xFF00) != 0x2B00:           # chest/check points (0x2Bxx): removed when opened (2026-11-07)
                x, z = struct.unpack("<f", m.read_bytes(o + 4, 4))[0], struct.unpack("<f", m.read_bytes(o + 0xC, 4))[0]
                for v in (oid, int(x), int(z)):
                    h = ((h ^ (v & 0xFFFFFFFF)) * 0x01000193) & 0xFFFFFFFF
                n += 1
            o = m.read32(o + 0xF8); k += 1
    return h ^ n
GRID_ADDR, GMAX = 0x01F14000, 64
HGT_ADDR, HGT_MAGIC, HNONE = 0x01F18000, 0x31544748, -32768   # floor heights (fpcam.c Heights)
CHPT_ADDR, CHPT_MAGIC, CHPT_MAX = 0x01F17800, 0x54504843, 16  # 'CHPT' chest-quad points x z stand-off fx fz (fpcam.c ChestPts)
OFS_ADDR, OFS_MAGIC, OFS_MAX = 0x01F16800, 0x3153464F, 64     # 'OFS1' stand-point offsets {s16 i, j; f32 dx, dz} (fpcam.c CellOfs)
GRID_VER = 25     # 25 = pits from 400 (Cocytus 445) + edge walls: centre lane or a lane +-60 beside it clear (Abyss 44 diagonal stepped block on a cell corner); 24 = category-16 interact cells need geometry at the object (empty random chest spots, Tziah 162F); 23 = Abyss pits (guided exits into a square corner quad); 22 = straight stairs short side < 250 if oblong (Harabah 171F 303 x 223); 21 = raised areas up to 260 (Adamah ramp platform 240); 20 = straight stairs long side > 250 (Harabah 297 x 191); 19 = straight raised stairs strips (Harabah spiral stairs); 18 = step edges up to 48 high (Harabah stepped platform); 17 = stand-point offsets for cells with a room corner on the centre (Tziah 142F); 16 = Terminal quads need a non-chest category-3 model (Yabbashah 110F emptied chest spot); 15 ="_red0" glow sheets skipped like "light" (Yabbashah f023_red01); 14 =stairs strips with a short side >= 90 (Yabbashah 495 x 112); 13 =ramp-hole neighbours may differ by up to 50 (riser split in two); 12 = walkmap fills 1-pixel ramp holes (Arqa stairs) + skips backdrop clumps; 11 = off-centre chest quads -> CHPT table + edge blocked; 10 = chest quads found by their item_box model (+0x150 was noise); 9 = chest check quads (+0x150 == 4) are interact cells; 8 = Terminal cells (0x1000, blocked, Cross from the next cell); 7 =only stairs-shaped diagonal triggers; 6 = stairs footprint (cells beside the strip blocked); 5 = guided exits to diagonal triggers (0x800, Tartarus stairs); 4 = interact cells (0x400); 3 = height-aware walkmap (small stairs, raised platforms); header word 7: 1 = walkmap skips weapon clumps; 2 = walkmap sig-checked (no mixed-state grids)
PAD_HOOK, PAD_ORIG = 0x001033F0, 0x0C144678          # jal scePadRead in the game's pad update
# field control (0x001E0AF8..): action pressed and player not busy (0x001D5C00 getter) -> 0x001D6270(.., 10, -1) =
# attack swing. 'bnez v0' -> 'b': the action button never swings; chests/talk are handled elsewhere.
NOSWING_ADDR, NOSWING_ORIG, NOSWING_PATCH = 0x001E0B1C, 0x14400009, 0x10000009
# WRONG LEAD (2026-11-07), kept only to undo it: 0x001CF940 is the field Shadow SPAWN (slot +0x18C = Shadow kind:
# 1 normal, 2 strong?, 3 rare?, 4 Reaper via 0x001CFC50), not the battle advantage. Never apply this patch.
NORMAL_ADDR, NORMAL_ORIG, NORMAL_PATCH = 0x001CFA44, 0x00131402, 0x34020001
# Battle start type (verified 2026-11-07, see the respective notes file): 0x002D50C0 returns 0 normal / 1 player
# advantage / 2 enemy advantage (touch = rand(100) vs a stat ratio; flag 0x1319 or the Reaper = enemy advantage);
# 0x0029B504 stores it at battle object +0x1A. Patched `sh v0` -> `sh zero`: every battle starts normal (user rule).
# Lives across battles (the keeper's battle-time uninstall keeps it); removed off Tartarus / outside the Dark Hour.
BTLTYPE_ADDR, BTLTYPE_ORIG, BTLTYPE_PATCH = 0x0029B504, 0xA462001A, 0xA460001A
# Full party (2026-11-13): the encounter block builder 0x001C7830 puts an ally in the battle only if it is within
# 2000.0 of the hero (0x001C7A30 c.lt.s); farther allies go on the 'absent' list (+0x1C) and the hero fights alone.
# `bc1f` -> nop: every ally the game would allow (alive, not split off) starts the battle. Same lifecycle as BTLTYPE.
FULLPARTY_ADDR, FULLPARTY_ORIG, FULLPARTY_PATCH = 0x001C7A34, 0x45000012, 0x00000000
# No random party split (2026-11-21): new-floor roll 0x001BF340's split result `li v0,4` -> `li v0,0` (normal floor).
# The EE gate keeps it for the whole Dark Hour (fpcam.c NOSPLIT_*); without --ee-gate it follows BTLTYPE.
NOSPLIT_ADDR, NOSPLIT_ORIG, NOSPLIT_PATCH = 0x001BF528, 0x24020004, 0x24020000
BATTLE_FIELDS_MIN = 200          # field major during a battle = the battle stage (221, 251, ...)
# buttons, game layout (active-high): high byte = ~raw[2], low byte = ~raw[3]
BUTTONS = {"select": 0x0100, "l3": 0x0200, "r3": 0x0400, "start": 0x0800, "up": 0x1000, "right": 0x2000,
           "down": 0x4000, "left": 0x8000, "l2": 0x01, "r2": 0x02, "l1": 0x04, "r1": 0x08,
           "triangle": 0x10, "circle": 0x20, "cross": 0x40, "square": 0x80}
OFF = {n: 4 * i for i, n in enumerate(CFG_FIELDS)}
STATE = os.path.join(ROOT, "build", "fpcam_state.json")   # original callbacks (to uninstall)


def ok(p):
    return 0x00100000 <= p < 0x02000000 and not p & 3


MOD_LO, MOD_HI = 0x01F00000, 0x01F14000          # fpcam code + cfg, any build: 0x01F00000-0x01F10000 since
                                                  # 2026-11-09, 0x01F10000-0x01F14000 before (old savestates)
RW_DEFAULT_RENDER = 0x00490860                    # RpAtomic default render callback
AFX_HEAD = 0x007CE2CC                             # "after effect render" list (weapon trails), next +0x1C


def ours(p):
    return MOD_LO <= p < MOD_HI


def fp_hooked(m):
    """pad site jumps into the fpcam module (any build); padinj's stub (0x01FE0000) is left alone"""
    w = m.read32(PAD_HOOK)
    return w >> 26 == 3 and ours((w & 0x3FFFFFF) << 2)


def code_stale(m, info):
    """True when the module in RAM is another build than fpcam.json (e.g. after a savestate load)."""
    n = (info["symbols"]["cfg"] - info["base"]) // 4        # code + rodata only (cfg changes at run time)
    data = struct.pack("<%dI" % n, *info["words"][:n])
    return m.read_bytes(info["base"], len(data)) != data


def load():
    return json.load(open(JSON))


def find_camera(m, tries=400):
    for _ in range(tries):
        c = m.read32(CURCAM)
        if ok(c) and m.read32(c + 0x14) in (1, 2) and ok(m.read32(c + 4)) and m.read32(c + 0x14) == 1:
            return c
        time.sleep(0.002)
    # fpcam already installed: the camera keeps perspective, but double-check by callback
    return None


def clump_atomics(m, clump):
    if not ok(clump) or m.read_bytes(clump, 1)[0] != 2:
        return []
    head = clump + 8
    link = m.read32(head)
    out = []
    while ok(link) and link != head and len(out) < 64:
        out.append(link - 0x40)
        link = m.read32(link)
    return out


def weapon_clump(m, model):
    """A character's weapon is its own model + clump (own frame tree, posed from the hand bone):
    model +0x3B8 -> weapon model, +0xDC -> clump (verified Thebel 2F 2026-11-06 for the hero and both
    allies; the hero's sword is a 1-atomic clump)."""
    w = m.read32(model + 0x3B8)
    c = m.read32(w + 0xDC) if ok(w) else 0
    return c if clump_atomics(m, c) else 0


DAY_ADDR = 0x0083679C            # u16 days since 4/5 (4/7 = 2, 4/18 = 13, 4/20 = 15; checked on 6 savestates)
TUTORIAL_DAYS = ()               # days keeping field Shadows (unused: 4/20 is fully vanilla now)
TOD_DARK_HOUR = 8                # u16 after the day (0x0083679E): 1 Early Morning, 2 Morning, 5 After School, 8 Dark Hour
FIELD_ADDR = 0x0086AFC0          # u16 major, u16 minor of the current field (32/2 Tartarus 1F Entrance, 21/18 Thebel 2F,
                                 # 6/3 classroom 2-F, 6/1 school lobby; verified on 8 savestates + live)
TARTARUS_FIELDS = range(21, 27)  # dungeon floors: 21 = Thebel (verified); 22-26 assumed for the later blocks (unverified)
VANILLA_DAYS = (15,)             # 4/20: first Tartarus night (tutorial prompts need Cross, Shadows, etc.): no fpcam
VANILLA_FIELDS = {(b, n) for b in range(21, 27) for n in range(50, 100)}   # fixed dead-end floors = minor >= 50
                                 # (Thebel 16F (21, 50), Yabbashah 89F (23, 50) + 114F (23, 51), 2026-11-24; same as
                                 # fpcam.c gate_tick; random + guardian floors are minor 18): no fpcam.
                                 # (21, 50) = Thebel 16F (script f021_050_init, live 2026-11-13). Add later blocks' ends
                                 # as they are reached (keeper logs "field X/Y" on every floor's removal line)


def tutorial_shadows(m, info):
    """Tutorial night: Shadows stay on the map (no parking). Ones parked by an older state are put back on a
    walkable grid cell 3+ cells from the player (their spawn points are lost once parked)."""
    day = struct.unpack("<H", m.read_bytes(DAY_ADDR, 2))[0]
    want = 0 if day in TUTORIAL_DAYS else 1
    if m.read32(info["symbols"]["cfg"] + OFF["shadows_off"]) != want:
        wcfg(m, info, "shadows_off", want)
        print(time.strftime("%H:%M:%S"), "day %d: shadows %s" % (day, "kept" if not want else "parked"), flush=True)
    if want or m.read32(GRID_ADDR) != GRID_MAGIC:
        return
    nx, nz, ox, oz, cell = struct.unpack("<ii3f", m.read_bytes(GRID_ADDR + 4, 20))
    if not (0 < nx <= GMAX and 0 < nz <= GMAX): return
    fl = struct.unpack("<%dH" % (nx * nz), m.read_bytes(GRID_ADDR + 32, 2 * nx * nz))
    hero = player_atomics(m)[0]
    if not hero: return
    hx, hy, hz = struct.unpack("<3f", m.read_bytes(hero + 0x30, 12))
    mgr = m.read32(FLD_MGR_PTR); o = m.read32(m.read32(mgr + 8) + 4); k = 0
    cells = sorted(((abs(i - (hx - ox) / cell) + abs(j - (hz - oz) / cell), i, j)
                    for j in range(nz) for i in range(nx) if fl[j * nx + i] & 1), key=lambda t: t[0])
    cells = [c for c in cells if c[0] >= 2]          # 3 cells (2400) was too far: their AI stayed asleep
    used = 0
    while ok(o) and k < 64:
        oid = m.read32(o); md = m.read32(o + 0x128)
        if oid >> 10 == 1 and 0x60 <= (oid & 0x3FF) < 0x100 and ok(md) and used < len(cells):
            x, z = struct.unpack("<f", m.read_bytes(md + 0x30, 4))[0], struct.unpack("<f", m.read_bytes(md + 0x38, 4))[0]
            if x > 50000 and z > 50000:                  # parked by fpcam
                _, i, j = cells[min(used * 3, len(cells) - 1)]; used += 1
                m.write_bytes(md + 0x30, struct.pack("<3f", ox + cell * i, hy, oz + cell * j))
                print(time.strftime("%H:%M:%S"), "shadow %03X back at cell %d,%d" % (oid, i, j), flush=True)
        o = m.read32(o + 0xF8); k += 1


def field_player(m):
    """True when the field player object (id 0x400) heads category 1 (not in a battle)."""
    mgr = m.read32(FLD_MGR_PTR)
    tbl = m.read32(mgr + 8) if ok(mgr) else 0
    o = m.read32(tbl + 4) if ok(tbl) else 0
    return ok(o) and m.read32(o) == 0x400


def afx_atomics(m):
    """Atomics of the after-effect list (weapon trails; fpcam.c hide_trails hides the hero's)."""
    out, n, k = [], m.read32(AFX_HEAD), 0
    while ok(n) and k < 64:
        a = m.read32(n + 0x70)
        if ok(a) and m.read_bytes(a, 1)[0] == 1: out.append(a)
        n = m.read32(n + 0x1C); k += 1
    return out


def ally_atomics(m):
    """Body + weapon atomics of the party members other than the protagonist (ids 0x401-0x40F)."""
    mgr = m.read32(FLD_MGR_PTR)
    tbl = m.read32(mgr + 8) if ok(mgr) else 0
    o = m.read32(tbl + 4) if ok(tbl) else 0
    out, n = [], 0
    while ok(o) and n < 32:
        oid = m.read32(o)
        if oid >> 10 == 1 and 0 < (oid & 0x3FF) < 0x10:
            md = m.read32(o + 0x128)
            if ok(md):
                out += clump_atomics(m, m.read32(md + 0xDC)) + clump_atomics(m, weapon_clump(m, md))
        o = m.read32(o + 0xF8); n += 1
    return out


def party_atomics(m):
    """Atomics of the player and party members (category 1, ids 0x400-0x40F; Shadows are 0x46x)."""
    mgr = m.read32(FLD_MGR_PTR)
    tbl = m.read32(mgr + 8) if ok(mgr) else 0
    o = m.read32(tbl + 4) if ok(tbl) else 0
    out, n = [], 0
    while ok(o) and n < 32:
        oid = m.read32(o)
        if oid >> 10 == 1 and (oid & 0x3FF) == 0:      # protagonist only (allies stay visible)
            model = m.read32(o + 0x128)
            if ok(model):
                out += clump_atomics(m, m.read32(model + 0xDC))
                out += clump_atomics(m, weapon_clump(m, model))   # his sword (idle swing showed it)
        o = m.read32(o + 0xF8); n += 1
    return out


def player_atomics(m):
    mgr = m.read32(FLD_MGR_PTR)
    tbl = m.read32(mgr + 8) if ok(mgr) else 0
    obj = m.read32(tbl + 4) if ok(tbl) else 0
    if not ok(obj) or m.read32(obj) >> 10 != 1:
        return None, []
    model = m.read32(obj + 0x128)
    clump = m.read32(model + 0xDC) if ok(model) else 0
    if not ok(clump) or m.read_bytes(clump, 1)[0] != 2:
        return model, []
    head = clump + 8
    link = m.read32(head)
    out = []
    while ok(link) and link != head and len(out) < 64:
        out.append(link - 0x40)
        link = m.read32(link)
    return model, out


def wcfg(m, info, name, val):
    a = info["symbols"]["cfg"] + OFF[name]
    if isinstance(val, float):
        m.write_bytes(a, struct.pack("<f", val))
    else:
        m.write32(a, val)


_froot = [0]


def field_id(m):
    """(major, minor) of the current field. FIELD_ADDR is 0 after a Tartarus stairs change (2026-11-07, 2F -> 3F
    stayed 0/0 in free roam): then the "field root" task's data +0x10 (21 on Thebel 3F) gives the major, +0x12 the minor."""
    fmaj, fmin = struct.unpack("<HH", m.read_bytes(FIELD_ADDR, 4))
    if fmaj:
        return fmaj, fmin
    r = _froot[0]
    if not (ok(r) and m.read_bytes(r, 11) == b"field root\x00"):
        r, n, k = 0, m.read32(0x007CE07C), 0
        while ok(n) and k < 400:
            if m.read_bytes(n, 11) == b"field root\x00":
                r = n; break
            n = m.read32(n + 0x40); k += 1
        _froot[0] = r
    if not r:
        return 0, 0
    d = m.read32(r + 0x3C)
    return struct.unpack("<HH", m.read_bytes(d + 0x10, 4)) if ok(d) else (0, 0)   # +0x12 = minor (50 on Thebel 16F)


def chest_key(m):
    """closed fixed-floor chests on the loaded map (keeper grid cache key part)"""
    try:
        return tuple(sorted((round(x), round(z)) for x, z, _, _ in chest_models(m, m.read32(m.read32(FLD_MGR_PTR) + 8))))
    except Exception:
        return None


def chest_front(chests, x, z):
    """front (fx, fz) of the chest model at (x, z), (0, 0) if unknown"""
    for cx, cz, fx, fz in chests:
        if abs(cx - x) < 150 and abs(cz - z) < 150: return (fx, fz)
    return (0.0, 0.0)


def chest_models(m, tbl):
    """(x, z, fx, fz) of category-3 field models whose first texture starts with 'item_box' (fixed-floor chests);
    (fx, fz) = model forward (+0x20) = the chest's front: the game takes the check only from that side (Thebel 14F
    0x3403, slot 6 2026-11-13: from the side nothing, from +z = forward at once)."""
    out = []
    o = m.read32(tbl + 3 * 4); k = 0
    while ok(o) and k < 64:
        k += 1
        md = m.read32(o + 0x128); shown = m.read32(o + 0x28); o = m.read32(o + 0xF8)
        if shown == 0:
            continue                    # opened chest: object +0x28 2 -> 0, the model stays loaded (14F, slot 6)
        try:
            cl = m.read32(md + 0xDC); l = m.read32(cl + 8); g = m.read32(l - 0x40 + 0x18)
            tx = m.read32(m.read32(m.read32(g + 0x20)))
            if not all(ok(a) for a in (md, cl, l, g, tx)): continue
            if m.read_bytes(tx + 0x10, 8) == b"item_box":
                x, _, z = struct.unpack("<3f", m.read_bytes(md + 0x30, 12))
                fx, _, fz = struct.unpack("<3f", m.read_bytes(md + 0x20, 12))
                n = math.hypot(fx, fz)
                out.append((x, z, fx / n, fz / n) if n > 0.1 else (x, z, 0.0, 0.0))
        except Exception:
            continue
    return out


def other_models(m, tbl):
    """(x, z) of category-3 field models that are not item_box chests (Terminals), shown or not (gridb.c gb_chests)."""
    out = []
    o = m.read32(tbl + 3 * 4); k = 0
    while ok(o) and k < 64 and len(out) < 16:
        k += 1
        md = m.read32(o + 0x128); o = m.read32(o + 0xF8)
        if not ok(md):
            continue
        isbox = False
        try:
            cl = m.read32(md + 0xDC); l = m.read32(cl + 8) if ok(cl) else 0
            g = m.read32(l - 0x40 + 0x18) if ok(l) else 0
            m0 = m.read32(g + 0x20) if ok(g) else 0
            t0 = m.read32(m.read32(m0)) if ok(m0) and ok(m.read32(m0)) else 0
            if ok(t0):
                b = m.read_bytes(t0 + 0x10, 6)
                isbox = b[0:1] == b"i" and b[4:6] == b"_b"
        except Exception:
            pass
        if not isbox:
            x, _, z = struct.unpack("<3f", m.read_bytes(md + 0x30, 12))
            out.append((x, z))
    return out


def patch_word(m, addr, want, new):
    """Rewrite one game-code word only while the VM is paused. A live write from the DebugServer thread raced the
    EE recompiler at a battle start and PCSX2 died ("[EE] Impossible block clearing failure", 2026-11-07)."""
    if m.read32(addr) != want:
        return False
    was = m.pause_sync()
    try:
        m.write32(addr, new)
    finally:
        if not was:
            m.resume()
    return True


HOOKED_CAMS = set()        # cameras this process saw hooked (install), for uninstall


def _cam_hooked(m, c):
    return ok(c) and m.read32(c + 0x14) in (1, 2) and (ours(m.read32(c + 0x18)) or ours(m.read32(c + 0x1C)))


def hooked_cams(m, st=None, scan=True):
    """Every camera whose beginUpdate/endUpdate is still ours. find_camera() alone missed it when the player chose
    "Back to title" in the Tartarus menu (CURCAM = 0 there): the game kept that camera, the title scene ran
    fp_begin, recursed and the stack overran the module (slot 1, 2026-11-13, crash right after the credits).
    Candidates: state file, this process's installs, CURCAM (no +0x14 test), else a heap scan for fp_begin/fp_end."""
    st = st or {}
    cand = set(HOOKED_CAMS) | {m.read32(CURCAM), m.read32(0x007CE0C0)} | ({st["cam"]} if st.get("cam") else set())
    # 0x007CE0C0 = gp-0x4C30, the field camera (0x00198590); fpcam.c ee_install hooks that one (2026-11-18)
    c = find_camera(m, 20)
    if c: cand.add(c)
    cams = {c for c in cand if _cam_hooked(m, c)}
    if not cams and scan:
        info = load()
        fb, fe = info["symbols"]["fp_begin"], info["symbols"]["fp_end"]
        CH = 0x40000
        for a in range(0x00800000, 0x01F00000, CH):
            w = struct.unpack("<%dI" % (CH // 4), m.read_bytes(a, CH))
            for i, v in enumerate(w):
                if v in (fb, fe) or (ours(v) and i + 1 < len(w) and ours(w[i + 1])):
                    for c in (a + i * 4 - 0x18, a + i * 4 - 0x1C):
                        if _cam_hooked(m, c) and ok(m.read32(c + 4)):
                            cams.add(c)
    return cams


def install(m, quiet=False, tries=400):
    info = load()
    hud_init(m)
    cam = find_camera(m, tries)
    if cam is None:
        if not quiet: print("no perspective field camera found (in a menu/event?)")
        return False
    fp_begin, norender = info["symbols"]["fp_begin"], info["symbols"]["fp_norender"]
    cur = m.read32(cam + 0x18)
    st = json.load(open(STATE)) if os.path.exists(STATE) else {}
    HOOKED_CAMS.add(cam)
    if cur == fp_begin and st.get("cam") != cam:   # hooked by a savestate: remember it for uninstall
        st["cam"] = cam
        json.dump(st, open(STATE, "w"))
    if cur != fp_begin:
        if not (0x00100000 <= cur < 0x00600000) or cur & 3:   # an old build's hook / garbage: not the game's
            cur = 0x0049AC90
        st["cam"], st["orig_begin"] = cam, cur
        # the game never rewrites the camera frame's local matrix (it moves the parent rig):
        # keep it so uninstall can restore the follow camera
        st["cam_local"] = m.read_bytes(m.read32(cam + 4) + 0x10, 0x40).hex()
        was = m.pause_sync()
        data = struct.pack("<%dI" % len(info["words"]), *info["words"])
        # code first (keep our orig_begin if the module is already live)
        m.write_bytes(info["base"], data)
        wcfg(m, info, "orig_begin", cur)
        cur_end = m.read32(cam + 0x1C)
        if not (0x00100000 <= cur_end < 0x00600000) or cur_end & 3:
            cur_end = 0x004A9BE0
        if cur_end != info["symbols"]["fp_end"]:
            st["orig_end"] = cur_end
            wcfg(m, info, "orig_end", cur_end)
        m.write32(cam + 0x18, fp_begin)
        m.write32(cam + 0x1C, info["symbols"]["fp_end"])
        if not was: m.resume()
    wcfg(m, info, "gate_ee", 1 if EE_GATE else 0)
    patch_word(m, PAD_HOOK, PAD_ORIG, (3 << 26) | (info["symbols"]["fp_padread"] >> 2))
    if not EE_GATE:
        patch_word(m, NOSWING_ADDR, NOSWING_ORIG, NOSWING_PATCH)
        patch_word(m, BTLTYPE_ADDR, BTLTYPE_ORIG, BTLTYPE_PATCH)
        patch_word(m, FULLPARTY_ADDR, FULLPARTY_ORIG, FULLPARTY_PATCH)
        patch_word(m, NOSPLIT_ADDR, NOSPLIT_ORIG, NOSPLIT_PATCH)
    if m.read32(NOSWING_ADDR) == NOSWING_PATCH and m.read32(info["symbols"]["cfg"] + OFF["x_block"]):
        wcfg(m, info, "x_block", 0)            # Cross goes to the game: chests, checks; it can no longer swing
    model, _ = player_atomics(m)
    for a in ally_atomics(m):                    # allies stay visible (states from older builds hid Yukari's bow)
        if ours(m.read32(a + 0x48)):
            m.write32(a + 0x48, RW_DEFAULT_RENDER)
    atoms = party_atomics(m)
    hidden = st.get("atoms", {})
    for a in atoms:
        cb = m.read32(a + 0x48)
        if ours(cb):                           # hidden already (savestate): still record it, else the battle
            hidden.setdefault(str(a), RW_DEFAULT_RENDER)   # uninstall can miss it (hero invisible, slot 5)
        if cb != norender:
            if not ours(cb): hidden[str(a)] = cb
            m.write32(a + 0x48, norender)
    st["atoms"] = hidden
    json.dump(st, open(STATE, "w"))
    if not quiet:
        print("installed on camera %08X (orig beginUpdate %08X), player model %08X, %d atomics hidden" % (
            cam, st.get("orig_begin", 0), model or 0, len(atoms)))
    return True


TASK_ORIG = {b"player pad proc\x00": 0x001E05B0,     # fpcam.c hook_ctl
             b"draw character m": 0x0019E330,      # fpcam.c hook_chardraw (allies drawn further away)
             b"etc Draw" + bytes(8): 0x00198F90,   # fpcam.c hook_hud (moon panel, DIR, compass)
             b"H_DayPartsDraw\x00\x00": 0x00183410}   # fpcam.c hook_hud (top right day panel hidden)

# ---- HUD (fpcam.c "HUD", 2026-11-13): moon panel + DIR + compass, minimap moved to the top right ----
HUD_ADDR, HUD_MAGIC = 0x01F17C00, 0x31445548
HUD_OFF = {"etc_node": 0x30, "day_node": 0x34, "smap_node": 0x38, "mask_node": 0x3C, "bx": 0x40, "by": 0x44,
           "draws": 0x48, "phase": 0x4C, "col_text": 0x70, "col_dir": 0x74, "tscale": 0x78, "tbig": 0x7C,
           "tsize": 0x80, "dirmap": 0x84, "magic": 0x88, "t0v": 0x8C, "fontv": 0x90}
HUD_FLOATS = {"bx", "by", "tscale", "tbig"}
HUD_DEFAULTS = {"bx": 448.0, "by": 52.0}          # minimap base: octagon (base-25..base+151, base-24..base+148)
MINIMAP_HOME = (32.0, 251.0)                      # game's own base (globals 0x007CC2A0/B0/B8)
MOON_STEPS_ADDR = 0x01F17000 + 4 + 6 * 4          # ally scratch pad[6] (fpcam.c MOON_STEPS)


def hud_set(m, key, val):
    a = HUD_ADDR + HUD_OFF[key]
    if key in HUD_FLOATS:
        m.write_bytes(a, struct.pack("<f", float(val)))
    else:
        m.write32(a, int(val, 0) if isinstance(val, str) else int(val))


def hud_init(m):
    """HUD block for fpcam.c (hook_hud only hooks with the magic set). Keeps tuned values once set."""
    if m.read32(HUD_ADDR + HUD_OFF["magic"]) == HUD_MAGIC:
        return
    m.write_bytes(HUD_ADDR, bytes(0xA0))
    for k, v in HUD_DEFAULTS.items():
        hud_set(m, k, v)
    m.write32(HUD_ADDR + HUD_OFF["magic"], HUD_MAGIC)


def minimap_home(m):
    """put the minimap back where the game had it (fpcam.c hud_minimap moved it)"""
    bx, by = MINIMAP_HOME
    for a in (0x007CC2A0, 0x007CC2B0, 0x007CC2B8):
        m.write_bytes(a, struct.pack("<2f", bx, by))
    n, k = m.read32(0x007CE07C), 0
    spr = m.read32(0x007CE6E4)
    while ok(n) and k < 512:
        name = m.read_bytes(n, 16)
        d = m.read32(n + 0x3C)
        if name == b"y_smap draw proc" and ok(d):
            m.write_bytes(d + 0x85C, struct.pack("<2f", bx, by))
            for i, (ox, oy) in enumerate(((-25, -24), (63, -24), (-25, 62), (63, 62))):
                o = m.read32(d + 0x4C + 4 * i)
                if ok(o) and m.read32(o + 8) == spr and m.read32(o + 0xC) == i:
                    m.write_bytes(o + 0x10, struct.pack("<2f", bx + ox, by + oy))
        elif name == b"y_smap mask draw" and ok(d):
            m.write_bytes(d + 0x14, struct.pack("<2f", bx, by))
        n = m.read32(n + 0x40); k += 1


def restore_ctl_task(m):
    """Undo fpcam.c task hooks: every task whose function points into the module gets its original back."""
    n, k = m.read32(0x007CE07C), 0
    while ok(n) and k < 512:
        fn = m.read32(n + 0x34)
        if ours(fn):
            name = m.read_bytes(n, 16)
            orig = TASK_ORIG.get(name)
            if orig:
                m.write32(n + 0x34, orig)
                print("task %s %08X restored" % (name.split(b"\0")[0].decode(), n))
            else:
                print("task %08X %r points into the module (unknown original!)" % (n, name))
        n = m.read32(n + 0x40); k += 1


def cam_world_from_local(m, cam):
    """World (LTM, +0x50) = local (+0x10) x parent world. fp_begin wrote the LTM directly; static scenes
    (classrooms) never mark the frame dirty, so without this the view stayed at the eye after an uninstall."""
    fr = m.read32(cam + 4) if ok(cam) else 0
    if not ok(fr): return
    def mat(a):
        v = struct.unpack("<16f", m.read_bytes(a, 64))
        return [list(v[0:3]), list(v[4:7]), list(v[8:11]), list(v[12:15])]
    L = mat(fr + 0x10)
    par = m.read32(fr + 4)
    if ok(par) and m.read_bytes(par, 1)[0] == 0:
        P = mat(par + 0x50)
        W = [[sum(L[r][k] * P[k][c] for k in range(3)) + (P[3][c] if r == 3 else 0.0) for c in range(3)]
             for r in range(4)]
    else:
        W = L
    for r in range(4):
        m.write_bytes(fr + 0x50 + 16 * r, struct.pack("<3f", *W[r]))


def unhide_sweep(m):
    """Every RW atomic in RAM still carrying a module render callback gets the default back (~1 s RAM read).
    Run after an uninstall: battle models cloned or kept from the field hero stayed invisible (2026-11-07)."""
    import atomics, emu
    ram = emu.dump_ram_fast(); n = 0
    for ats in atomics.find(ram).values():
        for at in ats:
            a = at["addr"]
            if ours(struct.unpack_from("<I", ram, a + 0x48)[0]) and ours(m.read32(a + 0x48)):
                m.write32(a + 0x48, RW_DEFAULT_RENDER); n += 1
    return n


def tartarus_floor(m):
    """Current Tartarus floor: "automatic dungeon" task (name cut to 16 chars) data +4 (4 on Thebel 4F slot 4,
    5 on the 5F guardian floor slot 3, 2026-11-13; +0 = 3, block?). None when not found."""
    n, k = m.read32(0x007CE07C), 0
    while ok(n) and k < 512:
        if m.read_bytes(n, 16) == b"automatic dungeo":
            d = m.read32(n + 0x3C)
            return m.read32(d + 4) if ok(d) else None
        n = m.read32(n + 0x40); k += 1
    return None


def moon_phase(m):
    """HUD moon phase 0..15 (fpcam.c MOON_STEPS / 16) while first person runs on a Tartarus floor, else None"""
    try:
        day, tod = struct.unpack("<HH", m.read_bytes(DAY_ADDR, 4))
        f = field_id(m)
        if day in VANILLA_DAYS or tod != TOD_DARK_HOUR or f[0] not in TARTARUS_FIELDS or f in VANILLA_FIELDS:
            return None
        if m.read32(HUD_ADDR + HUD_OFF["magic"]) != HUD_MAGIC:
            return None
        return (m.read32(MOON_STEPS_ADDR) // 16) & 15
    except Exception:
        return None


def bdrop_keep(m, active, field=None):
    """battle-stage backdrop (tools/bdrop.py, module bdrop/): loaded once per game boot, drawn in first person"""
    try:
        import bdrop
        log = lambda t: print(time.strftime("%H:%M:%S"), t, flush=True)
        info = load()
        bdo = info["symbols"]["cfg"] + OFF["bd_ee"]
        if EE_BDROP:
            # release step 4 (2026-11-18): fpcam.c bd_tick + bdrop.c stage_tick drive the backdrop; the keeper only
            # installs / swaps the module code (EE driving off meanwhile: it would re-hook half-written code)
            if not fp_hooked(m) or code_stale(m, info):
                return                                      # fpcam not current yet (its swap comes first)
            if bdrop.code_differs(m):
                m.write32(bdo, 0); time.sleep(0.1)
                bdrop.hook(m, False); bdrop.unfilter_mem(m); time.sleep(0.2)
                bi = json.load(open(bdrop.JSON))
                m.code_write(bi["base"], struct.pack("<%dI" % len(bi["words"]), *bi["words"]))
                log("backdrop module written (EE-driven)")
            if m.read32(bdo) != 1:
                m.write32(bdo, 1)
            return
        if fp_hooked(m) and not code_stale(m, info) and m.read32(bdo) != 0:
            m.write32(bdo, 0)                               # keeper drives: the EE must not hook too
        if m.read32(bdrop.CTL + 0xC00) == 0x31584D42:
            m.write32(bdrop.CTL + 0xC00, 0)                 # no mailbox: bdrop.c keeper-driven behaviour
        bdrop.keep(m, active, field, log=log, floor=tartarus_floor(m) if active else None)
    except Exception as e:  # never let the backdrop stop the keeper
        print(time.strftime("%H:%M:%S"), "backdrop: %s" % e, flush=True)


def btltype_restore(m, keep_nosplit=False):
    """keep_nosplit: the Dark Hour is still on (the floor roll runs during loads, field 0/0): leave NOSPLIT"""
    if patch_word(m, BTLTYPE_ADDR, BTLTYPE_PATCH, BTLTYPE_ORIG):
        print("battle start type restored (vanilla advantage rolls)")
    if patch_word(m, FULLPARTY_ADDR, FULLPARTY_PATCH, FULLPARTY_ORIG):
        print("full-party patch restored (vanilla ally distance check)")
    if not keep_nosplit and patch_word(m, NOSPLIT_ADDR, NOSPLIT_PATCH, NOSPLIT_ORIG):
        print("no-split patch restored (vanilla new-floor party split)")


def ensure_core(m, info):
    """--ee-gate: module + pad hook installed everywhere (fpcam.c gate_tick runs every pad read). Writes the module
    only while nothing of ours is hooked (pad site retail, no camera callback into the module)."""
    if fp_hooked(m):
        return False
    if m.read32(PAD_HOOK) != PAD_ORIG or hooked_cams(m, scan=False):
        return False
    was = m.pause_sync()
    try:
        if code_stale(m, info):
            m.write_bytes(info["base"], struct.pack("<%dI" % len(info["words"]), *info["words"]))
        wcfg(m, info, "gate_ee", 1)
        m.write32(PAD_HOOK, (3 << 26) | (info["symbols"]["fp_padread"] >> 2))
    finally:
        if not was: m.resume()
    return True


def uninstall(m, keep_btltype=False, ee_gate=False, keep_nosplit=False):
    """ee_gate: leave the pad hook and the gated code words to fpcam.c (camera, callbacks, HUD, minimap only)"""
    bdrop_keep(m, False)
    if ee_gate:
        keep_btltype = True
    if not keep_btltype:
        btltype_restore(m, keep_nosplit)
    info = load()
    st = json.load(open(STATE)) if os.path.exists(STATE) else {}
    fp_begin = info["symbols"]["fp_begin"]
    cfga = info["symbols"]["cfg"]
    orig = st.get("orig_begin") or m.read32(cfga + OFF["orig_begin"])   # state file first (cfg may move)
    # must be game CODE: with no state file and a resized build, cfg + OFF read the OLD module's bytes and gave
    # 0x01027B70 (a task record) -> camera jumped into data, EE died at 0x3F80000C (slot 8, 2026-11-07)
    if not (0x00100000 <= orig < 0x00600000) or orig & 3:
        orig = 0x0049AC90                       # field camera's own beginUpdate (Thebel 2F, 2026-11-06)
    cams = hooked_cams(m, st)
    for cam in cams:
        if ok(cam) and ours(m.read32(cam + 0x18)) and ok(orig):     # any build (old savestates too)
            m.write32(cam + 0x18, orig)
            print("camera %08X restored to %08X" % (cam, orig))
        oe = st.get("orig_end", 0x004A9BE0)
        if not (0x00100000 <= oe < 0x00600000) or oe & 3:
            oe = 0x004A9BE0
        if ok(cam) and ours(m.read32(cam + 0x1C)):
            m.write32(cam + 0x1C, oe)
            print("camera %08X endUpdate restored to %08X" % (cam, oe))
    # fpcam.c saves the game's camera local matrix + lens before each override and restores them at endUpdate;
    # if a save is still pending (unhooked mid-frame), put it back now. (The old state-file copy came from
    # whatever scene was loaded at install time and broke fixed room cameras.)
    CS = 0x01F17200
    if m.read32(CS) == 0x53564143:
        cam, fr = m.read32(CS + 4), m.read32(CS + 8)
        if ok(cam) and m.read32(cam + 4) == fr:
            m.write_bytes(fr + 0x10, m.read_bytes(CS + 16, 64))
            m.write_bytes(cam + 0x60, m.read_bytes(CS + 80, 48))
            m.write32(cam + 0x14, m.read32(CS + 12))
            print("camera %08X: game's local matrix + lens restored" % cam)
        m.write32(CS, 0)
    for cam in cams | ({st["cam"]} if st.get("cam") else set()):
        cam_world_from_local(m, cam)

    # any build's no-render callback (savestates keep older builds): back to the original
    atoms = {int(a): cb for a, cb in st.get("atoms", {}).items()}
    for a in party_atomics(m) + afx_atomics(m):
        atoms.setdefault(a, RW_DEFAULT_RENDER)
    nres = 0
    for a, cb in atoms.items():
        if ours(m.read32(a + 0x48)):
            m.write32(a + 0x48, cb if not ours(cb) else RW_DEFAULT_RENDER); nres += 1
    print("render callbacks restored (%d)" % nres)
    cur = m.read32(PAD_HOOK)
    if not ee_gate:
        if fp_hooked(m) and patch_word(m, PAD_HOOK, cur, PAD_ORIG):
            print("pad hook restored")
        if patch_word(m, NOSWING_ADDR, NOSWING_PATCH, NOSWING_ORIG):
            print("attack swing restored")
    if patch_word(m, NORMAL_ADDR, NORMAL_PATCH, NORMAL_ORIG):
        print("encounter start type restored")
    m.write32(HUD_ADDR + HUD_OFF["magic"], 0)     # fpcam.c hook_hud stops re-hooking
    restore_ctl_task(m)
    try:
        minimap_home(m)
    except Exception as e:
        print("minimap restore: %s" % e)
    if os.path.exists(STATE): os.remove(STATE)


def grid_cells(g):
    """Walkable cells (flag bit 0) of a grid image (header + flags) as world (x, z) centres."""
    _, nx, nz, x0, z0, cell = struct.unpack("<Iii3f", g[:24])
    fl = struct.unpack("<%dH" % (nx * nz), g[32:32 + nx * nz * 2])
    return {(round(x0 + cell * (k % nx)), round(z0 + cell * (k // nx))) for k in range(nx * nz) if fl[k] & 1}


def grid_upload(m, info, d, cell=600.0, ox=0.0, oz=0.0, sigfile=None, dry=False):
    """Build the cell grid from walkmap arrays (dict or npz: floor wall lo res [h sig]) and upload it with the
    height and chest tables, then enable it. Called in-process by the keeper (2026-11-14) and by `grid NPZ`.
    Returns a one-line summary (prints the details)."""
    import numpy as np
    files = d.files if hasattr(d, "files") else list(d.keys())
    fl, wl, lo, res = d["floor"], d["wall"], d["lo"], float(d["res"])
    nzf, nxf = fl.shape
    hi = lo + np.array([nxf * res, 0, nzf * res])
    i0, i1 = int(np.floor((lo[0] - ox) / cell)), int(np.ceil((hi[0] - ox) / cell))
    j0, j1 = int(np.floor((lo[2] - oz) / cell)), int(np.ceil((hi[2] - oz) / cell))
    nx, nz = min(i1 - i0 + 1, GMAX), min(j1 - j0 + 1, GMAX)
    def px(x, z):
        return int((x - lo[0]) / res), int((z - lo[2]) / res)
    def area(cx, cz, h, M):
        a0, b0 = px(cx - h, cz - h); a1, b1 = px(cx + h, cz + h)
        a0, b0, a1, b1 = max(a0, 0), max(b0, 0), min(a1, nxf - 1), min(b1, nzf - 1)
        if a1 < a0 or b1 < b0: return 0.0
        return M[b0:b1 + 1, a0:a1 + 1].mean()
    hm = d["h"] if "h" in files else None        # floor height per pixel (walkmap: stairs/platforms)
    def lane_clear(x0, z0, x1, z1, off):
        dx, dz = x1 - x0, z1 - z0; n = math.hypot(dx, dz)
        ox, oz = (-dz / n * off, dx / n * off) if n > 1 else (0.0, 0.0)
        for t in np.linspace(0.3, 0.7, int(cell / res)):   # walls sit on cell edges; objects at centres don't block
            i, j = px(x0 + dx * t + ox, z0 + dz * t + oz)
            if 0 <= i < nxf and 0 <= j < nzf and wl[j, i]: return False
        return True
    def seg_clear(x0, z0, x1, z1):
        # centre lane or a lane 60 to either side (gridb.c gb_lane_clear, GRID_VER 25)
        if not any(lane_clear(x0, z0, x1, z1, o) for o in (0.0, 60.0, -60.0)): return False
        if hm is not None:                         # no ledges: stairs/ramps change ~8 per pixel, ledges jump
            prev = None
            for t in np.linspace(0, 1, int(2 * cell / res) + 1):
                i, j = px(x0 + (x1 - x0) * t, z0 + (z1 - z0) * t)
                y = hm[j, i] if 0 <= i < nxf and 0 <= j < nzf else np.nan
                if np.isfinite(y):
                    if prev is not None and abs(y - prev) > 48: return False   # 48: Harabah 165F risers 43.5
                    prev = y
        return True
    wx = lambda i: ox + cell * (i0 + i); wz = lambda j: oz + cell * (j0 + j)
    walk = np.zeros((nz, nx), bool)
    for j in range(nz):
        for i in range(nx):
            # objects standing in a cell (chests...) block it: open them from the next cell
            walk[j, i] = area(wx(i), wz(j), cell * 0.25, fl) >= 0.6 and area(wx(i), wz(j), cell * 0.15, wl) < 0.02
    # interact cells: a "check" object (category 16: chests, teleporters; position at +0x100) stands
    # here. Walkable; Cross on it makes the C side step back in front of the object and press.
    inter = np.zeros((nz, nx), bool)
    mgr = m.read32(FLD_MGR_PTR); o = m.read32(m.read32(mgr + 8) + 16 * 4); n = 0
    while ok(o) and n < 64:
        qx, _, qz = struct.unpack("<3f", m.read_bytes(o + 0x100, 12))
        qi, qj = int(round((qx - wx(0)) / cell)), int(round((qz - wz(0)) / cell))
        if 0 <= qi < nx and 0 <= qj < nz and abs(qx - wx(qi)) < cell * 0.4 and abs(qz - wz(qj)) < cell * 0.4                     and area(wx(qi), wz(qj), cell * 0.25, fl) >= 0.6                 and area(qx, qz, 40.0, wl) >= 0.05:      # empty chest spots (no mesh) are not interact cells (gridb.c)
            inter[qj, qi] = walk[qj, qi] = True
        o = m.read32(o + 0xF8); n += 1
    pm, _ = player_atomics(m)                      # never start inside a blocked cell
    if pm:
        ppx, _, ppz = struct.unpack("<3f", m.read_bytes(pm + 0x30, 12))
        pi, pj = int(round((ppx - wx(0)) / cell)), int(round((ppz - wz(0)) / cell))
        if 0 <= pi < nx and 0 <= pj < nz and area(wx(pi), wz(pj), cell * 0.25, fl) >= 0.6:
            walk[pj, pi] = True
    def floor_at(x, z):
        i, j = px(x, z)
        return 0 <= i < nxf and 0 <= j < nzf and fl[j, i]
    triggers, diag, terms = [], [], []              # category 13 quads: centre +0x104, corners +0x11C
    mgr = m.read32(FLD_MGR_PTR); tbl = m.read32(mgr + 8)
    chests = chest_models(m, tbl)
    # chest quads seen on this map (by id): after opening, the chest model is gone but the quad may stay, and it
    # must not turn into a Terminal / trigger on the rebuild that follows (keeper: field_tbox*)
    cq_file = os.path.join(ROOT, "build", "chest_quads.json")
    try: cq_all = json.load(open(cq_file))
    except Exception: cq_all = {}
    sig_now = "%08X" % map_sig(m)
    cq_ids = set(cq_all.get(sig_now, []))
    chpts = []                                      # off-centre chest quads: (x, z, stand-off) for fpcam.c
    o = m.read32(tbl + 13 * 4)
    while ok(o) and len(triggers) + len(diag) + len(terms) < 64:
        oid = m.read32(o)
        c = [struct.unpack_from("<3f", m.read_bytes(o + 0x11C + 12 * k, 12)) for k in range(4)]
        xs, zs = [v[0] for v in c], [v[2] for v in c]
        o = m.read32(o + 0xF8)
        u = np.array([xs[1] - xs[0], zs[1] - zs[0]]); v = np.array([xs[2] - xs[0], zs[2] - zs[0]])
        if np.linalg.norm(u) < np.linalg.norm(v): u, v = v, u          # u = long side, v = crossing axis
        lu, lv = np.linalg.norm(u), np.linalg.norm(v)
        qy = sum(p[1] for p in c) / 4
        # straight stairs strips (Harabah 165F, 2026-11-24, spiral stairs: 333 x 175 / 334 x 160 at y ~120): stairs
        # proportions, short side < 200 (Terminals / chests are squares), raised > 50 above the ground (gridb.c same)
        g0_ = float(np.nanpercentile(hm, 5)) if hm is not None and np.isfinite(hm).any() else 0.0
        # short side up to 250 if clearly oblong (Harabah 171F 2026-11-29: 303 x 223 / 296 x 218 at y ~135)
        straight = not (lu > 0 and min(abs(u[0]), abs(u[1])) / lu > 0.26) and 250 < lu < 900 and 90 <= lv < 250 \
            and lu >= 1.25 * lv and qy > g0_ + 50
        if lu > 1 and lv > 1 and (min(abs(u[0]), abs(u[1])) / lu > 0.26 or straight):   # diagonal or straight stairs
            # stairs strips are ~457 x 190; thin diagonal event lines (5F tutorial line 1150 x 65, slot 9) are
            # not stairs: no guided exit, no footprint (walking over them fires their event as usual)
            # Arqa (2026-11-18, slot 5 17F, id 0x3400): 728 x 184 at 45 deg, y 83 (Thebel ~457 x 190)
            # Yabbashah (2026-11-24, 85F id 0x3400): 495 x 112 at 43 deg, y 74 -> short side >= 90
            if straight or (300 < lu < 900 and lv >= 90):   # straight: long side > 250 (Harabah 297 x 191)
                diag.append((np.array([sum(xs) / 4, sum(zs) / 4]), u / lu, v / lv, lu))
            else:
                print("diagonal trigger %.0f x %.0f skipped (not stairs-shaped)" % (lu, lv))
        else:
            # Terminal (warp point, Thebel 5F slot 2: id 0x3402, 358 x 348 centred on a cell; a check area,
            # Cross on it opens "Select the Terminal Point"): its cell is not walkable (standing in the arch
            # filled the screen) and gets 0x1000; Cross facing it from the next cell glides the hero in with
            # the camera kept on the cell (fpcam.c G_REACH + eye lock). Not an exit edge.
            tcx, tcz = sum(xs) / 4, sum(zs) / 4
            ti, tj = int(round((tcx - wx(0)) / cell)), int(round((tcz - wz(0)) / cell))
            if 200 < lv <= lu < 600 and abs(tcx - wx(ti)) < cell * 0.25 and abs(tcz - wz(tj)) < cell * 0.25 \
                    and 0 <= ti < nx and 0 <= tj < nz \
                    and any(abs(cx - tcx) < 150 and abs(cz - tcz) < 150 for cx, cz, _, _ in chests):
                # fixed floors (guardian floors) place chests as check quads of the Terminal's size (Thebel 5F
                # 0x3404, 10F 0x3403), with a category-3 chest model (texture item_box_A01) at the centre; the
                # Terminal's own category-3 model has no such texture. (+0x150 == 4 was a coincidence on 5F:
                # 10F's chest read 0x4C6D7873, slot 3 2026-11-13.) Treat it like a category-16 chest:
                # walkable interact cell (0x400), stand on it + Cross
                inter[tj, ti] = walk[tj, ti] = True
                cq_ids.add(oid)
                chpts.append((tcx, tcz, min(160.0, lv / 2 - 40)) + chest_front(chests, tcx, tcz))
                print("chest quad id %04X %.0f x %.0f at cell %d %d" % (oid, lu, lv, ti, tj))
            elif 200 < lv <= lu < 600 and any(abs(cx - tcx) < 150 and abs(cz - tcz) < 150 for cx, cz, _, _ in chests):
                # chest quad NOT centred on a cell (Thebel 18F 0x3403, 291 x 284, 0.44 cell from the centre ahead,
                # slot 6 2026-11-13): no interact cell; Cross facing it from the cell beside it reaches in
                # (fpcam.c edge branch, table CHPT). Stand-off inside the quad (half size - 40, max 160).
                cq_ids.add(oid)
                chpts.append((tcx, tcz, min(160.0, lv / 2 - 40)) + chest_front(chests, tcx, tcz))
                print("off-centre chest quad id %04X %.0f x %.0f at (%.0f %.0f)" % (oid, lu, lv, tcx, tcz))
            elif oid in cq_ids:
                print("opened chest quad id %04X skipped" % oid)
            elif 200 < lv <= lu < 600 and abs(tcx - wx(ti)) < cell * 0.25 and abs(tcz - wz(tj)) < cell * 0.25 \
                    and 0 <= ti < nx and 0 <= tj < nz:
                # a Terminal needs its model there (2026-11-24, Yabbashah 110F: quad 0x3404 with no model = emptied
                # chest spot, became a blocked Terminal); same rule as gridb.c gb_model_near
                if any(abs(ox_ - tcx) < 150 and abs(oz_ - tcz) < 150 for ox_, oz_ in other_models(m, tbl)):
                    terms.append((ti, tj))
                    print("terminal quad id %04X %.0f x %.0f at cell %d %d" % (oid, lu, lv, ti, tj))
                else:
                    print("terminal-sized quad id %04X without a model: walkable" % oid)
            else:
                triggers.append((min(xs), min(zs), max(xs), max(zs)))
    # Diagonal triggers (Tartarus stairs: a thin strip at 45 degrees at the stairs' foot, across a cell corner;
    # a check area, Cross on it goes up). Stairs footprint = the strip centre's cell + cells beside the strip
    # (centre near its line): not walkable. Every walkable cell on the approach side next to the footprint,
    # sharing a non-wall edge with it (same room), gets an exit toward it + 0x800 (fpcam.c guided_exit glides
    # in front of the strip, the game walks onto it, fpcam presses Cross).
    foot = []
    for (cc, u, v, lu) in diag:
        fi, fj = int(round((cc[0] - wx(0)) / cell)), int(round((cc[1] - wz(0)) / cell))
        if 0 <= fi < nx and 0 <= fj < nz and walk[fj, fi]:
            # the strip's centre lies on the APPROACH side (Arqa 17F slot 5: 728-long strip, centre 0.44 cell from
            # the hero's cell centre, the hero's cell became the footprint and Up did nothing): the footprint is the
            # cell half a cell across the strip on the non-walkable (stairs) side. Thebel: centre already there.
            for sg in (1.0, -1.0):
                p2 = cc + sg * v * cell * 0.5
                ci, cj = int(round((p2[0] - wx(0)) / cell)), int(round((p2[1] - wz(0)) / cell))
                if 0 <= ci < nx and 0 <= cj < nz and not walk[cj, ci]:
                    fi, fj = ci, cj
                    break
        cells = {(fi, fj)}
        for j in range(max(fj - 2, 0), min(fj + 3, nz)):
            for i in range(max(fi - 2, 0), min(fi + 3, nx)):
                dlt = np.array([wx(i), wz(j)]) - cc
                if abs(dlt @ v) < cell * 0.3 and abs(dlt @ u) < lu / 2 + cell * 0.6:
                    cells.add((i, j))
        for (i, j) in cells:
            if 0 <= i < nx and 0 <= j < nz and not (pm and (i, j) == (pi, pj)):
                walk[j, i] = False
        foot.append((cc, v, cells))
    for (ti, tj) in terms:                          # even under the hero (fpcam.c snaps him off it)
        walk[tj, ti] = False
    print("%d triggers, %d diagonal, %d terminals" % (len(triggers), len(diag), len(terms)))
    # stand-point offsets (gridb.c, 2026-11-24 Tziah 142F): a mostly-floor cell whose centre window holds walls that
    # cross its border (room walls, not an object), no check object / model within 0.6 cell, takes the first clear
    # point 0.25 cell away (axes, then diagonals)
    def border_wall(cx, cz, h):
        a0, b0 = px(cx - h, cz - h); a1, b1 = px(cx + h, cz + h)
        a0, b0, a1, b1 = max(a0, 0), max(b0, 0), min(a1, nxf - 1), min(b1, nzf - 1)
        if a1 < a0 or b1 < b0: return False
        w_ = wl[b0:b1 + 1, a0:a1 + 1]
        return bool(w_[0, :].any() or w_[-1, :].any() or w_[:, 0].any() or w_[:, -1].any())
    foot_cells = set(c for (_cc, _v, cells) in foot for c in cells)
    objs = [(c[0], c[1]) for c in chests] + list(other_models(m, tbl))
    o = m.read32(tbl + 16 * 4); n = 0
    while ok(o) and n < 64:
        qx, _, qz = struct.unpack("<3f", m.read_bytes(o + 0x100, 12)); objs.append((qx, qz))
        o = m.read32(o + 0xF8); n += 1
    ofs = {}
    for j in range(nz):
        for i in range(nx):
            if walk[j, i] or len(ofs) >= OFS_MAX or (i, j) in terms or (i, j) in foot_cells: continue
            x0, z0 = wx(i), wz(j)
            if area(x0, z0, cell * 0.25, fl) < 0.6 or area(x0, z0, cell * 0.15, wl) < 0.02: continue
            if not border_wall(x0, z0, cell * 0.15): continue
            if any(abs(ox_ - x0) < cell * 0.6 and abs(oz_ - z0) < cell * 0.6 for ox_, oz_ in objs): continue
            for dx_, dz_ in ((1, 0), (-1, 0), (0, 1), (0, -1), (1, 1), (1, -1), (-1, 1), (-1, -1)):
                x, z = x0 + dx_ * cell * 0.25, z0 + dz_ * cell * 0.25
                if area(x, z, cell * 0.25, fl) >= 0.6 and area(x, z, cell * 0.15, wl) < 0.02:
                    ofs[(i, j)] = (x - x0, z - z0); walk[j, i] = True
                    print("stand-point offset cell %d %d: (%+.0f %+.0f)" % (i, j, x - x0, z - z0))
                    break
    sx = lambda i, j: wx(i) + ofs.get((i, j), (0.0, 0.0))[0]
    sz = lambda i, j: wz(j) + ofs.get((i, j), (0.0, 0.0))[1]
    flags = np.zeros((nz, nx), np.uint16)
    nexit = 0
    for j in range(nz):
        for i in range(nx):
            if not walk[j, i]: continue
            f = 1
            for bit, di, dj in ((2, 1, 0), (4, 0, 1), (8, -1, 0), (16, 0, -1)):
                ii, jj = i + di, j + dj
                if 0 <= ii < nx and 0 <= jj < nz and walk[jj, ii] and seg_clear(sx(i, j), sz(i, j), sx(ii, jj), sz(ii, jj)):
                    f |= bit
                else:
                    # exit: the step segment runs into a map trigger (category 13: doors/exits)
                    x0, z0 = wx(i), wz(j)
                    for (tx0, tz0, tx1, tz1) in triggers:
                        hit = False
                        for t in np.linspace(0.05, 1.0, 40):
                            x, z = x0 + di * cell * t, z0 + dj * cell * t
                            if tx0 - 20 <= x <= tx1 + 20 and tz0 - 20 <= z <= tz1 + 20:
                                hit = True; break
                        if hit:
                            f |= bit << 4; nexit += 1; break
            flags[j, i] = f
    nguide = 0
    for (cc, v, cells) in foot:
        for (fi, fj) in cells:
            for bit, di, dj in ((2, 1, 0), (4, 0, 1), (8, -1, 0), (16, 0, -1)):
                ci, cj = fi - di, fj - dj           # neighbour C stepping (di, dj) into the footprint
                if (ci, cj) in cells or not (0 <= ci < nx and 0 <= cj < nz) or not walk[cj, ci]: continue
                if abs((np.array([wx(ci), wz(cj)]) - cc) @ v) < cell * 0.3: continue   # not the approach side
                ex, ez = (wx(ci) + wx(fi)) / 2, (wz(cj) + wz(fj)) / 2   # middle of the shared edge
                ts = np.linspace(-0.45, 0.45, 19) * cell
                wall = 0
                for t in ts:
                    a, b2 = px(ex + (0 if di else t), ez + (t if di else 0))
                    win = wl[max(b2 - 1, 0):b2 + 2, max(a - 1, 0):a + 2] if 0 <= a < nxf and 0 <= b2 < nzf else None
                    wall += 1 if win is None or win.any() else 0
                if wall > len(ts) * 0.5: continue    # a real wall between them (another room)
                flags[cj, ci] |= (bit << 4) | 0x800; nguide += 1
    # Abyss pits (2026-12-06, gridb.c same rule): square check quad 400-900 (was 450; Cocytus 10F pit 445) at the corner of 4 cells, Abyss fields only;
    # open edges between those cells become guided exits into the pit (Up once more, like the stairs)
    if m.read32(0x01F13F14) == 1:                  # ABYSS_ON (fpcam gate); FLD_MGR +0 read 71 on Malebolge 7F (safe floor)
        for (tx0, tz0, tx1, tz1) in triggers:
            qw, qh = tx1 - tx0, tz1 - tz0
            if not (400 < qw < 900 and 400 < qh < 900) or abs(qw - qh) > 0.2 * max(qw, qh): continue
            fi, fj = ((tx0 + tx1) / 2 - wx(0)) / cell, ((tz0 + tz1) / 2 - wz(0)) / cell
            if not (0 <= fi < nx and 0 <= fj < nz): continue
            i0, j0 = int(fi), int(fj)
            if abs(fi - i0 - 0.5) > 0.15 or abs(fj - j0 - 0.5) > 0.15: continue
            for c in range(4):
                i, j = i0 + (c & 1), j0 + (c >> 1)
                if i >= nx or j >= nz or not walk[j, i]: continue
                for b in ((8 if c & 1 else 2), (16 if c >> 1 else 4)):
                    if flags[j, i] & b:
                        flags[j, i] = (int(flags[j, i]) & ~b & 0xFFFF) | (b << 4) | 0x800; nguide += 1
    summary = "%d guided exits (diagonal triggers)" % nguide
    print(summary)
    nobj = 0                                        # object cells (chests, stairs...): X allowed facing them
    for j in range(nz):
        for i in range(nx):
            c = area(wx(i), wz(j), cell * 0.15, wl)
            if not walk[j, i] and area(wx(i), wz(j), cell * 0.25, fl) >= 0.6 and 0.02 <= c < 0.6:
                flags[j, i] |= 0x200; nobj += 1
            if inter[j, i]: flags[j, i] |= 0x400
    for (ti, tj) in terms:
        flags[tj, ti] = (int(flags[tj, ti]) & 0xFFFE) | 0x1000
    print("%d object cells, %d interact cells" % (nobj, inter.sum()))
    # a closed off-centre chest standing on an edge blocks that edge (the rebuild after opening reopens it)
    for (qx, qz, *_r) in chpts:
        fi, fj = (qx - wx(0)) / cell, (qz - wz(0)) / cell
        for (fa, fb, ax) in ((fi, fj, 0), (fj, fi, 1)):
            if abs(fb - round(fb)) < 0.25 and 0.25 < fa - np.floor(fa) < 0.75:
                a0, b = int(np.floor(fa)), int(round(fb))
                (i0_, j0_), (i1_, j1_) = ((a0, b), (a0 + 1, b)) if ax == 0 else ((b, a0), (b, a0 + 1))
                lo_bit, hi_bit = (2, 8) if ax == 0 else (4, 16)
                if 0 <= i0_ < nx and 0 <= j0_ < nz: flags[j0_, i0_] = int(flags[j0_, i0_]) & ~lo_bit & 0xFFFF
                if 0 <= i1_ < nx and 0 <= j1_ < nz: flags[j1_, i1_] = int(flags[j1_, i1_]) & ~hi_bit & 0xFFFF
                print("edge chest at (%.0f %.0f): edge %d,%d - %d,%d blocked" % (qx, qz, i0_, j0_, i1_, j1_))
    if cq_ids and not dry:
        cq_all[sig_now] = sorted(cq_ids)
        try: json.dump(cq_all, open(cq_file, "w"))
        except Exception: pass
    sig = map_sig(m)
    if "sig" in files and int(d["sig"]) != sig:
        msg = "walkmap was read on map %08X, live map is %08X: not uploaded" % (int(d["sig"]), sig)
        print(msg); return msg
    if sigfile and os.path.exists(sigfile):
        want = int(open(sigfile).read(), 16)
        if want != sig:
            msg = "map signature %08X is not this grid's map (%08X): not uploaded" % (sig, want)
            print(msg); return msg
    elif sigfile:
        open(sigfile, "w").write("%08X" % sig)
    hdr = struct.pack("<Iii3f2I", GRID_MAGIC, nx, nz, wx(0), wz(0), cell, sig, GRID_VER)
    body = bytearray(GMAX * GMAX * 2); body[:nx * nz * 2] = flags.tobytes()
    # floor heights along the grid lines (8 per cell toward +x, 8 toward +z): the C code sets the
    # hero's y from them (the game leaves y alone when we move him: stairs, raised platforms)
    hv = np.full((nz, nx, 16), HNONE, np.int16)
    if hm is not None:
        for j in range(nz):
            for i in range(nx):
                for line in (0, 1):
                    for k in range(8):
                        x = wx(i) + (cell * k / 8 if line == 0 else 0)
                        z = wz(j) + (cell * k / 8 if line == 1 else 0)
                        a, b = px(x, z)
                        win = hm[max(b - 1, 0):b + 2, max(a - 1, 0):a + 2] if 0 <= a < nxf and 0 <= b < nzf else None
                        if win is not None and np.isfinite(win).any():
                            v = hm[b, a] if np.isfinite(hm[b, a]) else np.nanmax(win)
                            hv[j, i, line * 8 + k] = int(round(float(v)))
    m.write32(HGT_ADDR, 0)                          # invalid while writing
    # the table ends before the pturn module (0x01F30000): 16 + nx*nz*32 bytes, a 64x64 grid would need 128 KB
    if 16 + nx * nz * 32 > 0x01F30000 - HGT_ADDR:
        print("heights: grid %dx%d too large for 0x%08X-0x01F30000, flat floor kept" % (nx, nz, HGT_ADDR))
    else:
        m.write_bytes(HGT_ADDR + 4, struct.pack("<Iii", sig, nx, nz) + hv.tobytes())
        m.write32(HGT_ADDR, HGT_MAGIC)
    m.write_bytes(GRID_ADDR + len(hdr) + GMAX * GMAX * 2, bytes(4))      # smagic = 0 -> snap
    m.write32(OFS_ADDR, 0)                          # stand-point offsets before the grid goes live (gridb.c order)
    m.write_bytes(OFS_ADDR + 4, struct.pack("<II", sig, len(ofs)) +
                  b"".join(struct.pack("<hhff", i, j, dx_, dz_) for (i, j), (dx_, dz_) in sorted(ofs.items(), key=lambda t: (t[0][1], t[0][0]))))
    m.write32(OFS_ADDR, OFS_MAGIC)
    m.write_bytes(GRID_ADDR, hdr + bytes(body))
    chpts = chpts[:CHPT_MAX]
    m.write32(CHPT_ADDR, 0)
    m.write_bytes(CHPT_ADDR + 4, struct.pack("<II", sig, len(chpts)) +
                  b"".join(struct.pack("<5f", *p) for p in chpts))
    m.write32(CHPT_ADDR, CHPT_MAGIC)
    wcfg(m, info, "grid_on", 1)
    print("grid %dx%d cell %.0f origin (%.0f %.0f), %d walkable cells, %d exit edges, map sig %08X" % (
        nx, nz, cell, wx(0), wz(0), walk.sum(), nexit, sig))
    for j in reversed(range(nz)):
        print("  " + "".join(("#" if not walk[j, i] else "E" if flags[j, i] & 0x1E0 else
                              "+" if flags[j, i] & 30 == 30 else "o") for i in range(nx)))
    return summary


def main():
    m = connect()
    act = sys.argv[1] if len(sys.argv) > 1 else "status"
    info = load()
    if act == "install":
        install(m)
    elif act == "uninstall":
        uninstall(m)
    elif act == "reload":                       # new build: unhook, drain, rewrite, rehook
        uninstall(m)
        time.sleep(0.3)
        install(m)
    elif act in ("press", "stick"):
        # press BUTTON[+BUTTON] FRAMES   |   stick up|down|left|right|LX,LY FRAMES
        frames = int(sys.argv[3]) if len(sys.argv) > 3 else 6
        if act == "press":
            mask = 0
            for b in sys.argv[2].split("+"):
                mask |= BUTTONS[b.lower()]
            wcfg(m, info, "inj_stick", 0); wcfg(m, info, "inj_mask", mask)
        else:
            d = {"up": (0x80, 0x00), "down": (0x80, 0xFF), "left": (0x00, 0x80), "right": (0xFF, 0x80)}
            lx, ly = d[sys.argv[2]] if sys.argv[2] in d else map(int, sys.argv[2].split(","))
            wcfg(m, info, "inj_mask", 0); wcfg(m, info, "inj_stick", 0x100 | (lx << 16) | (ly << 24))
        wcfg(m, info, "inj_frames", frames)
        print("%s %s for %d pad reads" % (act, sys.argv[2], frames))
    elif act == "grid":
        # grid NPZ [CELL] [OX] [OZ] : build cells from walkmap.py output, upload, enable
        import numpy as np
        grid_upload(m, info, np.load(sys.argv[2]), *[float(v) for v in sys.argv[3:6]],
                    sigfile=os.path.splitext(sys.argv[2])[0] + ".sig")
    elif act == "nogrid":
        wcfg(m, info, "grid_on", 0)
        print("grid off")
    elif act == "set":
        name, v = sys.argv[2], float(sys.argv[3])
        if name == "pitch":
            wcfg(m, info, "sin_p", math.sin(math.radians(v))); wcfg(m, info, "cos_p", math.cos(math.radians(v)))
        elif name == "fov":
            t = math.tan(math.radians(v) / 2); wcfg(m, info, "vw_y", t); wcfg(m, info, "vw_x", t * 4 / 3)
        elif name == "near":
            wcfg(m, info, "near_clip", v)
        elif name in ("enable", "x_block", "shadows_off", "grid_on", "step_frames", "turn_frames",
                      "cooldown", "turn_repeat", "exit_frames", "enc_on", "enc_div", "enc_cool"):
            wcfg(m, info, name, int(v))
        else:
            wcfg(m, info, name, v)
        print("%s = %g" % (name, v))
    elif act == "keep":
        # one keeper only (2026-11-08: two keepers at once left the VM paused on a Terminal warp to 2F; both
        # pause/resume around code writes and rebuild grids). A bound localhost port is the instance lock: the
        # OS frees it when the process dies, however it dies.
        import socket
        lock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            lock.bind(("127.0.0.1", 28199))
        except OSError:
            print("another keeper is already running (close it first): not started", flush=True)
            sys.exit(1)
        print("keeping fpcam installed (Ctrl+C to stop)", flush=True)
        grid_cache = {}                                # map signature -> grid bytes (this keeper's run)
        built = set()                                  # map signatures built by this run (no rebuild loops)
        sweep = 0                                      # ticks left for unhide_sweep after an uninstall
        last_script = ""
        rebuild_floor = False                          # set when a chest was opened (see field_tbox below)
        field_t0 = 0.0                                 # when the field player (0x400) last came back (battle end, load)
        rebuilt = set()                                # floors dropped for a rebuild (chest): wait for a settled field
        retries = {}                                   # map signature -> chest rebuilds refused (old cells lost)
        info_mtime = os.path.getmtime(JSON)
        while True:
            try:
                if emu.release_own_pause(m):               # a failed call left our code-write pause on
                    print(time.strftime("%H:%M:%S"), "resumed the VM (pause left by a failed call)", flush=True)
                if party.keep(m):                          # TGE's controllable party members, every battle
                    print(time.strftime("%H:%M:%S"), "party control applied", flush=True)
                if combat.keep(m):                         # no knock-downs / One More / All-out (P1 style)
                    print(time.strftime("%H:%M:%S"), "combat patches applied", flush=True)
                if notired.keep(m):                        # Cooper941's No More Tired (condition words = 0)
                    print(time.strftime("%H:%M:%S"), "condition reset (no more tired)", flush=True)
                fid = field_id(m)
                pt = pturn.keep(m, (m.read32(DAY_ADDR) & 0xFFFF) not in VANILLA_DAYS, field_player(m),
                                moon_phase(m),     # Press Turn, all battles (+ moon effects from Tartarus)
                                tfloor=fid[0] in TARTARUS_FIELDS and fid not in VANILLA_FIELDS,
                                ee=EE_GATE)                # --ee-gate: fpcam.c pturn_tick writes Pt's per-frame data
                if pt:
                    print(time.strftime("%H:%M:%S"), "press turn:", pt, flush=True)
                if os.path.getmtime(JSON) != info_mtime:   # new build on disk: compare against it from now on
                    time.sleep(0.5); info = load(); info_mtime = os.path.getmtime(JSON)
                    print(time.strftime("%H:%M:%S"), "build loaded (%d words)" % len(info["words"]), flush=True)
                # a savestate from another build: unhook everything, let it drain, then install fresh
                # (the pad hook is live in battles and menus too, the field camera is not findable there)
                if fp_hooked(m) and code_stale(m, info):
                    f0 = m.read32(0x007B2638); time.sleep(0.25)
                    if m.read32(0x007B2638) - f0 >= 4 and code_stale(m, info):
                        uninstall(m, keep_btltype=True); time.sleep(0.3)
                        # hidden atomics keep the OLD fp_norender address: after the rewrite it is other code
                        n = unhide_sweep(m)
                        if n: print(time.strftime("%H:%M:%S"), "%d hidden atomics restored (swap)" % n, flush=True)
                        print(time.strftime("%H:%M:%S"), "old build swapped", flush=True)
                # only during the Dark Hour (Tartarus); 4/20 (first Tartarus night, Mitsuru's tutorial) stays vanilla
                day, tod = struct.unpack("<HH", m.read_bytes(DAY_ADDR, 4))
                fmaj, fmin = field_id(m)
                if day in VANILLA_DAYS or tod != TOD_DARK_HOUR or fmaj not in TARTARUS_FIELDS or                         (fmaj, fmin) in VANILLA_FIELDS:
                    bdrop_keep(m, False)
                    in_battle = fmaj >= BATTLE_FIELDS_MIN and day not in VANILLA_DAYS and tod == TOD_DARK_HOUR
                    if EE_GATE:
                        if ensure_core(m, info):
                            print(time.strftime("%H:%M:%S"), "EE gate core installed (module + pad hook)", flush=True)
                    else:
                        if not in_battle:      # battles keep it: the start type is rolled after the field id changes
                            btltype_restore(m, keep_nosplit=tod == TOD_DARK_HOUR and day not in VANILLA_DAYS)
                        if tod == TOD_DARK_HOUR and day not in VANILLA_DAYS:   # lobby climb, floor loads: no split
                            patch_word(m, NOSPLIT_ADDR, NOSPLIT_ORIG, NOSPLIT_PATCH)
                    # --ee-gate: fpcam.c ee_uninstall did it (camera, minimap, HUD, tasks; fp_norender passes through)
                    if not EE_GATE and (fp_hooked(m) or hooked_cams(m, scan=False)):
                        uninstall(m, keep_btltype=in_battle, ee_gate=EE_GATE,
                                  keep_nosplit=tod == TOD_DARK_HOUR and day not in VANILLA_DAYS)
                        sweep = 4                          # then look for hidden models the restore missed
                        print(time.strftime("%H:%M:%S"), "day %d time %d field %d/%d: fpcam removed "
                              "(only Tartarus floors 2F+ in the Dark Hour, not block dead ends)" % (day, tod, fmaj, fmin), flush=True)
                    if sweep:
                        sweep -= 1; n = unhide_sweep(m)
                        if n: print(time.strftime("%H:%M:%S"), "%d hidden atomics restored (sweep)" % n, flush=True)
                    time.sleep(0.5); continue
                # a quick look only: during a floor load there is no field camera, and 400 tries (~1.5 s) held up
                # every tick, so the new floor's grid build started late (2026-11-14, slot 1)
                if EE_GATE:
                    ensure_core(m, info)                   # fpcam.c ee_install hooks the camera itself
                else:
                    install(m, quiet=True, tries=3)
                bdrop_keep(m, True, fmaj)
                sp = m.read32(0x007CE580)                  # field script names (fpcam.c: "report_*" keep the grid)
                sname = m.read_bytes(sp, 16).split(b"\x00")[0].decode("latin1") if ok(sp) else ""
                if sname != last_script:
                    if sname: print(time.strftime("%H:%M:%S"), "field script:", sname, flush=True)
                    # a chest was opened (field_tbox_get ended): the game removes the chest mesh, but the cached
                    # grid still counts it as a wall. An edge chest (between two cells) kept its edge shut after
                    # it was taken (Thebel 13F, slot 5, 2026-11-13): rebuild this floor's grid once
                    # fixed-floor chests (check quads) run get_item_* instead (Thebel 14F get_item_014f)
                    if last_script.startswith(("field_tbox", "get_item")):
                        rebuild_floor = True
                    last_script = sname
                # --ee-grid: the EE builds the grids (gridb.c); else it must stay off (one builder only)
                gbo = info["symbols"]["cfg"] + OFF["gb_on"]
                if "gb_on" in OFF and m.read32(gbo) not in ((1, 2, 3) if EE_GRID else (0,)):
                    m.write32(gbo, 1 if EE_GRID else 0)
                # keep auto CELL OX OZ: rebuild the grid whenever the map changes (Tartarus floors)
                if EE_GRID:
                    pass
                elif len(sys.argv) > 2 and sys.argv[2] == "auto":
                    cur = map_sig(m)
                    # only once the grid is idle again (the reach glided back to the cell): during the item message
                    # it sits mid-reach at the chest, and the upload's snap would keep that heading (14F, slot 6)
                    gphase = struct.unpack("<i", m.read_bytes(GRID_ADDR + 32 + GMAX * GMAX * 2 + 16, 4))[0]
                    if rebuild_floor and cur and gphase == 0 and not sname:
                        built.discard(cur); grid_cache.pop(cur, None); rebuild_floor = False; rebuilt.add(cur)
                    have = m.read32(GRID_ADDR + 24) if m.read32(GRID_ADDR) == GRID_MAGIC else None
                    if have is not None and m.read32(GRID_ADDR + 28) != GRID_VER:
                        have = None                    # grid from an older builder (savestate): rebuild
                    if cur and cur == have and m.read32(info["symbols"]["cfg"] + OFF["grid_on"]) == 0:
                        wcfg(m, info, "grid_on", 1)
                        print(time.strftime("%H:%M:%S"), "grid re-enabled", flush=True)
                    f0 = m.read32(0x007B2638)
                    field = field_player(m)            # no rebuilds in battles (the list holds 0x401...)
                    if not field: field_t0 = 0.0
                    elif not field_t0: field_t0 = time.time()
                    # the cached grid must match the chests' open/closed state: a state load can bring back a chest
                    # that was opened after the grid was cached (slot 6 reloaded, 2026-11-13: cached grid had no chest)
                    if cur and cur != have and field and cur in grid_cache and                             grid_cache[cur][3] != chest_key(m):
                        grid_cache.pop(cur); built.discard(cur)
                        print(time.strftime("%H:%M:%S"), "map %08X: chests changed since cached, rebuilding" % cur, flush=True)
                    if cur and cur != have and field and cur in grid_cache:
                        # known floor (back from a battle, state load): restore its grid at once
                        g, hb, cb, _ = grid_cache[cur]
                        m.write32(CHPT_ADDR, 0); m.write_bytes(CHPT_ADDR + 4, cb[4:]); m.write32(CHPT_ADDR, CHPT_MAGIC)
                        m.write32(HGT_ADDR, 0)
                        if hb[:4] == struct.pack("<I", HGT_MAGIC) and len(hb) <= 0x01F30000 - HGT_ADDR:   # else flat (too large)
                            m.write_bytes(HGT_ADDR + 4, hb[4:]); m.write32(HGT_ADDR, HGT_MAGIC)
                        m.write_bytes(GRID_ADDR, g)
                        m.write_bytes(GRID_ADDR + 32 + GMAX * GMAX * 2, bytes(4))      # smagic = 0 -> snap
                        wcfg(m, info, "grid_on", 1)
                        print(time.strftime("%H:%M:%S"), "map %08X: grid restored from cache" % cur, flush=True)
                        continue
                    # every floor is built once per keeper run, even when a savestate carries a grid for it
                    # (slots 2/3, 2026-11-07, kept grids whose walkmap counted the party's proxy meshes as walls)
                    need = cur and field and (cur != have or cur not in built)
                    # a chest rebuild deferred by a battle ran 2 s after it and counted something post-battle (the
                    # fading Shadow / respawning party) as wall: two cells ahead were 0x200, Up refused (11F,
                    # slot 3, 2026-11-17). Known floors wait for 3 s of field; new floors still build at once.
                    if need and cur in rebuilt and time.time() - field_t0 < 3.0: need = False
                    if need:
                        time.sleep(0.25)               # only on a running game (not mid state-load)
                        if m.read32(0x007B2638) - f0 < 4 or map_sig(m) != cur: continue
                        ck = chest_key(m)
                        # chest rebuild: the old grid is still live; keep it to compare (and to put back)
                        old = None
                        if cur in rebuilt and cur == have:
                            onx, onz = struct.unpack("<ii", m.read_bytes(GRID_ADDR + 4, 8))
                            old = (m.read_bytes(GRID_ADDR, 32 + GMAX * GMAX * 2),
                                   m.read_bytes(HGT_ADDR, 16 + onx * onz * 32), m.read_bytes(CHPT_ADDR, 12 + 20 * CHPT_MAX))
                        # in-process (2026-11-14, slot 1): walkmap + grid used to be two subprocesses (two
                        # interpreter starts + numpy imports per floor); the hero is held meanwhile (fpcam.c grid_wait)
                        import io, contextlib, walkmap
                        t0 = time.time()
                        wm = walkmap.build(m)
                        t1 = time.time()
                        out = io.StringIO()
                        if wm is None:
                            summary = "map changed during the read, retrying"
                        else:
                            with contextlib.redirect_stdout(out):
                                summary = grid_upload(m, info, wm, *[float(v) for v in sys.argv[3:6]])
                            built.add(cur)
                        # opening a chest only opens cells. The opened chest's model lingers a few seconds after
                        # its object is gone and walkmap counted it as walls/floor around the hero standing on its
                        # spot: one walkable cell on the whole floor (12F, slot 4, 2026-11-17; likely also 11F
                        # slot 3). A rebuild that loses old walkable cells is refused: old grid back, retry later.
                        if old is not None and wm is not None and m.read32(GRID_ADDR + 24) == cur:
                            lost = grid_cells(old[0]) - grid_cells(m.read_bytes(GRID_ADDR, 32 + GMAX * GMAX * 2))
                            n = retries.get(cur, 0)
                            if lost and n < 15:
                                m.write32(CHPT_ADDR, 0); m.write_bytes(CHPT_ADDR + 4, old[2][4:]); m.write32(CHPT_ADDR, struct.unpack("<I", old[2][:4])[0])
                                m.write32(HGT_ADDR, 0)
                                if old[1][:4] == struct.pack("<I", HGT_MAGIC):
                                    m.write_bytes(HGT_ADDR + 4, old[1][4:]); m.write32(HGT_ADDR, HGT_MAGIC)
                                m.write_bytes(GRID_ADDR, old[0])
                                m.write_bytes(GRID_ADDR + 32 + GMAX * GMAX * 2, bytes(4))
                                wcfg(m, info, "grid_on", 1)
                                built.discard(cur); retries[cur] = n + 1
                                print(time.strftime("%H:%M:%S"), "map %08X: rebuild lost %d walkable cells (chest model still there?), old grid kept, retry %d"
                                      % (cur, len(lost), n + 1), flush=True)
                                time.sleep(1.5); continue
                            if lost: print(time.strftime("%H:%M:%S"), "map %08X: still %d cells lost after %d retries, accepted" % (cur, len(lost), n), flush=True)
                            retries.pop(cur, None); rebuilt.discard(cur)
                        if m.status().get("paused"): m.resume()   # belt and braces
                        if m.read32(GRID_ADDR) == GRID_MAGIC and m.read32(GRID_ADDR + 24) == cur:
                            gnx, gnz = struct.unpack("<ii", m.read_bytes(GRID_ADDR + 4, 8))
                            grid_cache[cur] = (m.read_bytes(GRID_ADDR, 32 + GMAX * GMAX * 2),
                                               m.read_bytes(HGT_ADDR, 16 + gnx * gnz * 32),
                                               m.read_bytes(CHPT_ADDR, 12 + 20 * CHPT_MAX), ck)
                        print(time.strftime("%H:%M:%S"), "map %08X: grid rebuilt (walkmap %.1fs, grid %.1fs):" % (
                              cur, t1 - t0, time.time() - t1), summary, flush=True)
                # keep NPZ CELL OX OZ: keep a fixed grid uploaded (savestate loads wipe it)
                elif len(sys.argv) > 2 and m.read32(GRID_ADDR) != GRID_MAGIC:
                    import subprocess
                    subprocess.run([sys.executable, "-I", os.path.abspath(__file__), "grid"] + sys.argv[2:],
                                   capture_output=True)
                    print(time.strftime("%H:%M:%S"), "grid re-uploaded", flush=True)
            except Exception as e:  # link loss / loading
                import traceback                   # where it failed (timeouts: which call, which module)
                tb = traceback.extract_tb(e.__traceback__)
                where = " <- ".join("%s:%d %s" % (os.path.basename(f.filename), f.lineno, f.name) for f in tb[::-1][:4])
                print(time.strftime("%H:%M:%S"), "retry (%s) at %s" % (e, where), flush=True)
                time.sleep(2)
                try: m = connect()
                except Exception: pass
            time.sleep(0.5)
    else:
        a = info["symbols"]["cfg"]
        vals = struct.unpack(CFG_FMT, m.read_bytes(a, 4 * len(CFG_FIELDS)))
        print(dict(zip(CFG_FIELDS, vals)))
        c = find_camera(m, 100)
        print("camera", "%08X" % c if c else None, "beginUpdate %08X" % m.read32(c + 0x18) if c else "")


if __name__ == "__main__":
    main()
