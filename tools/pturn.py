"""Press Turn battles (module pturn/, build: build_module.py --module pturn), kept by the fpcam keeper.

Hook: 0x0027CC7C `jal 0x0029AE40` (battle main task -> next-actor pick) -> `jal pt_pick`. State block PT at
0x01F34000 (layout = pturn.c Pt). All code words are written with the VM paused (fpcam.patch_word lesson); a
module from an older build (savestate) is replaced only while the EE is paused outside the module.
usage: pturn.py status | on | off | install | uninstall"""
import json, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
JSON = os.path.join(ROOT, "pturn", "pturn.json")
SITE, SITE_ORIG = 0x0027CC7C, 0x0C0A6B90          # jal 0x0029AE40
PT = 0x01F34000
PMAGIC = 0x31545450
MOD_LO, MOD_HI = 0x01F30000, 0x01F40000   # code 0x01F35000-0x01F40000 since 2026-11-15 (0x01F34400 shared the Pt page: unpaused keeper writes to Pt crashed the recompiler), 2026-11-14 0x01F34400 (was 0x01F30000-0x01F34000: old savestates)
OFF = dict(magic=0, enable=4, battle=8, vanilla=0xC, started=0x10, side=0x14, full=0x18, half=0x1C, icons_max=0x20,
           last=0x24, idx=0x28, order=0x2C, norder=0x5C, all=0x60, nall=0x90, picks=0x94, last_result=0x98,
           phases=0x9C, except_n=0xA0, excepts=0xA4, scale=0x104, hud_x=0x108, hud_y=0x10C, draws=0x110, navi_on=0x114, navi_cut=0x118, key=0x11C, sounds=0x120,
           pfirst=0x124, s_atk=0x128, s_def=0x12C, s_hit=0x130, s_eva=0x134, buf_ticks=0x138, buf_exp=0x13C, eva_calls=0x140, hit_used=0x1D4, moon=0x1D8, ail_n=0x1DC, ail=0x1E0,
           tfloor=0x3F0)   # tfloor: 1 = keeper sees a Tartarus floor (pt_day's field-0 case), after VBUF/anim slots
PT_SIZE = 0x144
HUD = dict(scale=0.9, hud_x=24.0, hud_y=16.0)   # top-left (navigator lines are cut; hud_x < 0 = centred)
NAVI_A3, NAVI_A3_ORIG, NAVI_A3_NEW = 0x002DABA0, 0x0000382D, 0x0040382D   # dmove a3,zero -> dmove a3,v0
NAVI_CALL, NAVI_CALL_ORIG = 0x002DABA4, 0x0040F809                         # jalr v0 -> jal pt_navi
FUSION_CALL, FUSION_ORIG = 0x002020CC, 0x0C0C3030                          # jal 0x0030C0C0 -> jal pt_fusion
# Top right day panel gate (pturn.c pt_day, 2026-11-13): H_DayPartsDraw entry (addiu sp,-0x50 / sd ra,0x30(sp)) ->
# `j pt_day; nop`; pt_day draws nothing on Tartarus floors in the Dark Hour (else replays the two words).
DAY_SITE, DAY_ORIG = 0x00183410, (0x27BDFFB0, 0xFFBF0030)


def _day_words(info):
    return (0x08000000 | (int(str(info["symbols"]["pt_day"]), 0) >> 2), 0)


def _day_hooked_old(m):
    w = m.read32(DAY_SITE)
    return w >> 26 == 2 and MOD_LO <= (w & 0x3FFFFFF) << 2 < MOD_HI
# Buffs, SMT V style (pturn.c c_mult / c_tick / buff_phase_end, see the respective notes file): levels clamp to +-3
# (apply 0x00301230), multiplier 0x00301880 -> `j pt_mult`, per-unit tick 0x0029939C -> `jal pt_tick`.
CAP_WORDS = {0x00301358: (0x2A810002, 0x2A810004), 0x00301364: (0x24140001, 0x24140003),
             0x00301370: (0x2A81FFFF, 0x2A81FFFD), 0x0030137C: (0x2414FFFF, 0x2414FFFD)}
