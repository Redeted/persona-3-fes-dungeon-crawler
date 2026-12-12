# Building from source

The release is one pnach generated from six EE modules written in C and the patch tables in `tools/*.py`.
A clean checkout rebuilds the published pnach byte for byte.

## Requirements
- **Python 3.10+** with **numpy** and **Pillow** (some tools import them at load time).
- **zig 0.17.1** (Windows x86_64 build) unpacked to `toolchain/zig-x86_64-windows-0.17.1/` (`zig.exe` inside).
  zig is the only C compiler used: it targets `mipsel-freestanding-none` (mips2, single float).
- Run every script from the repository root with `python -I`.

## Build
```
python -I tools/build_module.py --module fpcam
python -I tools/build_module.py --module gridb
python -I tools/build_module.py --module pturn
python -I tools/build_module.py --module bdrop
python -I tools/build_module.py --module fusion
python -I tools/release.py build
```
Output: `build/release/94A82AAA_P3FES_Tartarus.pnach`.

`build_module.py` compiles, links at the module's fixed address (`<module>/link.ld`) and runs an **EE check** that
rejects what the PS2's R5900 can't run: doubles, `trunc.w`, MIPS `sqrt.s`, LL/SC, movz/movn, use of `$gp` (the
game's global pointer), writable `.data`/`.bss`, and stacks that aren't 16-byte aligned. It also rewrites LLVM's
unordered FPU compares to the EE's C.LT/C.LE. It writes `<module>.bin` and `<module>.json` (base, words, symbols).
`release.py` collects the module words, the hooks into game code and the static patch tables into the pnach:
`patch=1` for code (written every vsync), `patch=0` for mutable state blocks (boot defaults only).

## Modules
| Module | Address | What it does |
|---|---|---|
| `fpcam` | `0x01F00000` (cfg page `0x01F13000`) | First-person camera, grid movement, HUD, moon, step encounters, EE gate (Dark Hour + Tartarus), band self-heal, Death moon icon (`deathmoon.h`) |
| `gridb` | `0x01F46000` | Builds each floor's walk grid from the map geometry (`fpcam/gridb.c`, wrapped by `gridb/gridb.c`) |
| `pturn` | `0x01F35000` (state `0x01F34000`) | Press Turn, buffs, ailments, Dragon/Beast Eye, boss AI patches, skill changes |
| `bdrop` | `0x01F40000` | Battle-stage backdrops for each Tartarus block, the Monad and the Abyss of Time |
| `fusion` | `0x01F52000` (data `0x01F5A000`) | Chosen skill inheritance in fusion: skill list with help texts on the result preview |
| `dmoon` | `0x01F52000` | Dev only: live preview of the Death moon icon (`tools/dmoon_preview.py`), not in the release (shares `fusion`'s address: never load it with the release pnach) |

Scratch RAM: grid + heights `0x01F14000-0x01F30000`, gridb state `0x01F30000`, heal shadow `0x01F3FC00`.
Never place keeper-written data in a 4 KB page that holds EE code, and stay out of `0x009D0300-0x009D2777`
(Manual Inheritance's code cave, heap in the vanilla game: `release.py` refuses writes there).

## Live tools (development)
The inspection tools talk to the emulator through the **DebugServer** of the PCSX2-MCP build (TCP 21512,
newline-delimited JSON, several clients at once). PINE (28011) is a single-client fallback (`tools/pine.py`).
- `emu.py`: memory link (`connect()`, read/write, pause/resume, RAM dump).
- `release.py check`: compares every `patch=1` word of the generated pnach with live RAM.
- `fpcam.py status`, `pturn.py status`, `bdrop.py status`, `gridcheck.py`: module state; `gridcheck.py` also diffs
  the EE grid against the Python reference builder (`walkmap.py`).
- `capture.py OUT.png` (game window screenshot), `walkmap.py OUT.png` (floor geometry),
  `moviewatch.py`, `fieldscan.py`, `atomics.py`, `padfind.py` / `padinj.py`, `bfdec.py` (enemy AI flowscript
  dump, needs AtlusScriptTools' `fes_common.json`), `iso.py` (ISO 9660 reader), `deadcode.py`, `pnach_compat.py`.
- `start_keeper_ee.bat`: hot-swaps new module builds into a running game (`fpcam.py keep ... --ee-*`) to bring a
  savestate up to date. Never run it while the release pnach is installed, and never run two keepers.

## Lessons that cost a crash
- **Don't iterate with the pnach installed.** PCSX2 rewrites `patch=1` code every vsync and only rereads the
  cheats folder at boot, so old and new code would mix.
- **Hot-swapping code:** unhook, let ~4 frames run so calls drain, then write with the VM paused. Write game-code
  words only while paused (an unpaused write once raced the EE recompiler: "Impossible block clearing failure").
- **Savestates don't survive a module rebuild:** they hold return addresses into the old code. Test new builds
  from memory card saves.
- **Our C is 32-bit:** s0-s7/fp are saved with sw/lw, but the game keeps 128-bit values there. Anything the game
  calls broadly goes through an `sq`/`lq` entry stub (see the `pt_*` / `fp_*` asm stubs).
- **Never trust a cached task record by its name.** Freed records keep their names. Walk the live task list from
  `*0x007CE07C` every time.
- **Anime cutscenes (Sofdec) take RAM up to ~0x01F3CB40** from the newlib heap. The patch=0 blocks are restored
  from the checksummed shadow at `0x01F3FC00` once the movie ends (`fpcam.c band_ok`).
- Don't load a savestate while the debugger is at a break, and don't use DebugServer memchecks: poll memory.
