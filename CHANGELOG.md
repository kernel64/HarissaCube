# Changes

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