MULT_SITE, MULT_ORIG = 0x00301880, (0x27BDFFC0, 0xFFBF0030)
TICK_SITE, TICK_ORIG = 0x0029939C, 0x0C0C0B50          # jal 0x00302D40
BUFF = dict(s_atk=0.20, s_def=0.20, s_hit=0.10,          # per stack: attack/defense 20 %, hit/evasion 10 %
            s_eva=3.0 / 7.0)                             # Cadenza evasion: 1 stack = vanilla x0.7, 2 = x0.54, 3 = x0.44
# "already affected" check 0x00301CA0(stats, mask) -> `j pt_has`: -kaja/-nda count as affected only at +-3, so a
# 2nd/3rd Sukunda etc. is not refused (user 2026-11-17, boss stayed at -1). Battle status icons keep vanilla (pturn.c).
HAS_SITE, HAS_ORIG = 0x00301CA0, (0x27BDFFE0, 0xFFBF0010)
# Dragon Eye (pturn.c, 2026-11-24): the AI target resolver 0x002BFF60 starts with `j pt_tres; nop` (release pnach)
TRES_SITE, TRES_ORIG = 0x002BFF60, (0x27BDFFE0, 0xFFBF0010)
# 0x002C6A00 (AI action setter) -> `j pt_act; nop`: the swap happens at the AI's choice (animation follows);
# 0x002BB728 (skill BED name builder) -> `j pt_bed; nop`: Dragon Eye's id 8 loads Power Charge's s0DC.BED
ACT_SITE, ACT_ORIG = 0x002C6A00, (0x27BDFFE0, 0xFFBF0010)
BED_SITE, BED_ORIG = 0x002BB728, (0x3087FFFF, 0x00A0202D)
# buff arrows (pturn.c c_arrow, 2026-11-25): the target panel's arrow draw 0x00243150 loop, 1st Im2D triangle call
# `jalr v0` -> `jal pt_arrow` (draws the whole quad / the stack copies), 2nd `jalr v0` -> nop. Release pnach only.
ARROW_CALL1, ARROW_CALL2, ARROW_ORIG = 0x002440B4, 0x002440D4, 0x0040F809
# Target panel always on (user 2026-11-26): vanilla sets panel ctx flag 4 (At/Df/Hit states, 0x00244E80) only when
# Fuuka navigates (0x001FF740 == 1) and has Support Scan (skill 0x14F). Not-Fuuka branch -> the flag-4 store with
# v0 = 0 (the Third Eye 0x150 loop then finds nothing); Fuuka branch: "found" test nopped (see the respective notes file).
# {addr: (orig, new)}. Release pnach only.
SCAN_WORDS = {0x00244320: (0x10000032, 0x1000001C),   # b 0x002443EC -> b 0x00244394 (ori flag 4)
              0x00244324: (0x00000000, 0x0000102D),   # delay slot: dmove v0, zero
              0x0024438C: (0x10200004, 0x00000000)}   # beqz at (no Support Scan) -> nop
