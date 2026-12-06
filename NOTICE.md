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

## Bundled components

| Component | License | File in `Licenses` |
|---|---|---|
| Steinberg VST 3 SDK 3.8.0 interface headers | MIT | License.VST3-SDK.txt |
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
| Signalsmith Stretch | MIT | License.SignalsmithStretch.txt |
| zlib, minizip | zlib / Info-ZIP | License.zlib.txt, License.minizip.txt |

UnRAR is not included: its license is not compatible with the GPL, so OpenFMT
cannot open modules packed in `.rar` archives.
