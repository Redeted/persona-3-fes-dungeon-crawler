"""No More Tired (Cooper941's FES cheat, root 94A82AAA.no_more_tired.pnach), applied by the fpcam keeper.

The pnach writes 0 every vsync to each party member's condition word (stats block +0x4C: protagonist 0x0083626C,
Yukari 0x0083405C, Junpei 0x00834A88, ...). The keeper checks every tick (0.5 s) and zeroes any word that is not
0: condition only changes at day/battle transitions, so the 0.5 s granularity is harmless. Data only (no code).
The condition value also feeds the party-only +15 crit term in 0x0030A740 (0x0016C920(id) == 2): see
the respective notes file. Only runs when the game's code is in RAM (combat/party words retail or patched).
Code patches (2026-11-09): zeroing afterwards is too late in battle. The battle-end condition roll (loop at
0x0029D334, chance table by current condition at 0x007B7C30) calls SetCondition 0x0016D6B0(member, 5) and right
after 0x0029A1D0(unit) = the in-battle reaction (Yukari's tired animation after a guardian fight, slot 5). So:
  0x0029D4B4 beq v1,s2 -> b       : the roll never changes a condition (no call, no reaction)
  0x0016D6D4 dmove s3,a1 -> s3,zero: SetCondition always stores 0 (field/script callers too; same result as the
                                     cheat, which forces 0 anyway). The word polling stays as a backstop.
Written with the VM paused (emu.code_write), only over the retail words.
usage: notired.py [status|apply]"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect

WORDS = (0x0083626C, 0x00834A88, 0x0083405C, 0x00834724, 0x00835150, 0x00835B7C, 0x008343C0, 0x008354B4, 0x00835818)


def game_loaded(m):
    import combat
    return combat.state(m) in ("on", "off", "mixed")


CODE = ((0x0029D4B4, 0x10720008, 0x10000008),       # battle-end roll: beq v1,s2,+8 -> b +8
        (0x0016D6D4, 0x00A0982D, 0x0000982D))       # SetCondition: dmove s3,a1 -> dmove s3,zero


def keep(m, check_game=True):
    """Apply the code patches and zero every non-zero condition word. Returns the number written."""
    if check_game and not game_loaded(m):
        return 0
    n = 0
    for a, orig, new in CODE:
        if m.read32(a) == orig:
            m.code_write(a, new.to_bytes(4, "little")); n += 1
    for a in WORDS:
        if m.read32(a):
            m.write32(a, 0); n += 1
    return n


if __name__ == "__main__":
    m = connect()
    print(" ".join("%08X=%08X" % (a, m.read32(a)) for a in WORDS))
    print("code", " ".join("%08X=%08X(%s)" % (a, m.read32(a), "patched" if m.read32(a) == new else
                                                  "retail" if m.read32(a) == orig else "?") for a, orig, new in CODE))
    if len(sys.argv) > 1 and sys.argv[1] == "apply":
        print("zeroed", keep(m))
