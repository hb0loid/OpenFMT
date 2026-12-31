# OpenFMT — notices

OpenFMT is distributed under the GNU General Public License, version 3 only
(GPL-3.0-only), because it includes Mesen code licensed under GPL 3 only.
The full text is in `COPYING`.

## Modified program

OpenFMT is a modified version of **OpenMPT** (Open ModPlug Tracker),
based on OpenMPT 1.33 development sources. Since November 2026 it has been
modified by the OpenFMT contributors: native YM2612, YM2151 and SN76489 chips,
Furnace and VGM import, chip instrument editors, a second effect column,
oscilloscopes, a dark interface and the OpenFMT name and artwork. The full
change history is in the Git repository.

OpenMPT code is used under its BSD 3-Clause license:

    Copyright (c) 2004-2026, OpenMPT Project Developers and Contributors
    Copyright (c) 1997-2003, Olivier Lapicque

The license text is in `LICENSE.OpenMPT` (repository) / `Licenses/License.OpenMPT.txt`
(package). OpenMPT's name is used only to state where OpenFMT comes from;
OpenFMT is not endorsed by the OpenMPT project.

## Furnace

Parts of the chip playback behaviour (Furnace pitch slides in chip units,
arpeggio timing, macro handling, the `.fur` and `.fui` formats) follow and
are adapted from **Furnace**:

    Furnace Tracker — Copyright (C) 2021-2026 tildearrow and contributors
    Licensed under the GNU GPL, version 2 or any later version.

Furnace's instrument library and demo songs are not part of OpenFMT.

## FamiTracker

FamiTracker module playback (`soundlib/FamiTracker.*`, `soundlib/Load_famitracker.cpp`)
is ported from **Dn-FamiTracker** 0.5.0.2:

    FamiTracker — Copyright (C) 2005-2020 Jonathan Liss
    0CC-FamiTracker — Copyright (C) 2014-2018 HertzDevil
    Dn-FamiTracker — Copyright (C) 2020-2024 D.P.C.M.
    Licensed under the GNU GPL, version 2 or any later version.

The Namco 163 sound emulation (`include/mesen/Namco163Audio.h`) comes from
**Mesen** via Dn-FamiTracker:

    Mesen — Copyright (C) Sour
    Licensed under the GNU GPL, version 3 only.

## zxtune

ProTracker 3 / Vortex Tracker II and ProTracker 2 playback and import
(`soundlib/PT3Render.h`, `soundlib/PT3Import.h`, `soundlib/PT3Tables.h`,
`soundlib/PT2Render.h`, `soundlib/PT2Import.h`: note and volume tables,
sample, ornament and command semantics) follows the Vortex and ProTracker 2
players of **zxtune**:

    zxtune — Copyright (C) vitamin.caig@gmail.com
    Licensed under the GNU LGPL, version 3.

The AY-3-8910 output levels in `soundlib/AY8910.h` (16 steps) are the measured
values used by Ay_Emul (Sergey Bulba), zxtune and emu2149.

## LazyUSF2

