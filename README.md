# Persona 3 FES: Dungeon Crawler

A gameplay mod for **Shin Megami Tensei: Persona 3 FES** (PS2, USA) that turns Tartarus into a
Shin Megami Tensei first-person grid dungeon crawler with a moon-phase cycle, and replaces the battle turn order with an
SMT-style **Press Turn** system, with rebalanced game mechanics and enemies. It comes as a single pnach for PCSX2.

> The Journey has been played from start to finish with the mod, but bug reports with savestates are still welcome.
> The Answer is now playable, game balance is pending; the Monad block has not been tested.
>
> Current version: **v0.2.3** ([Releases](../../releases)).

<p align="center">
  <img src="1.png" alt="Yabbashah in first person" width="49%">
  <img src="2.png" alt="Press Turn battle with buff arrows" width="49%">
</p>
<p align="center">
  <img src="3.png" alt="Harabah" width="49%">
  <img src="4.png" alt="Thebel under a Dim Moon" width="49%">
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
- **Battle stages as the sky:** each block (Thebel, Arqa, Yabbashah, Tziah, Harabah, Adamah) shows its battle
  arena as a backdrop around the dungeon, animated like in battle.
- **Step encounters:** Randomized. The full party joins every battle.
- The first Tartarus night (4/20, the tutorial) and each block's fixed dead-end floors stay vanilla.
  Story events in Tartarus use the game's own camera.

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
  ailments.
- **New Game and New Game+:** start on HARD (the only difficulty offered).
- **No more Tired:** A modified version of [Cooper941](https://gamebanana.com/mods/472059)'s cheat.
- **Every party member is controllable:** Modified version extracted from [here](https://pastebin.com/S2Vj47J6).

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

## Compatibility
- **HD texture packs:** compatible (the mod never touches textures).
- **[Manual Inheritance Mod](https://gamebanana.com/mods/531295):** worked in testing, but only with a custom install that moves its code out of the game's
  heap; the regular install with Aemulus Manager has not been tested with this mod.
- Avoid other cheats that change Tartarus, the camera or battle turns.

## Building from source
The pnach is generated from the C modules (`fpcam`, `gridb`, `pturn`, `bdrop`) and the Python tables in `tools/`.
See [BUILDING.md](BUILDING.md).

## Credits

- **Original game:** ATLUS.
- **Direction and playtesting:** Redeted.
- **Tools, EE modules and patches:** Claude (Anthropic), via Claude Code.
- **Included mods:** No More Tired by [Cooper941](https://gamebanana.com/mods/472059) and the controllable party members cheat ([source](https://pastebin.com/S2Vj47J6)), both modified.

## Legal

This is an unofficial, non-commercial fan mod. It is not affiliated with or endorsed by Atlus, SEGA or any rights holder; *Shin Megami Tensei: Persona 3 FES* and all related names and assets belong to their respective owners. Please support the official releases.

- The repository and the release pnach contain **no game data**: the pnach only changes the memory of a running game you supply yourself. Use only a disc image created from media you own, where permitted by applicable law.
- Not included: game binaries, disc images, extracted game files, RAM dumps, savestates or memory cards.

The tools, C sources and patch tables written for this project are released under the [MIT licence](LICENSE).