# Cruel Attack / Vile Assault (skill +0x24 == 8): damage x2 vs DOWN -> vs any ailment (2026-11-29, pturn.c skill_mods).
# Case 8 of the +0x24 switch at 0x003041AC: `lui v0,0x0010` -> `li v0,0xFF` (target status mask). Release pnach only.
AILBONUS_WORDS = {0x00304454: (0x3C020010, 0x240200FF)}
# Stagnant Air (skill 0x4A, effect 0x400000 = status counter k7): ailment roll 0x00305970 multiplies the chance by 1.5
# when the target's k7 > 0 (`lui v0, 0x3FC0` at 0x00305D24); user 2026-12-03: x2 (`lui v0, 0x4000`). Release pnach.
STAGNANT_WORDS = {0x00305D24: (0x3C023FC0, 0x3C024000)}
# AI_CHK_TURN native table entry (pturn.c c_chkturn, 2026-11-25): data word -> pt_chkturn. Release pnach only.
CHKTURN_SLOT, CHKTURN_ORIG = 0x007BA1A0, 0x002CC330
# FUNCTION_017C (Fortune's Wheel of Fortune) native table entry (pturn.c c_wheel, 2026-12-03) -> pt_wheel. Release only.
WHEEL_SLOT, WHEEL_ORIG = 0x007B9E90, 0x002D0AF0
# AI target strategies MINE / MYAI (strategy table 0x006975E0, {fn, name}): skip the resolver -> pturn.c c_tself
TMINE_SLOT, TMINE_ORIG, TMYAI_SLOT, TMYAI_ORIG = 0x00697618, 0x002C3EE0, 0x00697620, 0x002C3F00
# New Game difficulty = HARD only (pturn.c c_sel, 2026-11-26): flowscript SEL's selection start jal -> pt_sel
SEL_SITE, SEL_ORIG = 0x003A26F4, 0x0C0E8DF0                 # jal 0x003A37C0
# the other two callers of 0x003A37C0 (same (win, msg idx) args): the New Game difficulty menu (event e401_001,
# window 15) does NOT come through flowscript SEL (live 2026-11-26: c_sel never ran from 0x003A26F4)
SEL_SITES = (0x003A26F4, 0x0039F5D0, 0x003C7A44)
# SMT V ailment formula (pturn.c "ailments", 2026-11-25): {addr: (vanilla word, new word or symbol name, kind)}
# kind "ptr" = data word = symbol address, "jal" = jal symbol, "word" = literal
AIL_WORDS = {0x0069AAD0: (0x0030D610, "pt_f10", "ptr"), 0x0069AB20: (0x0030E8A0, "pt_f10", "ptr"),
             0x0069AB70: (0x0030FAF0, "pt_f10", "ptr"),           # formula tables [0x10] (normal / 0x1311 / 0x1319)
             0x00305F7C: (0x46800020, 0x00000000, "word"),          # cvt.s.w f0,f0 -> nop: formula returns float bits
             0x00305F90: (0x2A210064, 0x2A210065, "word"),          # clamp 99 -> 100
             0x00305F9C: (0x24110063, 0x24110064, "word"),
             0x00305B18: (0x0C0C1BA0, "pt_aff", "jal"),             # affinity read (guardian nulls)
             # hit result (0x00309600: Null -> 0x100 BLOCK before any ailment roll; 2026-11-26 Marin Karin on guardian
             # 0x1D1 was blocked, 2 icons): jal 0x0030B4B0 wrapper -> pt_aff (wrapper = AFF_GET + -1 / 16-18 cases,
             # which AFF_GET handles the same way)
             0x003098D0: (0x0C0C2D2C, "pt_aff", "jal"),
             0x002D6CA8: (0x0C0C1808, "pt_ailapp", "jal"),          # apply step calls (affliction counts)
             0x003066E8: (0x0C0C1808, "pt_ailapp", "jal"),
             0x003069B0: (0x0C0C1808, "pt_ailapp", "jal"),
             0x00302584: (0x0C0C03D8, "pt_dekx", "jal"),            # Dekaja branch level read (count reset)
             0x00302748: (0x0C0C03D8, "pt_dekx", "jal")}            # Dekunda branch level read (count reset)

# Weakness damage (pturn.c pt_wk, 2026-11-28): Weak + reduced percent -> the game's default weak damage. Release pnach only.
WEAK_SITE, WEAK_ORIG = 0x00306FD8, (0x00829825, 0x3262FFFF)   # or s3,a0,v0 ; andi v0,s3,0xFFFF
# Red Shadows (pturn.c pt_esc, 2026-11-29): party escape roll call in unit state 0x1B ESCAPE. Release pnach only.
ESC_SITE, ESC_ORIG = 0x002969B8, 0x0C0C30A8   # jal 0x0030C2A0
# Getsu-ei / Zan-ei (pturn.c pt_moon, 2026-12-03): calendar moon calls in their damage cases -> our Tartarus moon.
MOON_SITES, MOON_ORIG = (0x003041D8, 0x0030427C), 0x0C0606C4   # jal 0x00181B10
# Nurse's office (pturn.c pt_cond, 2026-11-29): condition getter entry -> j pt_cond, its first word in the delay slot.
COND_SITE, COND_ORIG = 0x0016C920, (0x00041C3C, 0x00031C3F)   # dsll32 v1,a0,0x10 ; dsra32 v1,v1,0x10
# Guardian Poison = 2 turns (pturn.c c_psnst / c_psndmg, 2026-11-30). Release pnach only.
PSNST_SITES, PSNST_ORIG = (0x0028B1CC, 0x0028B7A4), 0x0C0B701C      # START / START HOME: jal 0x002DC070 (BAD check)
PSNDMG_SITES, PSNDMG_ORIG = (0x00290B18, 0x00294C60, 0x00295968, 0x00295E54, 0x0029648C), 0x0C0B704C  # jal 0x002DC130
# Guardian Rage damage taken x1.5 (pturn.c c_rage, 2026-12-11): damage calc target-Rage x3 `lui v0,0x4040 ; mtc1 v0,f0 ;
# nop` -> `jal pt_rage ; daddu a0,s2,zero ; lw v1,0xC(s2)` (the mul.s after them takes $f0). Release pnach only.
RAGE_SITE, RAGE_ORIG, RAGE_TAIL = 0x00303E90, (0x3C024040, 0x44820000, 0x00000000), (0x0240202D, 0x8E43000C)
# Hanged Man fall (pturn.c pt_hfall, 2026-12-04): statue-death sequence `lui a0,0x002F ; addiu a0,-0x250` (la 0x002EFDB0,
# the fall) -> la pt_hfall; once-per-battle navigator line after it skipped (beqz fp -> b). Release pnach only.
HFALL_LA, HFALL_ORIG = 0x002F130C, (0x3C04002F, 0x2484FDB0)
HFALL_NAVI, HFALL_NAVI_ORIG, HFALL_NAVI_NEW = 0x002F13A4, 0x13C00022, 0x10000022


