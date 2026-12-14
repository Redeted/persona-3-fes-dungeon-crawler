# Persona 3 FES: Dungeon Crawler

A gameplay mod for **Shin Megami Tensei: Persona 3 FES** (PS2, USA) that turns Tartarus into a
Shin Megami Tensei first-person grid dungeon crawler with a moon-phase cycle, and replaces the battle turn order with an
SMT-style **Press Turn** system, with rebalanced game mechanics and enemies.

> The Journey (Monad block included) and The Answer have both been played from start to finish with the mod, but bug
> reports with savestates are still welcome.

<p align="center">
  <img src="1.png" alt="Yabbashah in first person" width="49%">
  <img src="2.png" alt="Press Turn battle with buff arrows" width="49%">
</p>
<p align="center">
  <img src="3.png" alt="Harabah" width="49%">
  <img src="4.png" alt="Thebel under a Dim Moon" width="49%">
</p>
<p align="center">
  <img src="5.png" alt="The Abyss of Time (Ptolomea) under a total eclipse" width="49%">
  <img src="6.png" alt="Ptolomea under a 3/8 eclipse" width="49%">
</p>

## Features

### Tartarus in first person
- **Grid movement:** The camera is first person: the protagonist is hidden and the party follows behind.
  Up/Down step forward/back, Left/Right turn, L1/R1 strafe (side step, still facing forward).
- **Interaction:** Cross opens chests, uses Terminals and examines things. Walking into stairs takes them.
- **Talk menu (Square):** pick one of the other three party members to open their menu (check status / equipment,
  request healing), wherever they stand. Up/Down choose, Cross talks, Circle closes. A KO'd ally is greyed out.
  Party orders are disabled in Tartarus.
- **HUD:** a moon panel and a direction bar at the top left, and the minimap at the top right with a compass.
- **Battle stages as the sky:** each block (Thebel, Arqa, Yabbashah, Tziah, Harabah, Adamah, Monad) shows its
  battle arena as a backdrop around the dungeon, animated like in battle.
- **Step encounters:** Randomized. The full party joins every battle.
- The first Tartarus night (4/20, the tutorial) and each block's fixed dead-end floors stay vanilla.
  Story events in Tartarus use the game's own camera.

### The Answer: the Abyss of Time
- The Abyss plays like Tartarus: first person, grid movement, HUD, step encounters and the same moon cycle, shown as
  an eclipse.
- Each area shows its battle arena as a backdrop. Pits work as guided exits.

### Moon phases
The moon advances every 16 steps through 16 phases (DIM, 1/8 ... 7/8, BRIGHT, 7/8 ... 1/8):
- **Bright Moon:** the enemies act first.
- **Dim Moon:** every Shadow starts the battle with a random ailment.
- Neither applies to guardian or boss battles.
- **2/8 and 7/8:** 50 % chance of a Golden Hand.
- **3/8 and 5/8:** 50 % chance of a red Shadow. In red battles your party acts first and escape always works.

### Press Turn battles
- Every battle uses Press Turn icons (top left). Hitting a weakness, landing a critical hit or passing costs only
  half an icon. A miss or a null costs two icons (one for a pure ailment skill that misses). A drain or repel ends
  the whole phase, and so does a failed escape.
- **Who goes first:** in random Tartarus battles it's a weighted roll based on average Agility and Luck. The party
  always opens against guardians and outside Tartarus.
- **Removed:** knock-downs, One More and All-out Attacks. Critical hits work the same for both sides.
- **Buffs:** -kaja/-nda effects stack up to ±3 and recasting at the cap refreshes the duration. Arrows
  show the stacks on the enemy target panel and next to the party portraits. The enemy target panel is always shown.
- **Ailments:** chance based on Luck and the skill's rate. Guardians are no longer immune to mental
  ailments. An enraged guardian stays enraged for one turn and takes x1.5 damage (vanilla x3).
- **New Game and New Game+:** start on HARD (the only difficulty offered).


