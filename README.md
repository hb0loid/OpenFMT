# OpenFMT

Music tracker for Windows based on [OpenMPT](https://openmpt.org/), with built-in sound chips. Early preview.

*Русская версия ниже.*

## Chips

- FM: YM2612, YM2151, YM2414 (OPZ), OPL, OFM8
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

## Build a sound in OFM8

OFM8 is OpenFMT’s eight-operator FM synthesizer. Each node on the graph is an operator. Connect it to **Out** to hear it directly, or to another operator to change that operator’s timbre.

1. In an **MPTM** song, open **Samples** and select an empty slot. Open the arrow next to **New Sample** and choose **Initialize OFM8 Instrument**. This replaces the contents of the selected slot.
2. Play a note. Follow a wire to **Out**, then roll the wheel over its source node to change the level. The node shows the envelope and lights up as the note plays.
3. Drag from the dot on the right of one node to the dot on the left of another. Roll the wheel over the wire to adjust modulation. Right-click the wire to remove it.

Drag a new wire into empty space to add an operator if one is free. Right-click a node to solo it, then right-click again to leave solo mode. **Shift + right-click** toggles mute. **Ctrl + drag** copies an operator’s sound onto another node and **Shift + drag** swaps their sounds. Both keep the wiring in place.

## Random for FM and PSG

Choose a sound category such as **Bass** or **Bell** and click **Random**. Use **Ctrl+Z** to undo. To explore variations of a sound you like, open **Options** next to **Random**, select **Mutation** and start with **Strength** at 25%.

| Mode | What it does |
| --- | --- |
| Classic | Generates a sound in the selected category. |
| Creative | Combines traits from two generated sounds. |
| Experimental | Explores wider changes in harmonics and timbre. |
| Mutation | Varies the current instrument. |
| Hybrid | Combines the current instrument with a sound you captured. |

For **Hybrid**, open **Options** on the source instrument and click **Capture B**. This selects Hybrid. Switch to a second instrument of the same type and click **Random** there. Capture B again after restarting OpenFMT.

**Strength** controls how much can change. At 0% the instrument stays unchanged. Uncheck groups in **Options** to keep their settings. In FM editors, click a node’s padlock to protect that operator from Random.

**Previous** and **Next** browse up to 64 sounds per instrument type for this session. **+ Favorite** saves the current sound in your local profile. Open **Favorites** to recall it, or click **- Favorite** to remove it. You can save up to 64 favorites per type. Save the song as `.mptm` to share the instrument you used.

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

- FM: YM2612, YM2151, YM2414 (OPZ), OPL, OFM8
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

## Как собрать звук в OFM8

OFM8 — восьмиоператорный FM-синтезатор OpenFMT. Каждый узел на схеме — один оператор. Если соединить его с **Out**, его будет слышно напрямую. Если подключить ко входу другого оператора, он будет менять тембр этого оператора.

1. В модуле **MPTM** откройте **Samples** и выберите пустой слот. Нажмите стрелку рядом с **New Sample** и выберите **Initialize OFM8 Instrument**. Команда заменяет содержимое выбранного слота.
2. Сыграйте ноту. Найдите узел, от которого идёт провод к **Out**, и покрутите над ним колесо мыши, чтобы изменить громкость. В узле видна огибающая, а во время звучания он подсвечивается.
3. Протяните провод от точки справа на одном узле к точке слева на другом. Колесо мыши над проводом меняет глубину модуляции. Правый щелчок удаляет провод.

Потяните новый провод в пустое место, чтобы добавить оператор, если есть свободный. Правый щелчок по узлу включает соло, повторный возвращает остальные операторы. **Shift + правый щелчок** выключает или включает оператор. Перетащите узел на другой с **Ctrl**, чтобы скопировать звук, или с **Shift**, чтобы обменять звуки местами. Связи сохранятся.

## Random для FM и PSG

Выберите категорию звука, например **Bass** или **Bell**, и нажмите **Random**. Отменить изменение можно через **Ctrl+Z**. Если звук уже нравится и нужны близкие варианты, откройте **Options** рядом с **Random**, выберите **Mutation** и начните со **Strength** около 25%.

| Режим | Что делает |
| --- | --- |
| Classic | Создаёт звук выбранной категории. |
| Creative | Сочетает черты двух сгенерированных звуков. |
| Experimental | Смелее меняет гармоники и тембр. |
| Mutation | Создаёт вариации текущего инструмента. |
| Hybrid | Сочетает текущий инструмент с выбранным вами звуком. |

Для **Hybrid** откройте **Options** у инструмента-источника и нажмите **Capture B**. Режим Hybrid включится автоматически. Перейдите ко второму инструменту того же типа и нажмите **Random** уже там. После перезапуска OpenFMT источник нужно выбрать заново.

**Strength** задаёт степень изменений. При 0% звук остаётся прежним. Снимите галочки с групп параметров в **Options**, чтобы сохранить их настройки. В FM-редакторах замок на узле защищает оператор от изменений при генерации.

Кнопки **Previous** и **Next** позволяют вернуться к любому из последних 64 звуков за сеанс для каждого типа инструмента. **+ Favorite** сохраняет текущий звук в локальном профиле. Чтобы вернуть его, откройте **Favorites**, а чтобы удалить из избранного, нажмите **- Favorite**. Для каждого типа можно сохранить до 64 избранных звуков. Чтобы передать инструмент вместе с песней, сохраните модуль в `.mptm`.

## Сборка

Visual Studio 2022 с C++ и MFC — команда выше.

## Лицензия

GPL-3.0-only (`COPYING`). Основа — OpenMPT (BSD 3-Clause), код из Furnace и Dn-FamiTracker. Подробности — `NOTICE.md`.