def ail_new(info, a):
    o, n, kind = AIL_WORDS[a]
    if kind == "word": return n
    v = info["symbols"][n]
    return v if kind == "ptr" else 0x0C000000 | (v >> 2)
EVA_JAL, EVA_JAL_ORIG =0x00309F68, 0x0C0C03D8          # jal 0x00300F60 (getter, k 0xA) -> jal pt_eva
EVA_WORDS = {0x00309F70: (0x0002163C, 0), 0x00309F74: (0x0002163F, 0), 0x00309F80: (0xC78080E0, 0x44820000)}
# DIM MOON: ailment bits (stats +0xC) one of which every enemy gets at the battle start (pturn.c moon_ailments).
# Mapped live 2026-11-13 (slot 1, Thebel 15F, bit set on all enemies, effect on the models): 0x1 Charm (hearts),
# 0x2 Fear (blue wisps; = the vanilla overlevel roll 0x0029B720), 0x4 Panic (stars), 0x8 Distress (blue flames),
# 0x10 Rage (red clouds), 0x20 Freeze (snowflakes), 0x40 Shock (lightning), 0x80 Poison (purple bubbles).
AILMENT_NAMES = {0x1: "Charm", 0x2: "Fear", 0x4: "Panic", 0x8: "Distress", 0x10: "Rage", 0x20: "Freeze",
                 0x40: "Shock", 0x80: "Poison"}
AILMENTS = [0x1, 0x2, 0x4, 0x8, 0x10, 0x20, 0x40, 0x80]
MOON_NAMES = {0: "DIM MOON", 8: "BRIGHT MOON"}
EXCEPT_IDS = []                                   # encounter ids that keep vanilla turns (final boss etc.: TBD)

_info = None
_seen = {}


def load():
    global _info
    if _info is None or _info[0] != os.path.getmtime(JSON):
        d = json.load(open(JSON))
        _info = (os.path.getmtime(JSON), d)
    return _info[1]


def _jal(info):
    return (3 << 26) | (int(info["symbols"]["pt_pick"], 16) >> 2) if isinstance(info["symbols"]["pt_pick"], str) \
        else (3 << 26) | (info["symbols"]["pt_pick"] >> 2)


def _code(info):
    return struct.pack("<%dI" % len(info["words"]), *info["words"])


def _state_block(enable=1):
    b = bytearray(PT_SIZE)
    struct.pack_into("<II", b, 0, PMAGIC, enable)
    struct.pack_into("<I", b, OFF["except_n"], len(EXCEPT_IDS))
    for i, e in enumerate(EXCEPT_IDS[:16]):
        struct.pack_into("<I", b, OFF["excepts"] + 4 * i, e)
    for k, v in list(HUD.items()) + list(BUFF.items()):
        struct.pack_into("<f", b, OFF[k], v)
    return bytes(b)


def _buff_hooked(m, info):
    return m.read32(MULT_SITE) == 0x08000000 | (info["symbols"]["pt_mult"] >> 2)


