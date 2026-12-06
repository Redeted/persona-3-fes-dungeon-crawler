"""Persona-1-style combat patches (no knock-downs), applied by the fpcam keeper in every battle (like party.py).

Research: see the respective notes file. Status word = battle stats block (actor+0xA2C) +0xC; DOWN = 0x00100000.
1. KNOCKDOWN decision: damage function 0x002D6620 stores 0x0030B130's result (weakness / critical knock-down) at
   0x21C(sp) (0x002D6C18; 0x002D6C7C = special encounter 0x1A5). Stored as 0 instead: no DOWN added to the target
   entry (0x002D7194) and the knock-down counter 0x270(sp) never rises -> no One More, no All-out Attack.
   0x218(sp) (0x002D6C3C, from 0x0030B210: critical knock-down) -> entry flag 4 and 0x220(sp) |= 2: also 0.
2. RESULT RECORDS: the apply function 0x002D79A0 tested record+0x10 & DOWN (unit flag +0x18 |= 0x2000) and later
   ORs record+0x10 into the status (0x002D7B08 -> 0x003004F0). Rewritten to clear DOWN from record+0x10 first:
   no unit ever goes DOWN from an action result (also the melee fumble "MISS" fall, which comes through a record
   for the attacker itself, and enemy hits on party weaknesses).
Writes only while the VM is paused and only when every word is retail or patched (never on a BIOS/other game).
3. Critical parity: see WORDS (enemy x0.8 base, party-only bonuses and the party-only hit-type-8 roll removed).
usage: combat.py [on|off|status]"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect

# address: (retail, patched)
WORDS = {
    0x002D6C18: (0xAFA2021C, 0xAFA0021C),   # sw v0,0x21C(sp) -> sw zero  (weak/crit knock-down decision)
    0x002D6C7C: (0xAFA2021C, 0xAFA0021C),   # same, special-encounter path
    0x002D6C3C: (0xAFA20218, 0xAFA00218),   # sw v0,0x218(sp) -> sw zero  (critical knock-down 0x0030B210)
    # apply 0x002D79A0: after `lw v1,0x10(s4)` (0x002D7A58): record+0x10 &= ~DOWN
    0x002D7A5C: (0x3C020010, 0x3C02FFEF),   # lui v0,0x0010        -> lui v0,0xFFEF
    0x002D7A60: (0x00621024, 0x3442FFFF),   # and v0,v1,v0         -> ori v0,v0,0xFFFF
    0x002D7A64: (0x10400004, 0x00621824),   # beqz v0,+4           -> and v1,v1,v0
    0x002D7A68: (0x00000000, 0xAE830010),   # nop                  -> sw v1,0x10(s4)
    0x002D7A6C: (0x96620018, 0x00000000),   # lhu v0,0x18(s3)      -> nop
    0x002D7A70: (0x34422000, 0x00000000),   # ori v0,0x2000        -> nop
    0x002D7A74: (0xA6620018, 0x00000000),   # sh v0,0x18(s3)       -> nop
    # 3. CRITICAL PARITY (user 2026-11-13: "remove the extras"; see the respective notes file). Hit-type roll
    #    0x0030A740: both sides keep skill crit value x Luck ratio, Sharp Student / Apt Pupil, target ailment bonuses
    #    and the two attacker buff bonuses. Removed:
    0x0030CDC4: (0x1040001A, 0x00000000),   # base formula 5 (Normal table): enemy branch (x0.8) -> party path
    0x0030E044: (0x1040001A, 0x00000000),   # same, formula table used with flag 0x1311
    0x0030F2A4: (0x1040001A, 0x00000000),   # same, formula table used with flag 0x1319
    0x0030ABF8: (0x2631000F, 0x00000000),   # party-only +15 (condition == 2)
    0x0030AC6C: (0x26310005, 0x00000000),   # party-only +5  (0x00300750(char, 0x43))
    0x0030ACA4: (0x2631000A, 0x00000000),   # party-only +10 (0x44)
    0x0030ACDC: (0x2631000F, 0x00000000),   # party-only +15 (0x45)
    0x0030ADEC: (0x10400037, 0x10000037),   # party-only second roll (hit type 8): beqz -> b (never)
}
SENTINELS = (0x002D6C18, 0x002D6C3C, 0x002D7A5C)


def state(m):
    cur = {a: m.read32(a) for a in WORDS}
    if all(cur[a] == WORDS[a][1] for a in WORDS): return "on"
    if all(cur[a] == WORDS[a][0] for a in WORDS): return "off"
    if all(cur[a] in WORDS[a] for a in WORDS): return "mixed"
    return "foreign"


def _write(m, k):
    was = m.pause_sync()                     # game code: only with the VM really paused
    try:
        for a in sorted(WORDS):
            m.write32(a, WORDS[a][k])
    finally:
        if not was: m.resume()


def keep(m):
    """Per keeper tick: re-apply after boots / state loads. True if written."""
    if all(m.read32(a) == WORDS[a][1] for a in WORDS):   # every word (new patches reach live sessions)
        return False
    if state(m) in ("off", "mixed"):
        _write(m, 1)
        return True
    return False


if __name__ == "__main__":
    m = connect()
    act = sys.argv[1] if len(sys.argv) > 1 else "status"
    st = state(m)
    if act == "on" and st in ("off", "mixed"): _write(m, 1)
    elif act == "off" and st in ("on", "mixed"): _write(m, 0)
    print("combat patches:", st, "->", state(m))
