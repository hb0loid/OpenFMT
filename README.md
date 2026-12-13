# OpenFMT

Music tracker for Windows based on [OpenMPT](https://openmpt.org/), with built-in sound chips. Early preview.

*Русская версия ниже.*

## Chips

- FM: YM2612, YM2151, YM2414 (OPZ), OPL
- PSG: SN76489, AY-3-8910
- NES: 2A03, VRC6, VRC7, FDS, MMC5, N163, Sunsoft 5B

## Import

- Furnace `.fur`, DefleMask `.dmf`
- VGM / VGZ
- FamiTracker `.ftm`, `.0cc`, `.dnm`
- ProTracker `.pt2`, `.pt3`
- SNES `.spc`, Nintendo DS `.2sf`, Nintendo 64 `.usf`
- FM patches and banks: `.fui`, `.dmp`, `.tfi`, `.opni`, `.y12`, `.vgi`, `.opm`, `.gyb`, `.wopn`

## Features

- FM and PSG instrument editors
- FM conversion between chips
- Up to four YM2612, YM2151 and SN76489 per song
- Piano roll
- Effect chains per channel and instrument
- Oscilloscopes
- Dark interface

## Usage

Unzip and run `OpenFMT.exe`. Settings are kept next to the program; delete `OpenFMT.portable` to keep them in `%APPDATA%\OpenFMT`.

Songs are saved as `.mptm`. OpenMPT does not play their chip parts.

## Building

Visual Studio 2022 with C++ and MFC:

```
MSBuild build\vs2022win10\OpenMPT.vcxproj -p:Configuration=Release -p:Platform=x64
```

## License

GPL-3.0-only (`COPYING`). Based on OpenMPT (BSD 3-Clause), with code from Furnace and Dn-FamiTracker. Details: `NOTICE.md`.

---

# OpenFMT (по-русски)

Трекер для Windows на основе [OpenMPT](https://openmpt.org/) со встроенными звуковыми чипами. Ранняя версия.

## Чипы

- FM: YM2612, YM2151, YM2414 (OPZ), OPL
- PSG: SN76489, AY-3-8910
- NES: 2A03, VRC6, VRC7, FDS, MMC5, N163, Sunsoft 5B

## Импорт

- Furnace `.fur`, DefleMask `.dmf`
- VGM / VGZ
- FamiTracker `.ftm`, `.0cc`, `.dnm`
- ProTracker `.pt2`, `.pt3`
- SNES `.spc`, Nintendo DS `.2sf`, Nintendo 64 `.usf`
- FM-тембры и банки: `.fui`, `.dmp`, `.tfi`, `.opni`, `.y12`, `.vgi`, `.opm`, `.gyb`, `.wopn`

## Возможности

- Редакторы FM- и PSG-инструментов
- Перевод FM-инструментов между чипами
- До четырёх YM2612, YM2151 и SN76489 в песне
- Пиано-ролл
- Цепочки эффектов на канал и инструмент
- Осциллографы
- Тёмный интерфейс

## Запуск

Распакуйте и запустите `OpenFMT.exe`. Настройки хранятся рядом с программой; удалите `OpenFMT.portable`, чтобы хранить их в `%APPDATA%\OpenFMT`.

Песни сохраняются в `.mptm`. OpenMPT партии чипов в них не играет.

## Сборка

Visual Studio 2022 с C++ и MFC — команда выше.

## Лицензия

GPL-3.0-only (`COPYING`). Основа — OpenMPT (BSD 3-Clause), код из Furnace и Dn-FamiTracker. Подробности — `NOTICE.md`.