def _buff_due(m):
    return (m.read32(MULT_SITE) == MULT_ORIG[0] or m.read32(HAS_SITE) == HAS_ORIG[0] or m.read32(TICK_SITE) == TICK_ORIG or m.read32(EVA_JAL) == EVA_JAL_ORIG
            or m.read32(TRES_SITE) == TRES_ORIG[0]
            or m.read32(ACT_SITE) == ACT_ORIG[0] or m.read32(BED_SITE) == BED_ORIG[0]
            or any(m.read32(a) == o for a, (o, n, k) in AIL_WORDS.items())
            or all(m.read32(a) == o for a, (o, n) in CAP_WORDS.items()))


def _buff_unhook(m):
    """VM paused by the caller. Restores the vanilla buff words when they point into a pturn module."""
    if (m.read32(MULT_SITE) >> 26) == 2 and MOD_LO <= (m.read32(MULT_SITE) & 0x3FFFFFF) << 2 < MOD_HI:
        m.write32(MULT_SITE, MULT_ORIG[0]); m.write32(MULT_SITE + 4, MULT_ORIG[1])
    if (m.read32(HAS_SITE) >> 26) == 2 and MOD_LO <= (m.read32(HAS_SITE) & 0x3FFFFFF) << 2 < MOD_HI:
        m.write32(HAS_SITE, HAS_ORIG[0]); m.write32(HAS_SITE + 4, HAS_ORIG[1])
    if (m.read32(TICK_SITE) >> 26) == 3 and MOD_LO <= (m.read32(TICK_SITE) & 0x3FFFFFF) << 2 < MOD_HI:
        m.write32(TICK_SITE, TICK_ORIG)
    for a, (o, n) in CAP_WORDS.items():
        if m.read32(a) == n: m.write32(a, o)
    if (m.read32(EVA_JAL) >> 26) == 3 and MOD_LO <= (m.read32(EVA_JAL) & 0x3FFFFFF) << 2 < MOD_HI:
        m.write32(EVA_JAL, EVA_JAL_ORIG)
        for a, (o, n) in EVA_WORDS.items(): m.write32(a, o)
    if (m.read32(TRES_SITE) >> 26) == 2 and MOD_LO <= (m.read32(TRES_SITE) & 0x3FFFFFF) << 2 < MOD_HI:
        m.write32(TRES_SITE, TRES_ORIG[0]); m.write32(TRES_SITE + 4, TRES_ORIG[1])
    for site, orig in ((ACT_SITE, ACT_ORIG), (BED_SITE, BED_ORIG)):
        if (m.read32(site) >> 26) == 2 and MOD_LO <= (m.read32(site) & 0x3FFFFFF) << 2 < MOD_HI:
            m.write32(site, orig[0]); m.write32(site + 4, orig[1])
    for a, (o, n, kind) in AIL_WORDS.items():               # back to vanilla when it points into a pturn module
        w = m.read32(a)
        tgt = w if kind == "ptr" else ((w & 0x3FFFFFF) << 2 if kind == "jal" else None)
        if (kind == "word" and w == n) or (tgt is not None and MOD_LO <= tgt < MOD_HI): m.write32(a, o)