## Requirements
- **Persona 3 FES, USA (SLUS-21621, CRC 94A82AAA).** Other regions, the original Persona 3 and Persona 3
  Portable are not supported.
- **PCSX2 2.x**, with the aspect ratio set to 4:3 (the HUD is laid out for it).

## Installation
1. Download `94A82AAA_P3FES_Tartarus.pnach` from the [Releases](../../releases) page.
2. Copy it into PCSX2's `cheats` folder (on Windows by default `Documents\PCSX2\cheats`).
3. Enable cheats for the game: right-click Persona 3 FES in the game list, then **Properties > Cheats > Enable
   Cheats**.
4. Boot the game. PCSX2 loads the pnach at boot, so restart the game after installing or updating it.

You can start from a new game or load any memory card save (the moon starts at DIM after loading).

**Updating:** replace the file and reboot the game. **Play from memory card saves.** Savestates keep the old
mod code in memory and can crash after an update.

**Uninstalling:** delete the file. Your saves are normal game saves.

### ISO patcher (your own copy)
Instead of the pnach, you can patch the mod into your own disc image with the `.xdelta` file from the
[Releases](../../releases) page. The patched ISO boots with the mod built in, without cheats.

In theory, this should work on real hardware, but I don't have one to test it, so it remains untested.

1. Dump your own **Persona 3 FES USA (SLUS-21621)** disc to an ISO and keep it unmodified
   (MD5 `4b16317a11f3089090748b7eca2acbaf`). The patch does not apply to other regions or already patched images.
2. Get [xdelta3](https://github.com/jmacd/xdelta-gpl/releases) and download `P3FES_Tartarus.xdelta`.
3. Apply it (a new file is written, your ISO is not changed):
   ```
   xdelta3 -d -s "Persona 3 FES (USA).iso" P3FES_Tartarus.xdelta "Persona 3 FES Tartarus.iso"
   ```
4. Play the new ISO. On PCSX2, do not install the pnach as well (the patched ISO has a different CRC, so the pnach
   does not load with it), and savestates made with the unpatched ISO cannot be used. Memory card saves work with
   both.

**Updating:** apply the new version's patch to your original, unpatched ISO (patches do not stack).

## Compatibility and included mods
- **HD texture packs:** compatible (the mod never touches textures).
- **No more Tired:** By [Cooper941](https://gamebanana.com/mods/472059).
- **Every party member is controllable:** Custom build, original by [TGE](https://pastebin.com/S2Vj47J6).
- **Manual Skill Inheritance:** Own implementation, modelled on [teolicht](https://gamebanana.com/mods/531295)'s mod.
- Other mods are not supported and may crash the game at random.

## Building from source
The pnach is generated from the C modules (`fpcam`, `gridb`, `pturn`, `bdrop`, `fusion`) and the Python tables in `tools/`.
See [BUILDING.md](BUILDING.md).

## Credits

- **Original game:** ATLUS.
- **Direction and playtesting:** Redeted.
- **Tools, EE modules and patches:** Claude (Anthropic), via Claude Code.
- **Included mods:** No More Tired by [Cooper941](https://gamebanana.com/mods/472059). Controllable party members cheat by [TGE](https://pastebin.com/S2Vj47J6). Fusion skill picker modelled on the Manual Inheritance Mod by [teolicht](https://gamebanana.com/mods/531295).

## Legal

This is an unofficial, non-commercial fan mod. It is not affiliated with or endorsed by Atlus, SEGA or any rights holder; *Shin Megami Tensei: Persona 3 FES* and all related names and assets belong to their respective owners. Please support the official releases.

- The repository and the release pnach contain **no game data**: the pnach only changes the memory of a running game you supply yourself. Use only a disc image created from media you own, where permitted by applicable law.
- Not included: game binaries, disc images, extracted game files, RAM dumps, savestates or memory cards.

The tools, C sources and patch tables written for this project are released under the [MIT licence](LICENSE).
