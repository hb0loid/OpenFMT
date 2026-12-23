# OpenFMT

OpenFMT is a project based on [OpenMPT](https://openmpt.org/) with major improvements to features and visual design. Notably: a proper dark theme, a timeline, support for several classic FM chips, VST3 and CLAP plugins, and OFM8, our own eight-operator synthesizer. Every synth has a customizable randomizer.

*Русская версия ниже.*

## Running

Unzip and run `OpenFMT.exe`. New songs and songs with a timeline are saved as `.fmt`, imported ones as `.mptm`. The original OpenMPT does not play their chip parts. Settings are kept next to the program. Delete `OpenFMT.portable` to keep them in `%APPDATA%\OpenFMT`.

The interface language is set on the first start and in Options > General: English, Russian, Ukrainian, German, Spanish, French, Polish, Portuguese, Japanese, Chinese.

On Linux, install `openfmt_*_amd64.deb` (Linux Mint 27, Ubuntu 26.04 or newer). This is a player with patterns and oscilloscopes, without editing. On other systems build it: `make CONFIG=gcc QT=1 install-openfmt`. It needs g++, Qt 6, PulseAudio, mpg123, vorbis and zlib development packages.

Supported formats: `.fmt` `.fur` `.dmf` `.vgm` `.vgz` `.ftm` `.0cc` `.dnm` `.pt2` `.pt3` `.spc` `.2sf` `.usf` `.bbsong` and all OpenMPT formats.
FM patches: `.fui` `.dmp` `.tfi` `.opni` `.y12` `.vgi` `.opm` `.gyb` `.wopn`.

## License

GPL-3.0-only (`COPYING`). Based on OpenMPT (BSD 3-Clause), with code from Furnace and Dn-FamiTracker. Details: `NOTICE.md`.

---

# OpenFMT (по-русски)

OpenFMT — проект на базе [OpenMPT](https://openmpt.org/), со значительными доработками функционала и визуального оформления. В частности, нормальная тёмная тема, таймлайн, поддержка нескольких старых FM-чипов, плагины VST3 и CLAP, а также собственный восьмиоператорный синтезатор OFM8. Все синты имеют кастомизируемый рандомизатор.

## Запуск

Распакуйте архив и запустите `OpenFMT.exe`. Новые песни и песни с таймлайном сохраняются в `.fmt`, импортированные — в `.mptm`. Оригинальный OpenMPT партии чипов в них не играет. Настройки хранятся рядом с программой. Удалите `OpenFMT.portable`, чтобы хранить их в `%APPDATA%\OpenFMT`.

Язык интерфейса выбирается при первом запуске и в Options > General: английский, русский, украинский, немецкий, испанский, французский, польский, португальский, японский, китайский.

В Linux установите `openfmt_*_amd64.deb` (Linux Mint 27, Ubuntu 26.04 или новее). Это плеер с паттернами и осциллографами, без редактирования. В других системах его можно собрать: `make CONFIG=gcc QT=1 install-openfmt`. Нужны g++ и пакеты для разработки Qt 6, PulseAudio, mpg123, vorbis и zlib.

Поддерживаемые форматы: `.fmt` `.fur` `.dmf` `.vgm` `.vgz` `.ftm` `.0cc` `.dnm` `.pt2` `.pt3` `.spc` `.2sf` `.usf` `.bbsong` и все форматы OpenMPT.
FM-тембры: `.fui` `.dmp` `.tfi` `.opni` `.y12` `.vgi` `.opm` `.gyb` `.wopn`.

## Лицензия

GPL-3.0-only (`COPYING`). Основа — OpenMPT (BSD 3-Clause), код из Furnace и Dn-FamiTracker. Подробности — `NOTICE.md`.