def _buff_hook(m, info):
    """VM paused by the caller."""
    out = []
    if m.read32(MULT_SITE) == MULT_ORIG[0] and m.read32(MULT_SITE + 4) == MULT_ORIG[1]:
        m.write32(MULT_SITE + 4, 0); m.write32(MULT_SITE, 0x08000000 | (info["symbols"]["pt_mult"] >> 2))
        out.append("buff multiplier hooked")
    if m.read32(HAS_SITE) == HAS_ORIG[0] and m.read32(HAS_SITE + 4) == HAS_ORIG[1]:
        m.write32(HAS_SITE + 4, 0); m.write32(HAS_SITE, 0x08000000 | (info["symbols"]["pt_has"] >> 2))
        out.append("buff check hooked (stack to 3)")
    if m.read32(TICK_SITE) == TICK_ORIG:
        m.write32(TICK_SITE, 0x0C000000 | (info["symbols"]["pt_tick"] >> 2)); out.append("buff tick hooked")
    if all(m.read32(a) == o for a, (o, n) in CAP_WORDS.items()):
        for a, (o, n) in CAP_WORDS.items(): m.write32(a, n)
        out.append("buff cap 3")
    if m.read32(EVA_JAL) == EVA_JAL_ORIG and all(m.read32(a) == o for a, (o, n) in EVA_WORDS.items()):
        for a, (o, n) in EVA_WORDS.items(): m.write32(a, n)
        m.write32(EVA_JAL, 0x0C000000 | (info["symbols"]["pt_eva"] >> 2)); out.append("Cadenza evasion hooked")
    if "pt_tres" in info["symbols"] and m.read32(TRES_SITE) == TRES_ORIG[0] and m.read32(TRES_SITE + 4) == TRES_ORIG[1]:
        m.write32(TRES_SITE + 4, 0); m.write32(TRES_SITE, 0x08000000 | (info["symbols"]["pt_tres"] >> 2))
        out.append("Dragon Eye hooked")
    for site, orig, sym in ((ACT_SITE, ACT_ORIG, "pt_act"), (BED_SITE, BED_ORIG, "pt_bed")):
        if sym in info["symbols"] and m.read32(site) == orig[0] and m.read32(site + 4) == orig[1]:
            m.write32(site + 4, 0); m.write32(site, 0x08000000 | (info["symbols"][sym] >> 2))
            out.append("Dragon Eye " + sym + " hooked")
    if all(s in info["symbols"] for s in ("pt_f10", "pt_aff", "pt_ailapp", "pt_dekx")) and             all(m.read32(a) == o for a, (o, n, k) in AIL_WORDS.items()):
        for a in AIL_WORDS: m.write32(a, ail_new(info, a))
        out.append("SMT V ailment formula hooked")
    return out


def _ee_in_module(m):
    regs = {x["name"]: int(x["value"][-8:], 16) for x in m.call("read_registers", category=0)["data"]["GPR"]["regs"]}
    pc = int(m.status()["pc"], 16)
    return any(MOD_LO <= v < MOD_HI for v in (pc, regs["ra"]))


DRAW_TASK, DRAW_FN = b"2D Draw Pre End", 0x00198B10


def find_task(m, name):
    n, k = m.read32(0x007CE07C), 0
    while 0x00100000 <= n < 0x02000000 and k < 512:
        if m.read_bytes(n, 16).split(bytes(1))[0] == name:
            return n
        n = m.read32(n + 0x40); k += 1
    return None


def game_loaded(m):
    import combat
    return combat.state(m) in ("on", "off", "mixed")


DRAW_FN_SLOT = PT + 0x3F8     # pt_draw's address for fpcam.c pturn_tick (release step 3, 2026-11-18)


