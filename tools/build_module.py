"""Build one EE module (C, zig) for the PS2 EE.

  python -I tools/build_module.py --module fpcam|gridb|pturn|bdrop|dmoon     compile + link + EE check
  add --asm to also dump the generated assembly

Outputs <module>/<module>.bin + <module>.json (base, words, symbols), which tools/release.py turns into the pnach.
"""
import json
import os
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# modules: name -> (dir, source, base, end, entry, exported symbols)
MODULES = {
    "fpcam":  ("fpcam", "fpcam.c", 0x01F00000, 0x01F14000, "fp_begin", ("fp_begin", "fp_end", "fp_norender", "fp_padread", "cfg")),
    "bdrop":  ("bdrop", "bdrop.c", 0x01F40000, 0x01F44000, "bd_opac", ("bd_opac",)),
    # grid builder: own module since 2026-11-29 (was #included in fpcam, which was full); old bdrop arena band
    "gridb":  ("gridb", "gridb.c", 0x01F46000, 0x01F56000, "gb_head", ("gb_head", "gb_entry")),
    # Death moon live preview (not in the release; tools/dmoon_preview.py)
    "dmoon":  ("dmoon", "dmoon.c", 0x01F52000, 0x01F54000, "dm_head", ("dm_head", "c_dmprev")),
    # Abyss eclipse moon live preview (not in the release; tools/emoon_preview.py), same band as dmoon
    "emoon":  ("emoon", "emoon.c", 0x01F52000, 0x01F54000, "em_head", ("em_head", "c_emprev")),
    # chosen skill inheritance (2026-12-11): free tail of our band, data page 0x01F5A000
    "fusion": ("fusion", "fusion.c", 0x01F52000, 0x01F5A000, "fu_head", ("fu_head", "c_inh", "fu_pad", "fu_draw", "c_pad", "c_draw")),
    "pturn":  ("pturn", "pturn.c", 0x01F35000, 0x01F40000, "pt_pick", ("pt_pick", "c_pick", "pt_draw", "c_draw", "pt_day", "pt_navi", "c_navi", "pt_fusion", "c_fusion", "pt_mult", "c_mult", "pt_tick", "c_tick", "pt_eva", "c_eva", "pt_has", "c_has", "pt_has_orig", "pt_tres", "pt_act", "pt_bed", "pt_f10", "pt_aff", "pt_ailapp", "c_f10", "pt_dekx", "c_dekx", "pt_arrow", "c_arrow", "pt_chkturn", "c_chkturn", "pt_wheel", "c_wheel", "pt_tmine", "pt_tmyai", "c_tself", "pt_sel", "c_sel", "pt_wk", "pt_esc", "pt_moon", "pt_cond", "pt_psnst", "c_psnst", "pt_psndmg", "c_psndmg", "pt_rage", "c_rage", "pt_hfall", "c_hfall")),
}
MOD = "fpcam"
for _i, _a in enumerate(sys.argv):
    if _a == "--module":
        MOD = sys.argv[_i + 1]
_dir, _srcfile, CAVE, CAVE_END, _entry, _export = MODULES[MOD]
# fpcam filled its 16 KB at -O2 (2026-11-07): -Os saves ~2.6 KB
OPT = "-Os" if MOD in ("fpcam", "bdrop", "gridb", "dmoon", "emoon", "fusion") else "-O2"   # bdrop: -Os since 2026-11-18 (EE stage logic)
SRC = os.path.join(ROOT, _dir)
_stem = os.path.splitext(_srcfile)[0]
ZIG = os.path.join(ROOT, "toolchain", "zig-x86_64-windows-0.17.1", "zig.exe")
# +noabicalls must be a CPU feature (zig derives LLVM features from -mcpu, so -mno-abicalls
# alone never reaches LLVM). With noabicalls + -mgpopt LLVM reserves $gp (the game's global
# pointer, also used by interrupt handlers); -G0 keeps every access off gp-relative data.
CFLAGS = ["-target", "mipsel-freestanding-none", "-mcpu=mips2+noabicalls+single_float", "-msingle-float",
          OPT, "-g0", "-mstack-alignment=16",   # EE ABI: sp 16-aligned (game uses sq/lq on the stack)
          "-fomit-frame-pointer", "-ffreestanding", "-fno-pic", "-mno-abicalls", "-G0", "-mgpopt",
          "-ffast-math", "-fno-builtin", "-mno-check-zero-division",
          "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", "-fno-stack-protector",
          "-Wall", "-Wno-unused-command-line-argument"]


