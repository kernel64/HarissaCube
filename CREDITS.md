# Credits

HarissaCube was written for the Xbox 360 after studying this emulator:

- **Dolphin** — the Dolphin Emulator Project, GPL-2.0-or-later (https://github.com/dolphin-emu/dolphin).
  Much of HarissaCube's knowledge of the GameCube and the Wii comes from it, ported and rewritten
  for the Xbox 360:
  - the Gekko CPU's behaviour: floating point (25-bit rounding, fused multiply-add, NaN rules,
    reciprocal estimate tables, conversions), paired singles and quantized loads and stores,
    special registers, exceptions;
  - the hardware: the boot without IPL (registers and low memory as the IPL leaves them, the
    apploader), the processor, video, serial, expansion, DVD, audio and DSP interfaces, the command
    processor, pixel engine, gather pipe, command stream and vertex formats, the DSP microcode
    protocols (AX, Zelda, card, init) and the microcode list;
  - the graphics rules used by the renderer (TEV, lighting, fog, copies, z freeze, logic
    operations as blending, depth handling), checked against Dolphin's software renderer;
  - the Wii: disc partitions, the boot, IPC and the IOS devices (DI, FS, ES, STM), the Bluetooth
    adapter and the Wii Remotes (HID reports, Nunchuk, Classic Controller, MotionPlus, IR camera,
    speaker), the AX Wii microcode; the extensions' encryption tables, the MotionPlus challenge
    answers and the WiiConnect24 default files are Dolphin's data;
  - the disc image formats (RVZ, GCZ, CISO) and the disc padding generator (CC0), written from
    Dolphin's descriptions;
  - the replacement IPL fonts (`data/sys`, generated from Droid Sans, Apache 2.0) are Dolphin's
    data files;
  - the "Force 30 FPS" codes of the 30 FPS mode come from Dolphin's game settings.

Code and data from other projects:

- **Harissa64** — Mohamed Aymen (https://github.com/kernel64/Harissa64), same author: the user
  interface (`xb_ui.cpp`, `xb_ui_atlas.h`, `xb_menu.cpp`, `xb_config.cpp`), the flags and languages
  (`xb_flags.h`, `xb_lang.cpp`), sound output (`xb_audio.cpp`), HTTPS (`xb_net.cpp`), the update
  check (`xb_update.cpp`), PNG decoding, the zip reader, the PowerPC instruction encoder of the
  recompiler and the portable helpers (`core/common/`).
- **zlib 1.3.1** (inflate, CRC-32, adler32) — Jean-loup Gailly and Mark Adler, zlib license
  (`third_party/zlib/LICENSE`, unmodified).
- **Zstandard 1.5.6** (decompression only) — Meta Platforms, BSD license
  (`third_party/zstd/LICENSE`, unmodified). `platform/xbox360/compat/intrin.h` provides the two bit
  scans it takes from Visual Studio's `intrin.h`.
- **BearSSL 0.6** (TLS for the box art downloads and the update check) — Thomas Pornin, MIT license
  (`third_party/bearssl/LICENSE.txt`, unmodified).
- **Inter** (interface font, as an atlas) — The Inter Project Authors, SIL Open Font License 1.1
  (`third_party/inter/OFL.txt`).
- **Noto Sans Arabic** (Arabic glyphs of the atlas) — The Noto Project Authors, SIL Open Font
  License 1.1 (`third_party/noto-arabic/OFL.txt`).
- **font8x8** (8x8 bitmap font) — Daniel Hepper, public domain (https://github.com/dhepper/font8x8).
- **Box art**: covers from GameTDB (https://www.gametdb.com), downloaded by the console, never
  included.
- The display filters follow Timothy Lottes' FXAA 2 and CRT shader (public domain) and the idea of
  AMD FidelityFX CAS (MIT) for sharpening.
