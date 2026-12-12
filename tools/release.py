"""Release route A (2026-11-18): everything the keeper does, as one pnach (see the respective notes file).

  python -I tools/release.py build     write build/release/94A82AAA_P3FES_Tartarus.pnach + a report of what is
                                       still keeper-only (dynamic jobs that need EE code first)
  python -I tools/release.py check     compare every static word with live RAM (keeper running = the oracle):
                                       a mismatch means the generator and the keeper disagree

Pnach rules (PCSX2 applies patch=1 words every vsync, writing only words that differ):
  * patch=1: game-code patches and our module code + rodata (heals old savestates, never changes at run time)
  * patch=0: mutable blocks (fpcam cfg, pturn Pt) with their boot defaults, written once at boot. A patch=1 line on
    data the code changes would reset it every frame.
  * DYNAMIC (not emitted): words the keeper toggles by the gate (Dark Hour / Tartarus floor / 4/20) or that live in
    heap objects (camera callbacks, render callbacks, task function pointers). Each needs the EE to do it itself
    (self-gating stubs) before the release works without the keeper.
Do NOT install the generated pnach while iterating with the keeper (BUILDING.md: a pnach rewrites code every vsync).
"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import party, combat, notired, pturn, fpcam   # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "build", "release")
PNACH = os.path.join(OUT_DIR, "94A82AAA_P3FES_Tartarus.pnach")
VERSION = "0.2.4"


def _module(name):
    import json
    return json.load(open(os.path.join(ROOT, name, name + ".json")))


def _code_words(info):
    """(addr, word) for .text + .rodata only (cfg/data excluded)"""
    n = (info["sizes"].get(".text", 0) + info["sizes"].get(".rodata", 0) + 3) // 4
    return [(info["base"] + 4 * i, w) for i, w in enumerate(info["words"][:n])]


# fusion picker hooks: (site, vanilla word, module symbol, note)
FUSION_HOOKS = (
    (0x003D7A8C, 0x0C0F5D3C, "fu_head", "inheritance jal 0x003D74F0 -> fu_head (record + forced choice)"),
    (0x003D0440, 0x0C0F81A0, "fu_draw", "fclCombineDraw jal 0x003E0680 -> fu_draw (prompt + picker)"),
    (0x001035B8, 0x0C040C44, "fu_pad", "pad update per port jal 0x00103110 -> fu_pad (picker input, reroll)"))


HEAP_END = 0x01F00000     # newlib heap limit = bottom of our module band (fpcam base)
HEAPCAP_SITE = 0x005038B0 # sbrk: jal 0x00503140 (EndOfHeap); delay slot addu s0, v0, a0 (v0 = old break there)
HEAPCAP_ORIG = (0x0C140C50, 0x00448021)
# Refusal counter (2026-12-09): the limit test lives in a stub that also counts refusals (debug, read from RAM).
# Stub in the free page after gridb's code (gridb ends ~0x01F50F74; dev-only previews start at 0x01F52000); its
# two data words in the cfg page tail (free between ABYSS_ON 0x01F13F14 and TM 0x01F13F20; data page, no code).
HEAPCAP_STUB = 0x01F51F80
HEAPCAP_CNT, HEAPCAP_LAST = 0x01F13F18, 0x01F13F1C   # refusals, last refused increment (bytes)
HEAPCAP_NEW = (0x00448021,                      # addu s0, v0, a0   (new break, BEFORE the call; was the delay slot)
               0x0C000000 | (HEAPCAP_STUB >> 2))  # jal stub (delay slot = the game's sltu v0, v0, s0: overwritten)
HEAPCAP_STUB_WORDS = [                          # returns v0 = 1 if the new break s0 passes HEAP_END; ra is restored
    0x3C010000 | (HEAP_END >> 16),              # lui   at, 0x01F0        by sbrk's epilogue; only at/v0/v1 touched
    0x0030102B,                                 # sltu  v0, at, s0
    0x10400006,                                 # beqz  v0, done
    0x3C010000 | ((HEAPCAP_CNT + 0x8000) >> 16),  # lui at, hi(counters)
    0x8C230000 | (HEAPCAP_CNT & 0xFFFF),        # lw    v1, lo(cnt)(at)
    0x00000000,                                 # nop
    0x24630001,                                 # addiu v1, v1, 1
    0xAC230000 | (HEAPCAP_CNT & 0xFFFF),        # sw    v1, lo(cnt)(at)
    0xAC240000 | (HEAPCAP_LAST & 0xFFFF),       # sw    a0, lo(last)(at)  (sbrk's increment)
    0x03E00008,                                 # done: jr ra
    0x00000000]                                 # nop

# Ailment / instakill boost passives x1.5 (user 2026-12-10: x1.25 was too weak to earn a skill slot). The roll
# 0x00305970 multiplies f20 by 1.25f (lui v0, 0x3FA0; mtc1; mul.s f20) per passive: Charm / Poison / Distress /
# Panic / Fear / Rage Boost 0x250-0x255 (only the one matching the ailment), Hama / Mudo Boost 0x257 / 0x258, then
# Ailment Boost 0x256 on top (stacks: x2.25 with a matching boost). Elemental damage boosts are elsewhere (unchanged).
BOOST_SITES = (0x00305D90, 0x00305DC0, 0x00305DF0, 0x00305E20, 0x00305E50, 0x00305E80,   # 0x250-0x255
               0x00305EB0, 0x00305EE0,                                                   # 0x257, 0x258
               0x00305F10)                                                               # 0x256 Ailment Boost
BOOST_ORIG, BOOST_NEW = 0x3C023FA0, 0x3C023FC0   # lui v0, 0x3FA0 (1.25f) -> 0x3FC0 (1.5f)

SHADOW = 0x01F3FC00      # fpcam.c band_ok: checksummed copy of the boot blocks (top of pturn's band)
SH_MAGIC = 0x31444853     # 'SHD1'


def shadow_words(cfg_words, pt_words):
    """fpcam.c band_ok (2026-11-27): anime cutscene buffers can overwrite cfg / Pt (patch=0 boot data); this copy is
    patch=1, so the EE can rebuild them once the movie task is gone. Same sum as the C side."""
    nc, np_ = len(cfg_words), len(pt_words)
    s = (SH_MAGIC ^ nc ^ np_) & 0xFFFFFFFF
    for w in list(cfg_words) + list(pt_words):
        s = ((((s << 1) | (s >> 31)) & 0xFFFFFFFF) + w) & 0xFFFFFFFF
    return [SH_MAGIC, nc, np_, s] + list(cfg_words) + list(pt_words)


def collect(no_pturn=False):
    """[(group, mode, addr, word, note)]; mode 1 = every vsync, 0 = once at boot"""
    out = []
    add = lambda g, mode, a, w, note="": out.append((g, mode, a, w & 0xFFFFFFFF, note))
    # --- static game-code patches (keeper applies them unconditionally) ---
    for a in party.CAVES + sorted(set(party.PATCH) - set(party.CAVES)):
        add("party control (TGE)", 1, a, party.PATCH[a])
    for a in sorted(combat.WORDS):
        add("combat (no knock-downs, crit parity)", 1, a, combat.WORDS[a][1])
    for a, _, new in notired.CODE:
        add("No More Tired (code)", 1, a, new)
    for a in notired.WORDS:
        add("No More Tired (condition words, Cooper941's cheat)", 1, a, 0)
    # heap cap (2026-12-09): crt0 SetupHeap(0x009ACC80, -1) ends the newlib heap at the main stack (0x01F60000), so
    # the top 384 KB of the heap IS our module band. A field texture dict placed at the heap top once reached
    # 0x01F08F08 over fpcam's code and the game crashed. newlib sbrk (0x00503860) compares the new break with
    # EndOfHeap (syscall 0x3E, its only call site): the limit is 0x01F00000 instead, so malloc returns NULL there.
    g = "heap cap (newlib heap ends below the module band)"
    add(g, 1, HEAPCAP_SITE, HEAPCAP_NEW[0], "sbrk: new break first (was the jal's delay slot)")
    add(g, 1, HEAPCAP_SITE + 4, HEAPCAP_NEW[1], "sbrk: jal heap-cap stub instead of EndOfHeap")
    for i, w in enumerate(HEAPCAP_STUB_WORDS):
        add(g, 1, HEAPCAP_STUB + 4 * i, w, "stub: limit 0x%08X, counts refusals" % HEAP_END if i == 0 else "")
    add(g, 0, HEAPCAP_CNT, 0, "refusal counter (debug)")
    add(g, 0, HEAPCAP_LAST, 0, "last refused increment")
    for i, a in enumerate(BOOST_SITES):
        add("ailment boosts x1.5", 1, a, BOOST_NEW, "boost passive 0x%03X: 1.25f -> 1.5f" % (0x250, 0x251, 0x252,
            0x253, 0x254, 0x255, 0x257, 0x258, 0x256)[i])
    # --- pturn: module first, then the hooks into it ---
    pi = _module("pturn")
    sym = lambda k: int(pi["symbols"][k], 16) if isinstance(pi["symbols"][k], str) else pi["symbols"][k]
    for a, w in _code_words(pi):
        add("pturn module", 1, a, w)
    pt_words = struct.unpack("<%dI" % (pturn.PT_SIZE // 4), pturn._state_block(1))
    for a, w in zip(range(pturn.PT, pturn.PT + pturn.PT_SIZE, 4), pt_words):
        add("pturn state Pt (boot defaults)", 0, a, w)
    pt_end = pi["base"] + pi["sizes"].get(".text", 0) + pi["sizes"].get(".rodata", 0)
    if pt_end > SHADOW:
        sys.exit("pturn code ends at 0x%08X, over the heal shadow at 0x%08X" % (pt_end, SHADOW))
    J, JAL = lambda s: 0x08000000 | (sym(s) >> 2), lambda s: 0x0C000000 | (sym(s) >> 2)
    hooks = [(pturn.SITE, JAL("pt_pick"), "battle actor pick"),
             (pturn.NAVI_A3, pturn.NAVI_A3_NEW, "navigator lines"), (pturn.NAVI_CALL, JAL("pt_navi"), ""),
             (pturn.FUSION_CALL, JAL("pt_fusion"), "fusion gate"),
             (pturn.DAY_SITE, J("pt_day"), "day panel gate"), (pturn.DAY_SITE + 4, 0, ""),
             (pturn.MULT_SITE, J("pt_mult"), "buff multiplier"), (pturn.MULT_SITE + 4, 0, ""),
             (pturn.HAS_SITE, J("pt_has"), "buff check"), (pturn.HAS_SITE + 4, 0, ""),
             (pturn.TICK_SITE, JAL("pt_tick"), "buff tick"),
             (pturn.TRES_SITE, J("pt_tres"), "Dragon Eye: AI target resolver"), (pturn.TRES_SITE + 4, 0, ""),
             (pturn.ACT_SITE, J("pt_act"), "Dragon Eye: AI action setter"), (pturn.ACT_SITE + 4, 0, ""),
             (pturn.BED_SITE, J("pt_bed"), "Dragon Eye: skill animation file"), (pturn.BED_SITE + 4, 0, ""),
             (pturn.ARROW_CALL1, JAL("pt_arrow"), "buff arrows (target panel)"), (pturn.ARROW_CALL2, 0, ""),
             (pturn.CHKTURN_SLOT, sym("pt_chkturn"), "AI_CHK_TURN native -> Press Turn first action"),
             (pturn.WHEEL_SLOT, sym("pt_wheel"), "Wheel of Fortune native -> Dragon / Beast Eye first"),
             (pturn.TMINE_SLOT, sym("pt_tmine"), "AI target MINE -> Dragon Eye / swap commit"),
             (pturn.TMYAI_SLOT, sym("pt_tmyai"), "AI target MYAI -> Dragon Eye / swap commit")]
    hooks += [(a, JAL("pt_sel"), "New Game difficulty: HARD only (selection start)") for a in pturn.SEL_SITES]
    hooks += [(pturn.WEAK_SITE, JAL("pt_wk"), "weakness damage: reduced Weak -> default (affinity getter)"),
              (pturn.WEAK_SITE + 4, pturn.WEAK_ORIG[0], "")]
    hooks += [(pturn.ESC_SITE, JAL("pt_esc"), "Red Shadows: certain escape (party escape roll)")]
    hooks += [(a, JAL("pt_moon"), "Getsu-ei / Zan-ei: Tartarus moon instead of the calendar") for a in pturn.MOON_SITES]
    hooks += [(a, JAL("pt_psnst"), "guardian Poison: gone at its 2nd enemy turn (turn-start BAD check)") for a in pturn.PSNST_SITES]
    hooks += [(a, JAL("pt_psndmg"), "guardian Poison: damage once per enemy turn (poison check)") for a in pturn.PSNDMG_SITES]
    hooks += [(pturn.RAGE_SITE, JAL("pt_rage"), "guardian Rage: damage taken x1.5 (was x3, damage calc)"),
              (pturn.RAGE_SITE + 4, pturn.RAGE_TAIL[0], ""), (pturn.RAGE_SITE + 8, pturn.RAGE_TAIL[1], "")]
    hf = sym("pt_hfall")
    hooks += [(pturn.HFALL_LA, 0x3C040000 | ((hf + 0x8000) >> 16), "Hanged Man fall -> all stats -1 + banner (no DOWN)"),
              (pturn.HFALL_LA + 4, 0x24840000 | (hf & 0xFFFF), ""),
              (pturn.HFALL_NAVI, pturn.HFALL_NAVI_NEW, "Hanged Man fall: navigator line skipped")]
    hooks += [(pturn.COND_SITE, J("pt_cond"), "nurse's office: hero reads Tired in comu_health_room (request 16)"),
              (pturn.COND_SITE + 4, pturn.COND_ORIG[0], "")]
    hooks += [(a, n, "buff cap 3") for a, (o, n) in sorted(pturn.CAP_WORDS.items())]
    hooks += [(a, n, "Cruel Attack / Vile Assault: bonus vs any ailment (was Down)") for a, (o, n) in sorted(pturn.AILBONUS_WORDS.items())]
    hooks += [(a, n, "Stagnant Air: ailment chance x2 (was x1.5)") for a, (o, n) in sorted(pturn.STAGNANT_WORDS.items())]
    hooks += [(a, n, "target panel always on (Support Scan gate)") for a, (o, n) in sorted(pturn.SCAN_WORDS.items())]
    hooks += [(a, n, "Cadenza evasion") for a, (o, n) in sorted(pturn.EVA_WORDS.items())]
    hooks += [(pturn.EVA_JAL, JAL("pt_eva"), "Cadenza evasion")]
    hooks += [(a, pturn.ail_new({"symbols": {k: sym(k) for k in ("pt_f10", "pt_aff", "pt_ailapp", "pt_dekx")}}, a), "SMT V ailments")
              for a in sorted(pturn.AIL_WORDS)]
    for a, w, note in hooks:
        add("pturn hooks", 1, a, w, note)
    # pt_draw's address for fpcam.c pturn_tick (HUD task hook); constant, in the Pt data page (no code there)
    add("pturn hooks", 1, pturn.DRAW_FN_SLOT, sym("pt_draw"), "pt_draw for fpcam.c pturn_tick")
    # --- fpcam / bdrop modules (their hooks are still dynamic, see DYNAMIC) ---
    fi = _module("fpcam")
    for a, w in _code_words(fi):
        add("fpcam module", 1, a, w)
    cfg = fi["symbols"]["cfg"]
    nc = fi["sizes"].get(".cfg", 0) // 4
    cfg_words = [fi["words"][(cfg - fi["base"]) // 4 + i] for i in range(nc)]
    for i, w in enumerate(cfg_words):
        add("fpcam cfg (boot defaults)", 0, cfg + 4 * i, w)
    sh = shadow_words(cfg_words, [] if no_pturn else pt_words)
    if SHADOW + 4 * len(sh) > 0x01F40000:
        sys.exit("heal shadow too big (%d words)" % len(sh))
    for i, w in enumerate(sh):
        add("band heal shadow (cfg + Pt boot copy, fpcam.c band_ok)", 1, SHADOW + 4 * i, w)
    # pad hook: permanent since the EE gate (fpcam.c gate_tick, 2026-11-18); it also switches the swing / battle
    # start type / full party words itself, so those are in neither list
    add("fpcam hooks", 1, fpcam.PAD_HOOK, (3 << 26) | (fi["symbols"]["fp_padread"] >> 2), "pad read -> fp_padread (EE gate)")
    for a, w in _code_words(_module("bdrop")):
        add("bdrop module", 1, a, w)
    # grid builder: own module since 2026-11-29 (fpcam.c gb_tick calls it through its 'GBM1' header)
    gi = _module("gridb")
    if gi["base"] != 0x01F46000 or (lambda v: int(v, 16) if isinstance(v, str) else v)(gi["symbols"]["gb_head"]) != 0x01F46000:
        sys.exit("gridb module not at 0x01F46000 (fpcam.c GB_MOD)")
    for a, w in _code_words(gi):
        add("gridb module", 1, a, w)
    gend = gi["base"] + gi["sizes"].get(".text", 0) + gi["sizes"].get(".rodata", 0)
    if gend > (HEAPCAP_STUB & ~0xFFF):
        sys.exit("gridb code ends at 0x%08X, in the heap-cap stub's page 0x%08X" % (gend, HEAPCAP_STUB & ~0xFFF))
    # chosen skill inheritance (fusion picker, 2026-12-11): module in the band's free tail above the heap-cap stub's
    # page, its data page FU_DATA 0x01F5A000 (no defaults: the module sets its magic itself)
    fu = _module("fusion")
    fs = lambda k: (lambda v: int(v, 16) if isinstance(v, str) else v)(fu["symbols"][k])
    if fu["base"] != 0x01F52000 or fs("fu_head") != 0x01F52000:
        sys.exit("fusion module not at 0x01F52000")
    fend = fu["base"] + fu["sizes"].get(".text", 0) + fu["sizes"].get(".rodata", 0)
    if fend > 0x01F5A000:
        sys.exit("fusion code ends at 0x%08X, in its data page 0x01F5A000" % fend)
    for a, w in _code_words(fu):
        add("fusion module", 1, a, w)
    for a, orig, sym_, note in FUSION_HOOKS:
        add("fusion hooks", 1, a, (3 << 26) | (fs(sym_) >> 2), note)
    return out


DYNAMIC = []          # every keeper job runs on the EE since 2026-11-18 (verified through a full playthrough)


def build():
    rows = collect(no_pturn="--no-pturn" in sys.argv)
    out_path = PNACH
    if "--no-pturn" in sys.argv:
        # DEV build (2026-11-24, Dragon Eye iterations): no pturn words, so `tools/pturn.py reload` can swap pturn
        # builds live (a patch=1 pnach would write the old module back). Install it under the release name, reboot.
        rows = [r for r in rows if not r[0].startswith("pturn")]
        out_path = PNACH.replace(".pnach", ".dev_no_pturn.pnach")
    seen = {}
    for g, mode, a, w, _ in rows:
        if a in seen and seen[a] != w:
            sys.exit("conflict at 0x%08X: %08X vs %08X" % (a, seen[a], w))
        seen[a] = w
    for mi_lo, mi_hi in ((0x009D0300, 0x009D2778),):     # Manual Inheritance cave (heap): never write there
        bad = [a for a in seen if mi_lo <= a < mi_hi]
        if bad:
            sys.exit("writes into Manual Inheritance's cave: %s" % ", ".join("%08X" % a for a in bad[:5]))
    os.makedirs(OUT_DIR, exist_ok=True)
    L = ["gametitle=Shin Megami Tensei: Persona 3 FES (SLUS-21621) [94A82AAA]",
         "comment=First-person Tartarus (P1-style grid, Press Turn, moon phases) v%s. Generated by tools/release.py." % VERSION,
         "comment=Vanilla ISO, no keeper needed. Save on the memory card: savestates do not survive a new version.", ""]
    last = None
    for g, mode, a, w, note in rows:
        if g != last:
            L += ["", "// --- %s ---" % g]; last = g
        L.append("patch=%d,EE,%08X,word,%08X%s" % (mode, a, w, (" // " + note) if note else ""))
    open(out_path, "w", newline="\n").write("\n".join(L) + "\n")
    groups = {}
    for g, mode, *_ in rows:
        groups[g] = groups.get(g, 0) + 1
    print("wrote %s: %d words" % (os.path.relpath(out_path, ROOT), len(rows)))
    for g, n in groups.items():
        print("  %5d  %s" % (n, g))
    if DYNAMIC:
        print("still keeper-only (need EE code before the pnach can replace the keeper):")
        for what, how in DYNAMIC:
            print("  - %s: %s" % (what, how))


def check():
    from emu import connect
    m = connect()
    rows = collect()
    bad, by = 0, {}
    # read module ranges in bulk
    cache = {}
    def rd(a):
        page = a & ~0xFFF
        if page not in cache:
            cache[page] = m.read_bytes(page, 0x1000)
        return struct.unpack_from("<I", cache[page], a - page)[0]
    for g, mode, a, w, note in rows:
        cur = rd(a)
        if mode == 1 and cur != w:
            by.setdefault(g, []).append((a, cur, w)); bad += 1
    for g in [g for g, l in by.items() if g.endswith(" module") and all(cur == 0 for _, cur, _ in l)]:
        n = len(by.pop(g)); bad -= n
        print("  %s: not in RAM (keeper installs it only on a gated Tartarus floor): %d words skipped" % (g, n))
    print("%d patch=1 words checked against live RAM, %d differ" % (sum(1 for r in rows if r[1] == 1), bad))
    for g, l in by.items():
        print("  %s: %d differ, first %s" % (g, len(l), ", ".join("%08X=%08X want %08X" % x for x in l[:3])))
    return bad


if __name__ == "__main__":
    act = sys.argv[1] if len(sys.argv) > 1 else "build"
    if act == "build":
        build()
    elif act == "check":
        sys.exit(1 if check() else 0)
    else:
        sys.exit(__doc__)