def run(args):
    r = subprocess.run(args, capture_output=True, text=True, cwd=SRC)
    out = (r.stdout + r.stderr).strip()
    out = "\n".join(l for l in out.splitlines() if "small-data" not in l)
    if r.returncode:
        sys.exit("FAILED: %s\n%s" % (" ".join(args[:3]), out))
    if out:
        print(out)


def elf_sections_symbols(path):
    d = open(path, "rb").read()
    shoff, = struct.unpack_from("<I", d, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 0x2E)
    secs = []
    for i in range(shnum):
        secs.append(struct.unpack_from("<10I", d, shoff + i * shentsize))
    strtab = secs[shstrndx]
    name = lambda off, tab: d[tab[4] + off:d.index(b"\0", tab[4] + off)].decode()
    out = {}
    syms = {}
    for s in secs:
        nm = name(s[0], strtab)
        out[nm] = {"type": s[1], "addr": s[3], "off": s[4], "size": s[5]}
        if s[1] == 2:  # SYMTAB
            link = secs[s[6]]
            for k in range(s[5] // 16):
                st_name, st_value, st_size, st_info, _, _ = struct.unpack_from("<IIIBBH", d, s[4] + k * 16)
                if st_name:
                    syms[name(st_name, link)] = (st_value, st_size)
    return d, out, syms


# --- EE instruction checker -------------------------------------------------
def ee_check(words, base):
    bad = []
    for i, w in enumerate(words):
        a = base + 4 * i
        op = w >> 26
        why = None
        if op in (0x30, 0x38):
            why = "LL/SC (not on EE)"
        elif op in (0x35, 0x3D, 0x37, 0x3F, 0x1A, 0x1B, 0x18, 0x19, 0x2C, 0x2D, 0x34, 0x3C):
            why = "64-bit/double load-store or MIPS III/IV-only op 0x%02X" % op
        elif op == 0x11:
            fmt = (w >> 21) & 31
            fn = w & 63
            if fmt in (0x00, 0x02, 0x04, 0x06, 0x08):
                pass                                   # mfc1 cfc1 mtc1 ctc1 bc1
            elif fmt == 0x10:                          # .s
                ok = {0, 1, 2, 3, 5, 6, 7, 0x24, 0x30, 0x32, 0x34, 0x36}
                if fn == 4:
                    ft, fs = (w >> 16) & 31, (w >> 11) & 31
                    if fs != 0:
                        why = "sqrt.s with MIPS encoding (EE reads ft) - use ee_sqrt()"
                elif fn not in ok:
                    why = "FPU .s function 0x%02X not on EE (round/trunc/unordered compare?)" % fn
            elif fmt == 0x14 and fn == 0x20:
                pass                                   # cvt.s.w
            else:
                why = "FPU fmt 0x%02X (double/long) not on EE" % fmt
        elif op == 0 and (w & 63) in (0x34, 0x36, 0x30, 0x31, 0x32, 0x33) and (w >> 6) & 0x3FF == 0 and False:
            why = "trap"
        elif op == 0 and (w & 63) in (0x0A, 0x0B):
            why = "movz/movn (MIPS IV)"
        if not why and op == 9 and (w >> 21) & 31 == 29 and (w >> 16) & 31 == 29 and (w & 0xFFFF) % 16:
            why = "stack adjust %d not 16-aligned (EE sq/lq would corrupt frames)" % ((w & 0xFFFF) - ((w & 0x8000) << 1))
        if not why:
            rs, rt, rd = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
            if op == 0 and 28 in (rs, rt, rd):
                why = "touches $gp (game global pointer)"
            elif op in (0x31, 0x39) and rs == 28:          # lwc1/swc1: rt is an FPU register
                why = "touches $gp (game global pointer)"
            elif op not in (0, 2, 3, 0x11, 0x31, 0x39) and (rs == 28 or rt == 28) and not (op == 1):
                why = "touches $gp (game global pointer)"
            elif op == 1 and rs == 28:
                why = "touches $gp (game global pointer)"
        if why:
            bad.append("0x%08X %08X  %s" % (a, w, why))
    return bad


def main():
    if not os.path.exists(ZIG):
        sys.exit("zig not found at %s" % ZIG)
    run([ZIG, "cc", *CFLAGS, "-c", _srcfile, "-o", _stem + ".o"])
    if "--asm" in sys.argv:
        run([ZIG, "cc", *CFLAGS, "-S", _srcfile, "-o", _stem + ".s"])
    run([ZIG, "cc", "-target", "mipsel-freestanding-none", "-mcpu=mips2", "-msingle-float", "-nostdlib",
         "-fno-pic", "-mno-abicalls", "-Wl,-T,link.ld", "-Wl,--gc-sections", "-Wl,-e," + _entry,
         "-Wl,--no-dynamic-linker", "-static", _stem + ".o", "-o", _stem + ".elf"])
    d, secs, syms = elf_sections_symbols(os.path.join(SRC, _stem + ".elf"))
    for s in (".data", ".bss"):
        if s in secs and secs[s]["size"]:
            sys.exit("module has writable %s (%d bytes): keep state in scratch RAM" % (s, secs[s]["size"]))
    parts = [secs[s] for s in (".text", ".rodata", ".cfg") if s in secs and secs[s]["size"]]
    base = parts[0]["addr"]
    end = max(p["addr"] + p["size"] for p in parts)
    blob = bytearray(end - base)
    for p in parts:
        blob[p["addr"] - base:p["addr"] - base + p["size"]] = d[p["off"]:p["off"] + p["size"]]
    while len(blob) % 4:
        blob.append(0)
    if base != CAVE or end > CAVE_END:
        sys.exit("module occupies 0x%08X-0x%08X, cave is 0x%08X-0x%08X (%d bytes over)" % (
            base, end, CAVE, CAVE_END, end - CAVE_END))
    words = list(struct.unpack("<%dI" % (len(blob) // 4), bytes(blob)))
    ntext = secs[".text"]["size"] // 4
    # EE fixup: LLVM uses unordered compares (c.ult.s 0x35 / c.ule.s 0x37) for negated
    # conditions. The EE FPU has no NaNs (and we build with -ffast-math), so they are
    # exactly C.LT (0x34) / C.LE (0x36), the only compare encodings the EE implements.
    fixed = 0
    for i in range(ntext):
        w = words[i]
        if w >> 26 == 0x11 and (w >> 21) & 31 == 0x10 and (w & 63) in (0x35, 0x37):
            words[i] = w & ~1
            fixed += 1
    blob = bytearray(struct.pack("<%dI" % len(words), *words))
    text_words = words[:ntext]
    bad = ee_check(text_words, base)
    if bad:
        print("\n".join(bad))
        sys.exit("EE check failed: %d unsupported instructions" % len(bad))
    open(os.path.join(SRC, _stem + ".bin"), "wb").write(bytes(blob))
    info = {"base": base, "words": words,
            "symbols": {k: v[0] for k, v in syms.items() if k in _export},
            "sizes": {k: secs[k]["size"] for k in (".text", ".rodata", ".cfg") if k in secs}}
    json.dump(info, open(os.path.join(SRC, _stem + ".json"), "w"), indent=1)
    print(MOD + ": 0x%08X-0x%08X  %d / %d bytes  (text %d, rodata %d, cfg %d)  EE check OK, %d compare fixups" % (
        base, end, end - base, CAVE_END - CAVE, info["sizes"].get(".text", 0),
        info["sizes"].get(".rodata", 0), info["sizes"].get(".cfg", 0), fixed))
    print("symbols:", {k: "0x%08X" % v for k, v in info["symbols"].items()})


if __name__ == "__main__":
    main()