OpenFMT uses the LazyUSF2 Nintendo 64 audio emulator by Christopher Snowhill,
based on Mupen64Plus and its audio RSP components. This copy comes from
[chip-player-js](https://github.com/mmontag/chip-player-js/tree/5e25afd6d50ecd5de1a52e01d36ac1e74feccb53/lazyusf2).
The imported Mupen64Plus code is licensed under GNU GPL version 2 or later.
The bundled source at include/lazyusf2 retains the individual copyright and
license notices, including the CC0 notice for the low-level RSP code.

## FM random instrument generator

The generator includes statistical profiles derived from the following MIT-licensed
banks. The bank files themselves are not bundled.

- [libOPNMIDI banks](https://github.com/Wohlstand/libOPNMIDI/tree/a3bfab259e8a1af61279015f25792e9b5ae911cc/fm_banks)
  - xg.wopn — Copyright (c) 2018-2026 Vitaliy Novichkov
  - necopn_gm.wopn — Copyright (c) 2026 Vitaliy Novichkov, 馬頭猫
  - gs-by-papiezak-and-sneakernets.wopn — Copyright (c) 2017 Shannon Freeman
- [libADLMIDI banks](https://github.com/Wohlstand/libADLMIDI/tree/f742a3af174e6e3758d1519d227ae792ae5c6689/fm_banks/wopl_files)
  - DMXOPL3-by-sneakernets-GS.wopl — Copyright (c) 2017 Shannon Freeman
  - fatman-2op.wopl and fatman-4op.wopl — Copyright (c) 1993-2025 The Fat Man (TM),
    developed by K. Weston Phelan and George Alistair Sanger

MIT License

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

## Bundled components

| Component | License | File in `Licenses` |
|---|---|---|
| Steinberg VST 3 SDK 3.8.0 interface headers | MIT | License.VST3-SDK.txt |
| CLAP 1.2.11 interface headers | MIT | License.CLAP.txt |
| ymfm (Aaron Giles) — YM2612 / YM2151 / OPL emulation; the AY-3-8910 (SSG) tone, noise and envelope logic and the YM2149 output levels in `soundlib/AY8910.h` follow ymfm's SSG engine | BSD 3-Clause | License.ymfm.txt |
| nsfplay (Brad Smith, via Dn-FamiTracker) — NES 2A03 emulation | informal permissive license (see `include/nsfplay/README.md`) | License.nsfplay.txt |
| emu2413 (Mitsutaka Okazaki, via Dn-FamiTracker) — VRC7 emulation | MIT (text in `include/emu2413/README.md`) | License.emu2413.txt |
| YM2608 rhythm ROM image (`soundlib/YM2608Rhythm.h`), reconstructed from the chip output, as distributed with MAME `fm.c` and libvgm (Valley Bell) | BSD 3-Clause (MAME) | — |
| mpt library (OpenMPT) | BSD 3-Clause / BSL-1.0 | License.mpt.*.txt |
| ancient | BSD 2-Clause | License.ancient*.txt |
| FLAC | BSD-style (Xiph) | License.FLAC.txt |
| LAME (openmpt-lame.dll) | LGPL 2 | License.lame.txt |
| lhasa | ISC | License.lhasa.txt |
| mpg123 (openmpt-mpg123.dll) | LGPL 2.1 | License.mpg123*.txt |
| nlohmann/json | MIT | License.nlohmann-json.txt |
| Ogg, Vorbis | BSD-style (Xiph) | License.ogg.txt, License.Vorbis.txt |
| Opus, libopusenc, opusfile | BSD-style | License.Opus*.txt |
| PortAudio | MIT | License.PortAudio.txt |
| r8brain-free-src | MIT | License.R8Brain.txt |
| RtAudio, RtMidi | MIT-style | License.RtAudio.txt, License.RtMidi.txt |
| RealtimeKit header | MIT | License.RealtimeKit.txt |
| Qt 6.12.1 (Qt Base: Core, Gui, Widgets), unmodified, statically linked in the Windows version, shared libraries in the Linux version; sources: https://download.qt.io/archive/qt/6.12/6.12.1/submodules/ | GPL 3 / LGPL 3 | COPYING.txt, License.Qt.LGPL-3.0.txt |
| Code inside Qt: FreeType, HarfBuzz, libpng, PCRE2, zlib and others | see the file | License.Qt-ThirdParty.txt |
| nanowarp (C++ port, changed) | Apache 2.0 | License.nanowarp.txt |
| GeneralUser GS 2.0.3 (S. Christian Collins), General MIDI sound bank, Linux version only, unmodified; https://github.com/mrbumpy409/GeneralUser-GS | own permissive license | License.GeneralUser-GS.txt |
| Rubber Band Library (Particular Programs Ltd.) | GPL 2 or later | License.RubberBand.txt |
| Signalsmith Stretch | MIT | License.SignalsmithStretch.txt |
| zlib, minizip | zlib / Info-ZIP | License.zlib.txt, License.minizip.txt |

UnRAR is not included: its license is not compatible with the GPL, so OpenFMT
cannot open modules packed in `.rar` archives.
