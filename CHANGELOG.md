# Changes

## 0.2.2 beta (2026-12-27)

**Fix for softmodded consoles**

- Fixes a signature problem that stopped 0.2.1 from starting on softmodded consoles, such as Ringworm and Peer
  Pressure ("The game couldn't start", #84, #85).
- Nothing else changes in the emulator: games run as in 0.2.1. If 0.2.1 starts on your console, you do not need to update.
- The zip now holds one `HarissaCube` folder with everything in it.

## 0.2.1 beta (2026-12-26)

The region in brackets is the version of the game that was tested. Other versions can run differently.

**Faster games**

- Some games now leave out some pictures when the Xbox 360 falls behind: the game runs faster, but
  the picture is less smooth. To turn it off for a game: **Render frame skip: Off** in the settings of the in-game
  menu, then **Save for this game only**.
- Super Mario Galaxy (Europe): 86-100% in the first levels (63-78% before).
- Super Mario Galaxy 2 (USA): 63-100% in its opening and first town (57-88% before).
- The Legend of Zelda: The Wind Waker (USA): 92-100% on Outset Island (80-90% before).
- Animal Crossing: City Folk (Europe): full speed in the town (about 80% before, #1). The Nunchuk is
  plugged in by itself.
- Sonic Colors (USA): 92-100% in the first act (about 50% before, #26).
- Sphinx and the Cursed Mummy (USA, Europe): full speed in the scenes tested (26-45% before, #73).
- Super Smash Bros. Melee (USA): full speed on Hyrule Temple (about 72% before).
- Tatsunoko vs. Capcom (Europe): full speed in the opening movie and in a match.
- Taz: Wanted (Europe): 94-100% (40-70% before), with more pictures per second (#19, #63).
- Star Fox Adventures (USA): about 97% in the opening scenes (65% before, #13).
- Star Fox: Assault (USA): the opening movie at about 97% (47% before, #20). The missions are not faster.
- Four Swords Adventures (USA): 87-90% in the scene tested (77% before).
- Metroid Prime (Europe): about full speed in the scene tested.
- Barnyard, Monster House and The Simpsons: Hit & Run: their speed settings are now meant for every
  version of the disc (#63). Tested only on Barnyard (Europe), Monster House (Europe) and The Simpsons
  (USA): please report how the other versions run.
- Spartan: Total Warrior (France) loads faster (#53).

**Games fixed**

- Super Mario Galaxy 2 (USA): no more freeze on the white screen after the first launch star. The star
  pointer is much steadier, and the picture behind its questions is complete (#78).
- Super Mario Galaxy (Europe): the HOME Menu runs at full speed (it was at about 3%, #76, #36).
- Mario Party 9 (USA) starts, and plays at about full speed.
- Def Jam: Vendetta (USA): its movies are shown (black screen with sound before).
- Metroid Prime (USA): a save state could damage the game's memory, and the game crashed later (#67).
  This should be fixed, but we could not confirm it on the crash itself. States made with an older
  version can still hold the damage.
- Pandora's Tower (Europe): no more white squares in place of pictures when the console's memory is full (#66).
- Harvest Moon: A Wonderful Life (USA): text and water are drawn right (#68).
- Skyward Sword (Europe): the pointer reaches the left and right edges of the screen (#65).
- Old pictures no longer flash in some logos and movies (SpongeBob's Globs of Doom, Europe, #15).

**Other fixes**

- HarissaCube starts faster: the black screen before the games list is about a third shorter, and the
  program is 7 MB instead of 65 MB.
- A long pause of a game, while it loads for example, no longer cuts the sound.
- Wii Remotes answer more often in games that use the pointer: it is steadier.
- Wii images made with NKit are read.

## 0.2.0 beta (2026-12-18)

**Faster games**

- When the Xbox 360 cannot keep up, some games now get a slower emulated CPU, set to what the
  console can run. Their world still moves at the right pace, and they play at full speed.
- Donkey Kong Country Returns: the island map and level 1-1 at full speed. Super Mario Galaxy 2
  is faster too (its first town about 55% -> 65%). Both skip some of their pictures when the
  console falls behind; the game itself keeps its speed.
- Super Mario Sunshine: Delfino Plaza about 70% -> 88% (the game's drawing runs on a second
  emulated CPU; USA version).
- Games whose graphics are the slow part draw on a second Xbox 360 core when it helps (Metroid
  Prime, Paper Mario, Melee's Fountain of Dreams, Four Swords...).
- Movies: Battle Stadium D.O.N's intro and the Resident Evil 4 Bonus Disc's trailers much faster;
  Soulcalibur II's opening movie a little faster (#45).
- Also faster: F-Zero GX races (about 59% -> 81%), Wave Race: Blue Storm, Soulcalibur II's fights,
  Animal Crossing: City Folk (#1), Batman: The Brave and the
  Bold (#33), Metal Slug Anthology (#6), SpongeBob's Atlantis SquarePantis, Paper Mario, Xenoblade's
  battles, Star Wars Rogue Leader.

**Games that start or work now**

- Animal Crossing (Europe, #2).
- Metal Gear Solid: The Twin Snakes (#55), Eternal Darkness, Nicktoons: Battle for Volcano
  Island (#17), Monster House (#18), Barnyard (GameCube, #14), Taz: Wanted (#19), Soulcalibur II
  (#45: no more long black screen), Rayman 3 and Rayman Arena.
- Wii: Pandora's Tower (#39, #48), Klonoa (#49), Kirby's Return to Dream Land (#10, #34), Batman:
  The Brave and the Bold (#33), Metal Slug Anthology (no more console freeze, #6), SpongeBob's
  Globs of Doom (no more frozen pictures, #15), Animal Crossing: City Folk (#1).
- New Super Mario Bros. Wii: coins and ? blocks turn, short shakes are no longer lost (#26, #31).
- Graphics fixed in Resident Evil 4, Metroid Prime, Wave Race (black squares), Need for Speed:
  Underground 2, Monster House, Paper Mario's boat, Battle Stadium D.O.N, Pokémon Colosseum, Star
  Wars Rogue Leader and others.
- Games on several discs (Resident Evil 4, for example) are one entry in the list; the
  disc changes by itself when the game asks, or from the menu (**Change disc**).
- A game that cannot start now says why: a file that cannot be read, an incomplete copy, or a
  crash. If a game's start ends the emulator twice, the next start uses a safe mode.

**New settings**

- **CPU clock** (per game): Auto, or 100% down to 30% (#57).
- **Render frame skip**: Off, Auto or 1/2, for games whose graphics are the slow part.
- **Disc speed**: Fast, or Accurate (loading times as on a real console, #59).
- **Log**: Full, Errors only or Off (#47). No log is written by default.
- **Games list view**: Covers or List (#51). LB filters the list: All, GameCube or Wii.
- Wii controls: **Pointer mode** Relative or Absolute (#52), **Invert** for the pointer, and
  **Tilt** with a stick (the tilting platforms of New Super Mario Bros. Wii, #23, #60).
- The in-game menu shows whether each save state slot is **Saved** or **Empty**.

**Game files**

- Wii games in every format: `.iso`, `.wbfs` (also split), `.ciso`, `.gcz` and `.wia`, as well as
  `.rvz`. No need to convert your games any more (#5, #58).
- `.wia` images also work for GameCube games.
- `.zip` files over 4 GB, and Wii games inside a `.zip`: a big image is split in pieces the hard
  disk accepts when it is unzipped.

**Other fixes**

- The games list shows about 2 seconds sooner when HarissaCube starts (from the second start on).
- No more console freeze when a game's sound starts (some games), when a game is closed after
  Barnyard, or after Rayman's intro.
- If the console hangs while a game closes, the step is written to `cache\exit_trace.txt`.

**Good to know**

- The first time a new scene appears, some parts of it can be missing for a moment and show up
  little by little: the graphics it needs are being prepared. They are saved for each game, so the
  next time the scene appears complete at once. After an update, some may be prepared again once.

## 0.1.0 beta (2026-11-29)

The first public build of HarissaCube.

**GameCube**

- Games start without a BIOS (IPL): HarissaCube boots them itself and brings free replacement
  fonts.
- A recompiler translates the GameCube's PowerPC code for the Xbox 360's, and the graphics are drawn
  by the Xbox 360's GPU (TEV, lighting, fog, render-to-texture copies, z freeze...).
- Sound: the AX and Zelda microcodes; movies (THP) decoded natively.
- Memory card (16 Mbit, `MemoryCardA.raw`), save states, up to 4 controllers with rumble.
- Disc images: `.rvz` (recommended), `.iso` / `.gcm`, `.zip` (unzipped on the first start); `.ciso` and
  `.gcz` are read but less tested.

**Wii (early support)**

- Wii discs in `.rvz`, also split in two files for images over 4 GB.
- Wii Remotes emulated from the Xbox controllers: buttons, pointer, shake, Nunchuk, Classic
  Controller, Wii MotionPlus; the right accessory plugged in by itself for each game.
- Wii saves in the emulator's own Wii system memory (`nand` folder).
- To change the accessory (Nunchuk or Classic Controller), do it on the game's title screen: like on a
  Wii, many games keep the one they found there.

**Interface**

- Game list with box art (GameTDB), favourites, letter jump; 7 languages.
- Settings for all games or per game: graphics presets and effects (FXAA, sharpening, CRT,
  scanlines...), 4:3 / 16:9, picture size and position, controls per player, **30 FPS mode** for
  the games that have one.
- In-game menu (BACK): save / load state, settings, reset, back to the list.
- A message when a newer release is out.

**Known issues**

- Many 3D games run below full speed in their heaviest scenes: see [COMPATIBILITY.md](COMPATIBILITY.md).
- New scenes can stutter the first time (shaders compiled, code translated).
- Wii motion controls are approximations; some Wii games do not start yet.