def keep(m, enable=True, in_field=False, moon=None, tfloor=False, ee=False):
    """Per keeper tick. Returns a log string when something was written, else ''.
    moon = moon phase 0..15 while roaming a Tartarus floor (fpcam HUD), None elsewhere (no moon effects).
    tfloor = the keeper sees a Tartarus floor (fpcam.field_id, incl. the stairs fallback): pt_day hides the day
    panel on field 0 only then (a memory-card load into Tartarus waits for that task: black screen 2026-11-17)."""
    if not game_loaded(m):
        return ""
    if not ee and m.read32(PT) == PMAGIC and m.read32(PT + OFF["tfloor"]) != (1 if tfloor else 0):
        m.write32(PT + OFF["tfloor"], 1 if tfloor else 0)      # data page (Pt), not code: unpaused is fine
    info = load(); code = _code(info); jal = _jal(info)
    site = m.read32(SITE)
    if site not in (SITE_ORIG, jal):
        if site >> 26 == 3 and MOD_LO <= (site & 0x3FFFFFF) << 2 < MOD_HI:   # older build's entry address
            jal = site
        else:
            return ""                                  # someone else's hook (old build at another address?): leave it
    out = []
    stale = m.read_bytes(info["base"], len(code)) != code
    magic_ok = m.read32(PT) == PMAGIC
    if stale or not magic_ok or site != jal:
        was = m.pause_sync()
        try:
            if stale and site == jal:
                # an older build is live: unhook now (site + HUD task), write it on the next tick when no frame
                # of the old module can still be on the EE stack
                m.write32(SITE, SITE_ORIG)
                if MOD_LO <= (m.read32(NAVI_CALL) & 0x3FFFFFF) << 2 < MOD_HI:
                    m.write32(NAVI_CALL, NAVI_CALL_ORIG); m.write32(NAVI_A3, NAVI_A3_ORIG)
                if MOD_LO <= (m.read32(FUSION_CALL) & 0x3FFFFFF) << 2 < MOD_HI:
                    m.write32(FUSION_CALL, FUSION_ORIG)
                if _day_hooked_old(m):
                    m.write_bytes(DAY_SITE, struct.pack("<2I", *DAY_ORIG))
                t = find_task(m, DRAW_TASK)
                if t is not None and MOD_LO <= m.read32(t + 0x34) < MOD_HI:
                    m.write32(t + 0x34, DRAW_FN)
                _buff_unhook(m)
                return "old build unhooked (swap next tick)"
            if stale:
                m.write_bytes(info["base"], code); out.append("module written")
            if not magic_ok:
                m.write_bytes(PT, _state_block(1 if enable else 0)); out.append("state initialised")
            if site != jal:
                m.write32(SITE, jal); out.append("pick hooked")
            nj = (3 << 26) | (info["symbols"]["pt_navi"] >> 2)
            if m.read32(NAVI_A3) == NAVI_A3_ORIG and m.read32(NAVI_CALL) == NAVI_CALL_ORIG:
                m.write32(NAVI_A3, NAVI_A3_NEW); m.write32(NAVI_CALL, nj); out.append("navigator lines cut")
            if m.read32(FUSION_CALL) == FUSION_ORIG:
                m.write32(FUSION_CALL, (3 << 26) | (info["symbols"]["pt_fusion"] >> 2)); out.append("fusion gated")
            out += _buff_hook(m, info)
        finally:
            if not was: m.resume()
    if m.read32(PT) == PMAGIC and m.read32(PT + OFF["hud_x"]) in (0, 0x42200000, 0xBF800000):      # state block from an older build
        for k, v in HUD.items():
            m.write_bytes(PT + OFF[k], struct.pack("<f", v))
    if m.read32(SITE) == jal and not stale and struct.unpack("<2I", m.read_bytes(DAY_SITE, 8)) == DAY_ORIG:
        m.code_write(DAY_SITE, struct.pack("<2I", *_day_words(info)))   # paused write (code)
        out.append("day panel gated")
    if m.read32(SITE) == jal and not stale and _buff_due(m):     # module live, buff words still vanilla
        was = m.pause_sync()
        try:
            out += _buff_hook(m, info)
        finally:
            if not was: m.resume()
    if m.read32(PT) == PMAGIC:
        for k, v in BUFF.items():
            if m.read_bytes(PT + OFF[k], 4) != struct.pack("<f", v):
                m.write_bytes(PT + OFF[k], struct.pack("<f", v))
    if m.read32(PT) == PMAGIC and m.read32(SITE) == jal and not stale:
        if m.read32(DRAW_FN_SLOT) != info["symbols"]["pt_draw"]:
            m.write32(DRAW_FN_SLOT, info["symbols"]["pt_draw"])      # (ee: fpcam.c hooks the HUD task with it)
    elif m.read32(DRAW_FN_SLOT):
        m.write32(DRAW_FN_SLOT, 0)                 # module not (yet) the current build: no hook into it
    t = find_task(m, DRAW_TASK) if not ee else None   # HUD: task fn pointer (data) -> pt_draw
    if t is not None and m.read32(t + 0x34) == DRAW_FN and m.read32(SITE) == jal:
        m.write32(t + 0x34, info["symbols"]["pt_draw"]); out.append("HUD task hooked")
    # a new battle can get the SAME battle object address (and unit addresses) as the last one: c_pick's
    # `B != P->battle` missed it and the new battle went on with the old phase (1 icon left = "hero only" first
    # phase, user 2026-11-13, B 017A25B0 twice). The C side never runs between battles: free roam clears it here.
    if in_field and not ee and m.read32(PT) == PMAGIC:   # moon effects for the next battle (pturn.c c_pick)
        want_moon = (0x100 | (moon & 15)) if moon is not None else 0
        if m.read32(PT + OFF["moon"]) != want_moon:
            m.write32(PT + OFF["moon"], want_moon)
        ail = struct.pack("<I%dI" % len(AILMENTS[:8]), len(AILMENTS[:8]), *AILMENTS[:8])
        if m.read_bytes(PT + OFF["ail_n"], len(ail)) != ail:
            m.write_bytes(PT + OFF["ail_n"], ail)
    if in_field and m.read32(PT) == PMAGIC and m.read32(PT + OFF["battle"]) != 0 and not ee:
        m.write32(PT + OFF["battle"], 0)
    if in_field:
        _seen.pop("battle", None)                  # log the next battle even at the same address
    B = m.read32(0x007CE3EC)                       # log each new battle's encounter id (exception list)
    if 0x00100000 <= B < 0x02000000 and (m.read32(B + 0x248) & 1):
        e = m.read32(B + 0xBBC)
        enc = m.read32(e + 8) & 0xFFFF if 0x00100000 <= e < 0x02000000 else 0xFFFF
        if _seen.get("battle") != (B, enc):
            _seen["battle"] = (B, enc)
            mo = m.read32(PT + OFF["moon"])
            ms = (" moon %s" % MOON_NAMES.get(mo & 15, "%d/16" % (mo & 15))) if mo & 0x100 else ""
            out.append("battle %08X key id 0x%X%s%s" % (B, enc, ms, " (exception: vanilla turns + navigator)" if enc in EXCEPT_IDS else ""))
    want = 1 if enable else 0
    if not ee and m.read32(PT + OFF["enable"]) != want:
        m.write32(PT + OFF["enable"], want); out.append("enable=%d" % want)
    return ", ".join(out)


