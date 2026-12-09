# OpenFMT

OpenFMT is a music tracker for Windows built on [OpenMPT](https://openmpt.org/)
with native sound chip support: Yamaha **YM2612** (OPN2, Mega Drive / Genesis),
**YM2151** (OPM, arcade), TI **SN76489** (PSG) and the OPL chips OpenMPT already
had. It can import **Furnace** (`.fur`), **DefleMask** (`.dmf`), **VGM**,
Nintendo DS **2SF** (`.mini2sf`), SNES **SPC** (`.spc`), **FamiTracker**
(`.ftm`, `.0cc`, `.dnm`) and ZX Spectrum **ProTracker** (`.pt2`, `.pt3`) files
for editing.

**Status: 0.1.9 — early preview.** Expect rough edges; see *Known issues*.

*Русская версия ниже.*

## Features

- YM2612, YM2151 and SN76489 instruments that live in the sample slots of a
  normal OpenMPT module and play through emulated chips (ymfm).
- Instrument editors for the FM chips (operators, algorithm, feedback, SSG-EG,
  LFO, randomize) and a macro editor for the PSG. The FM and OPL editors draw
  the algorithm diagram, mark carriers and modulators, show slider values in
  plain units, have operator solo/mute for listening and an envelope graph per
  operator with times in milliseconds that can be edited by dragging.
  Individually converted YM2612 instruments follow the original pattern LFO
  commands on YM2151; chip frequency and depth scales are approximated.
- Furnace `.fur` and DefleMask `.dmf` import: patterns, orders, instruments
  (including ADSR volume macros), samples and the chip effects that have an
  equivalent (FM operator levels, PSG noise mode, arpeggio speed,
  Furnace-style slides and arpeggios). YMZ280B sample channels play as
  samples with the chip's panning.
- Instrument presets: Furnace `.fui`, DefleMask `.dmp` (YM2612, YM2151, SMS
  PSG), TFM Music Maker `.tfi`, `.opni`. They can be previewed and dragged
  from the instrument library in the tree view.
- VGM import (YM2612, YM2151, SN76489, YM2612 DAC, YMZ280B, OKIM6295, 32X PWM
  and Mega CD RF5C164; Master System / Game Gear), with slides,
  vibrato and detune, one frame (or driver timer tick) per row. *Setup → General → Compact VGM
  import* packs several frames per row for readability, at some cost in
  sound. Dense DAC imports use instrument sample maps when needed, retaining
  more than 200 distinct PCM chunks.
  Also YM2608 (FM, rhythm, SSG; PC-98), AY-3-8910, HuC6280 (PC Engine) and
  Game Boy; NES VGM opens as a FamiTracker song.
- ProTracker 2 and ProTracker 3 / Vortex Tracker II (`.pt2`, `.pt3`, including
  TurboSound with two AY chips) import as editable patterns with AY
  instruments. *Setup → General → Exact PT2/PT3 import* plays them as an exact
  AY register log instead.
- Nintendo 64 USF import (.usf, .miniusf): mixer voices become channels with notes and samples.
  Unsupported audio microcode is kept as a stereo sample. Keep the referenced .usflib beside the .miniusf file.
- SNES SPC import: the song's sound driver is run, voices become channels,
  BRR samples become samples with their ADSR envelopes. Rows follow the
  driver's tick, loops are found from the music. The chip's echo is a
  built-in plugin (*SNES Echo*), the chip's Gaussian interpolation a
  resampling mode. *Setup → General → Compact SPC import* optionally combines
  rows when notes, releases and loop boundaries fit. It is off by default:
  pitch, volume and pan within a combined row are approximated. Songs that
  cannot fit keep their original grid.
- FamiTracker / 0CC / Dn-FamiTracker import (2A03, VRC6, VRC7, FDS, MMC5, N163,
  Sunsoft 5B), played by a port of the Dn-FamiTracker driver. New FamiTracker
  songs with a choice of expansions (*File → New*), an instrument editor in the
  Samples tab (macros, N163 waves, FDS, VRC7 patches, DPCM key map), keyboard
  preview, `.fti` and `.dmc` files, FamiTracker effect letters in the pattern
  editor. Songs are saved as `.mptm`.
- FM instrument conversion: YM2612 ↔ YM2151 and OPL → YM2612 / YM2151, for one
  instrument or a whole song.
- Polyphony: up to four YM2612, YM2151 and SN76489 chips per song, added as
  the song needs more voices.
- CHIP LIMIT status-bar warning when a chip note is lost to a voice limit or
  a PSG lane conflict.
- One to four effect columns per channel (channel header menu, or drag the
  header edge).
- Piano roll tab (Alt+R): the whole song as notes with slides, vibrato,
  arpeggio and volume, playback from the cursor, channel solo, instrument mode.
- General tab: channel and instrument strips with effect chains and level
  meters, a shared send chain, chip volume faders. Chip channels play through
  their channel and instrument plugins.
- Built-in effects: Tempo Echo (delay in pattern rows), Equalizer, Room Reverb,
  Bitcrusher, Bus Compressor.
- Per-channel oscilloscopes in the pattern channel headers and on the Scopes tab.
- Optional dark interface.
- Songs with chip parts saved by OpenFMT tell plain OpenMPT, in the song
  comments, where to get OpenFMT.

## Getting started

Unzip and run `OpenFMT.exe`. The package is portable: settings are stored next
to the program (because of the `OpenFMT.portable` file). Delete that file to
keep settings in `%APPDATA%\OpenFMT` instead.

Open a `.fur` file with **File → Open**, or create a new module and add chip
instruments on the **Samples** tab.

The dark interface is on by default. It is experimental: switch it off with
**View → Setup → Display → Dark interface** and restart.

## File compatibility

OpenFMT saves regular `.mptm` files with extra data for the chip instruments
and chip effects. Other trackers, **including OpenMPT itself, will not play
the chip parts of such files correctly.** Keep using OpenFMT for them.
Older OpenFMT test builds saved `.fmt` files; these still open.

## Known issues

- Furnace import aims at the Furnace versions used by the files it was tested
  with; some macros, effects and chip quirks still sound different.
- YM2612 extended channel 3 (separate operator pitches) is not supported yet.
- In compact VGM import, vibrato and arpeggios stay as per-row finetune and
  legato notes instead of 4xy / 0xy.
- SPC import: pitch modulation and echo settings that change during a song
  are not carried over.
- YM2608 ADPCM-B is not supported yet.
- Opening modules from `.rar` archives is not available (see *License*).
- Tested on Windows 11 only so far.

## Building

Visual Studio 2022 (or Build Tools) with the C++ desktop and MFC components:

```
MSBuild build\vs2022win10\OpenMPT.vcxproj -p:Configuration=Release -p:Platform=x64
```

The program is written to `bin\release\vs2022-win10-static\amd64\OpenFMT.exe`.
`build\openfmt\make_release.py` assembles the release package.

## License

OpenFMT as a whole is distributed under the **GNU General Public License,
version 3 only** (GPL-3.0-only) — see `COPYING`. The N163 sound emulation
comes from Mesen, which is licensed under GPL 3 only.

It is a modified version of OpenMPT, whose code is under the BSD 3-Clause
license (`LICENSE.OpenMPT`, its original readme is `README.OpenMPT.md`), and parts of its chip playback behaviour are adapted from
Furnace (GPL-2.0-or-later); FamiTracker playback is ported from Dn-FamiTracker
(GPL-2.0-or-later). Third-party components and their licenses are
listed in `NOTICE.md` and the `Licenses` folder.

OpenFMT is not affiliated with or endorsed by the OpenMPT or Furnace
developers.

---

# OpenFMT (по-русски)

OpenFMT — трекер для Windows на основе [OpenMPT](https://openmpt.org/) со
встроенными звуковыми чипами: **YM2612** (OPN2, Mega Drive), **YM2151** (OPM),
**SN76489** (PSG) и OPL, который был в OpenMPT и раньше. Открывает для
редактирования файлы **Furnace** (`.fur`), **DefleMask** (`.dmf`), **VGM**,
музыку Nintendo DS **2SF** (`.mini2sf`), SNES **SPC** (`.spc`), **FamiTracker**
(`.ftm`, `.0cc`, `.dnm`) и модули ZX Spectrum **ProTracker** (`.pt2`, `.pt3`).

**Версия 0.1.9 — ранняя.** Шероховатости есть, см. «Известные проблемы».

## Что умеет

- Инструменты YM2612, YM2151 и SN76489 живут в слотах сэмплов обычного модуля
  OpenMPT и звучат через эмуляцию чипов (ymfm).
- Редакторы FM-инструментов (операторы, алгоритм, обратная связь, SSG-EG, LFO,
  случайный патч) и редактор макросов PSG. Редакторы FM и OPL рисуют схему
  алгоритма, отмечают несущие и модуляторы, показывают значения ползунков в
  понятных единицах, дают соло и мьют операторов для прослушивания и график
  огибающей каждого оператора с длительностями в миллисекундах, который можно
  тянуть мышью.
  Отдельно переведённые инструменты YM2612 на YM2151 продолжают воспринимать
  исходные команды LFO в паттерне; шкалы частоты и глубины приближаются.
- Импорт `.fur` и `.dmf`: паттерны, порядок, инструменты (в том числе
  макросы громкости ADSR), сэмплы и эффекты чипов, у которых есть аналог.
  Каналы YMZ280B играют сэмплами с панорамой как у чипа.
- Пресеты инструментов: `.fui` Furnace, `.dmp` DefleMask (YM2612, YM2151,
  PSG SMS), `.tfi`, `.opni`. Их можно прослушивать и перетаскивать из
  библиотеки инструментов в дереве слева.
- Импорт VGM (YM2612, YM2151, SN76489, ЦАП YM2612, YMZ280B, OKIM6295, PWM 32X
  и RF5C164 Mega CD; Master System / Game Gear) со слайдами,
  вибрато и подстройкой, кадр (или тик таймера игры) на строку. *Setup → General → Compact VGM
  import* упаковывает несколько кадров в строку ради читаемости, ценой
  точности звука. При большом числе PCM-кусков используются карты сэмплов
  инструментов: прежнего ограничения в 200 разных кусков ЦАПа больше нет.
  Также YM2608 (FM, ритм, SSG; PC-98), AY-3-8910, HuC6280 (PC Engine) и
  Game Boy; VGM с NES открывается песней FamiTracker.
- Импорт ProTracker 2 и ProTracker 3 / Vortex Tracker II (`.pt2`, `.pt3`, в том
  числе TurboSound на двух AY) — паттерны с инструментами AY для правки.
  *Setup → General → Exact PT2/PT3 import* играет их точным логом регистров AY.
- Импорт Nintendo 64 USF (.usf, .miniusf): голоса микшера становятся каналами с нотами и сэмплами.
  Неподдержанный аудиомикрокод сохраняется стереосэмплом. Библиотека .usflib должна лежать рядом с .miniusf.
- Импорт SPC (SNES): исполняется звуковой драйвер игры, голоса становятся
  каналами, сэмплы BRR — сэмплами с огибающими ADSR. Строки идут по тику
  драйвера, петля находится по музыке. Эхо чипа — встроенный плагин
  (*SNES Echo*), гауссова интерполяция чипа — режим передискретизации.
  *Setup → General → Compact SPC import* объединяет строки, если помещаются
  ноты, отпускания и границы петли. По умолчанию выключено: высота, громкость
  и панорама внутри объединённой строки приближаются. Неподходящие песни
  сохраняют исходную сетку.
- Импорт FamiTracker / 0CC / Dn-FamiTracker (2A03, VRC6, VRC7, FDS, MMC5, N163,
  Sunsoft 5B), играет перенесённый драйвер Dn-FamiTracker. Новые песни FamiTracker
  с выбором расширений (*File → New*), редактор инструментов во вкладке Samples
  (макросы, волны N163, FDS, патчи VRC7, раскладка DPCM), прослушка с клавиатуры,
  файлы `.fti` и `.dmc`, буквы эффектов FamiTracker в редакторе узоров. Песни
  сохраняются в `.mptm`.
- Перевод FM-инструментов: YM2612 ↔ YM2151 и OPL → YM2612 / YM2151, для одного
  инструмента или всей песни.
- Полифония: до четырёх чипов YM2612, YM2151 и SN76489 в песне, добавляются,
  когда песне не хватает голосов.
- Предупреждение CHIP LIMIT в строке состояния, когда нота теряется из-за
  нехватки аппаратных голосов или конфликта дорожек PSG.
- От одной до четырёх колонок эффектов на канал (меню шапки канала или
  перетаскивание края шапки).
- Вкладка пиано-ролла (Alt+R): вся песня нотами со слайдами, вибрато,
  арпеджио и громкостью, игра от курсора, соло каналов, режим инструментов.
- Вкладка General: полосы каналов и инструментов с цепочками эффектов и
  индикаторами уровня, общая цепочка посыла, громкости чипов. Каналы чипов
  играют через плагины канала и инструмента.
- Встроенные эффекты: Tempo Echo (задержка в строках узора), Equalizer, Room
  Reverb, Bitcrusher, Bus Compressor.
- Осциллографы по каналам в шапках каналов узора и на вкладке Scopes.
- Тёмный интерфейс.
- Песни с партиями чипов, сохранённые в OpenFMT, в комментарии подсказывают
  обычному OpenMPT, где взять OpenFMT.

## Как начать

Распакуйте архив и запустите `OpenFMT.exe`. Сборка портативная: настройки
хранятся рядом с программой (из-за файла `OpenFMT.portable`). Удалите его,
чтобы настройки хранились в `%APPDATA%\OpenFMT`.

Тёмный интерфейс включён по умолчанию и пока экспериментальный: выключается в
**View → Setup → Display → Dark interface**, затем перезапуск.

## Совместимость файлов

OpenFMT сохраняет обычные `.mptm` с дополнительными данными для инструментов
и эффектов чипов. Другие трекеры, **в том числе сам OpenMPT, партии чипов в
таких файлах правильно не сыграют.** Старые тестовые `.fmt` открываются.

## Известные проблемы

- Импорт Furnace рассчитан на версии Furnace из проверенных файлов; часть
  макросов, эффектов и особенностей чипов звучит иначе.
- Расширенный третий канал YM2612 (свои частоты операторов) пока не
  поддерживается.
- В компактном импорте VGM вибрато и арпеджио остаются построчной подстройкой
  и легато, а не 4xy / 0xy.
- Импорт SPC: модуляция высоты и смена настроек эха посреди песни не
  переносятся.
- ADPCM-B в YM2608 пока не поддерживается.
- Модули из архивов `.rar` не открываются (см. «Лицензия»).
- Проверено пока только на Windows 11.

## Лицензия

OpenFMT целиком распространяется по **GNU GPL только версии 3**
(GPL-3.0-only) — см. `COPYING`: эмуляция N163 взята из Mesen, а он под GPL
только версии 3. Это изменённая версия OpenMPT (код
OpenMPT под лицензией BSD 3-Clause, `LICENSE.OpenMPT`); часть логики воспроизведения
чипов перенесена из Furnace (GPL-2.0-or-later), воспроизведение FamiTracker —
из Dn-FamiTracker (GPL-2.0-or-later). Остальные компоненты и их
лицензии — в `NOTICE.md` и папке `Licenses`.

OpenFMT не связан с разработчиками OpenMPT и Furnace.
