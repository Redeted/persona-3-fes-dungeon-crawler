"""Controllable party members (TGE's FES cheat, tools/party_control.pnach), applied by the fpcam keeper.

Always on (every battle, inside and outside Tartarus): part of the release by default (user, 2026-11-07).
Words are written only while the VM is paused (fpcam.patch_word lesson) and only when every target word holds
either the retail value or the patched one, so a boot/BIOS/other game is never touched.
Hook sites: 0x0029AFC8 (party units get the player-command state 5 instead of AI 8), battle menu skill list,
escape, persona menu (non-MC: cave 0x0069ABE0), skill requirements, items, boss camera (cave 0x0069AC04).
The caves overwrite unused debug-viewer file names ("work/VIEWER.RMD", "test/*.RMD"); no fpcam/bdrop/
Manual Inheritance address overlaps (checked 2026-11-07).
usage: party.py [on|off|status]"""
import re, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from emu import connect

PNACH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "party_control.pnach")
ORIG = dict([           # retail SLUS-21621 words at each patch address (read live 2026-11-07)
    (0x0029AFC8, 0x14460005),
    (0x0020207C, 0x14400006),
    (0x0020208C, 0x240507C0),
    (0x00202090, 0x0C0674FC),
    (0x00202094, 0x00000000),
    (0x00202098, 0x24040001),
    (0x0028DE14, 0x2405001A),
    (0x0029692C, 0x14500061),
    (0x0028AC5C, 0x96830018),
    (0x0028AC60, 0x34630400),
    (0x0028AC64, 0xA6830018),
    (0x0028AC68, 0x9683001A),
    (0x0028AC6C, 0x3063FFBF),
    (0x0028AC70, 0xA683001A),
    (0x0028AC74, 0x92830028),
    (0x0069ABE0, 0x6B726F77),
    (0x0069ABE4, 0x4549562F),
    (0x0069ABE8, 0x2E524557),
    (0x0069ABEC, 0x00444D52),
    (0x0069ABF0, 0x74736574),
    (0x0069ABF4, 0x4549462F),
    (0x0069ABF8, 0x522E444C),
    (0x0069ABFC, 0x0000444D),
    (0x0069AC00, 0x74736574),
    (0x001FF518, 0x16200006),
    (0x001FF51C, 0x00000000),
    (0x001FF520, 0x3C040068),
    (0x001FF524, 0x24844E48),
    (0x001FF528, 0x24050047),
    (0x001FF52C, 0x0C0674FC),
    (0x002D8210, 0x14440012),
    (0x002D8220, 0x0002243C),
    (0x002D8224, 0x0004243F),
    (0x002D823C, 0x84440002),
    (0x002A3914, 0x0C0BE210),
    (0x0069AC04, 0x5F63662F),
    (0x0069AC08, 0x6F726568),
    (0x0069AC0C, 0x444D522E),
    (0x0069AC10, 0x00000000),
    (0x0069AC14, 0x00000000),
    (0x0069AC18, 0x74736574),
    (0x0069AC1C, 0x6B616D2F),
    (0x0069AC20, 0x4D522E65),
    (0x0069AC24, 0x00000044),
    (0x0069AC28, 0x00000000),
    (0x0069AC2C, 0x00000000),
    (0x0069AC30, 0x74736574),
    (0x0069AC34, 0x6B616D2F),
    (0x0069AC38, 0x30705F65),
    (0x0069AC3C, 0x4D522E30),
    (0x0069AC40, 0x00000044),])
PATCH = {int(a, 16): int(v, 16) for a, v in
         re.findall(r"patch=1,EE,([0-9A-F]{8}),word,([0-9A-F]{8})", open(PNACH).read())}
assert set(PATCH) == set(ORIG)
SENTINELS = (0x0069ABE0, 0x0069AC04, 0x0028AC70, 0x002A3914, 0x0029AFC8)
CAVES = sorted(a for a in PATCH if a >= 0x00690000)            # written first: hooks jump into them


def state(m):
    cur = {a: m.read32(a) for a in PATCH}
    if all(cur[a] == PATCH[a] for a in PATCH): return "on"
    if all(cur[a] == ORIG[a] for a in PATCH): return "off"
    if all(cur[a] in (ORIG[a], PATCH[a]) for a in PATCH): return "mixed"
    return "foreign"                                           # not the retail game in RAM: never write


def _write(m, table):
    was = m.pause_sync()
    try:
        for a in CAVES + sorted(set(PATCH) - set(CAVES)):
            m.write32(a, table[a])
    finally:
        if not was: m.resume()


def keep(m):
    """Cheap per-tick check from the keeper; applies the patch after boots and state loads. True if written."""
    if all(m.read32(a) == PATCH[a] for a in SENTINELS):
        return False
    st = state(m)
    if st in ("off", "mixed"):
        _write(m, PATCH)
        return True
    return False


if __name__ == "__main__":
    m = connect()
    act = sys.argv[1] if len(sys.argv) > 1 else "status"
    st = state(m)
    if act == "on" and st in ("off", "mixed"): _write(m, PATCH)
    elif act == "off" and st in ("on", "mixed"): _write(m, ORIG)
    print("party control:", st, "->", state(m))