def uninstall(m):
    info = load()
    if _day_hooked_old(m):
        m.code_write(DAY_SITE, struct.pack("<2I", *DAY_ORIG))
    t = find_task(m, DRAW_TASK)
    if t is not None and m.read32(t + 0x34) == info["symbols"]["pt_draw"]:
        m.write32(t + 0x34, DRAW_FN)
    was = m.pause_sync()
    try:
        if m.read32(SITE) == _jal(info):
            m.write32(SITE, SITE_ORIG)
        if MOD_LO <= (m.read32(NAVI_CALL) & 0x3FFFFFF) << 2 < MOD_HI:
            m.write32(NAVI_CALL, NAVI_CALL_ORIG); m.write32(NAVI_A3, NAVI_A3_ORIG)
        if MOD_LO <= (m.read32(FUSION_CALL) & 0x3FFFFFF) << 2 < MOD_HI:
            m.write32(FUSION_CALL, FUSION_ORIG)
        _buff_unhook(m)
    finally:
        if not was: m.resume()


def status(m):
    g = lambda k: m.read32(PT + OFF[k])
    s = lambda v: v - (1 << 32) if v & 0x80000000 else v
    print("site %08X  magic %08X enable %d battle %08X vanilla %d started %d side %s full %d half %d max %d "
          "picks %d phases %d last_result %d last %08X draws %d navi_cut %d key %X sounds %d" % (
              m.read32(SITE), g("magic"), g("enable"), g("battle"), g("vanilla"), g("started"),
              ("party", "enemies")[g("side") & 1], s(g("full")), s(g("half")), g("icons_max"), g("picks"),
              g("phases"), g("last_result"), g("last"), g("draws"), g("navi_cut"), g("key"), g("sounds")))
    print("dbg target %08X landed/tried %04X aff %X hit %X -> %d" % tuple(m.read32(PT + 0xE4 + 4 * i) for i in range(5)))
    print("buffs: mult %08X tick %08X cap %s  phase ticks %d expired %d" % (m.read32(MULT_SITE), m.read32(TICK_SITE),
          "3" if all(m.read32(a) == n for a, (o, n) in CAP_WORDS.items()) else "vanilla", g("buf_ticks"), g("buf_exp")), "eva %08X calls %d" % (m.read32(EVA_JAL), g("eva_calls")),
          "has %08X calls %d" % (m.read32(HAS_SITE), m.read32(PT + 0x3F4)))
    n = g("norder")
    print("order", " ".join("%08X" % m.read32(PT + OFF["order"] + 4 * i) for i in range(min(n, 12))),
          "idx", s(g("idx")))


if __name__ == "__main__":
    m = connect()
    a = sys.argv[1] if len(sys.argv) > 1 else "status"
    if a in ("install", "on"):
        print(keep(m, True) or "nothing to do")
    elif a == "off":
        print(keep(m, False) or "nothing to do")
    elif a == "reload":                            # new build on a live game: unhook, drain, write, hook
        import time
        uninstall(m); time.sleep(0.3); print(keep(m, True))
    elif a == "uninstall":
        uninstall(m); print("unhooked")
    status(m)
