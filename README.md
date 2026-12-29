# OpenFMT

OpenFMT is a project based on [OpenMPT](https://openmpt.org/) with major improvements to features and visual design. Notably: a proper dark theme, a timeline, support for several classic FM chips, VST3 and CLAP plugins, and OFM8, our own eight-operator synthesizer. Every synth has a customizable randomizer.

*Русская версия ниже.*

## Running

Windows: unzip and run `OpenFMT.exe`. Settings are kept next to the program. Delete `OpenFMT.portable` to keep them in `%APPDATA%\OpenFMT`.

Linux: install the `.deb`, or unpack the archive and run `openfmt`. `install.sh` adds it to the menu. Ubuntu 24.04, Debian 13 or newer systems are needed. Plugins made for Windows work through Wine. Settings are kept in `~/.config/OpenFMT`. This is the first version for Linux.

New songs and songs with a timeline are saved as `.fmt`, imported ones as `.mptm`. The original OpenMPT does not play their chip parts.

The interface language is set on the first start and in Options > General: English, Russian, Ukrainian, German, Spanish, French, Polish, Portuguese, Japanese, Chinese.

Supported formats: `.fmt` `.fur` `.dmf` `.vgm` `.vgz` `.ftm` `.0cc` `.dnm` `.pt2` `.pt3` `.spc` `.2sf` `.usf` `.gbs` `.bbsong` and all OpenMPT formats.
FM patches: `.fui` `.dmp` `.tfi` `.opni` `.y12` `.vgi` `.opm` `.gyb` `.wopn`.

[What changed in each version](CHANGELOG.md)

## License

GPL-3.0-only (`COPYING`). Based on OpenMPT (BSD 3-Clause), with code from Furnace and Dn-FamiTracker. Details: `NOTICE.md`.

---

# OpenFMT (по-русски)

OpenFMT — проект на базе [OpenMPT](https://openmpt.org/), со значительными доработками функционала и визуального оформления. В частности, нормальная тёмная тема, таймлайн, поддержка нескольких старых FM-чипов, плагины VST3 и CLAP, а также собственный восьмиоператорный синтезатор OFM8. Все синты имеют кастомизируемый рандомизатор.

## Запуск

Windows: распакуйте архив и запустите `OpenFMT.exe`. Настройки хранятся рядом с программой. Удалите `OpenFMT.portable`, чтобы хранить их в `%APPDATA%\OpenFMT`.

Linux: установите `.deb` или распакуйте архив и запустите `openfmt`. `install.sh` добавит его в меню. Нужны Ubuntu 24.04, Debian 13 или системы новее. Плагины для Windows работают через Wine. Настройки хранятся в `~/.config/OpenFMT`. Это первая версия для Linux.

Новые песни и песни с таймлайном сохраняются в `.fmt`, импортированные — в `.mptm`. Оригинальный OpenMPT партии чипов в них не играет.

Язык интерфейса выбирается при первом запуске и в Options > General: английский, русский, украинский, немецкий, испанский, французский, польский, португальский, японский, китайский.

Поддерживаемые форматы: `.fmt` `.fur` `.dmf` `.vgm` `.vgz` `.ftm` `.0cc` `.dnm` `.pt2` `.pt3` `.spc` `.2sf` `.usf` `.gbs` `.bbsong` и все форматы OpenMPT.
FM-тембры: `.fui` `.dmp` `.tfi` `.opni` `.y12` `.vgi` `.opm` `.gyb` `.wopn`.

[Что менялось в каждой версии](CHANGELOG.ru.md)

## Лицензия

GPL-3.0-only (`COPYING`). Основа — OpenMPT (BSD 3-Clause), код из Furnace и Dn-FamiTracker. Подробности — `NOTICE.md`.
