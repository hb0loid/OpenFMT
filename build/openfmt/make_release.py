"""Собирает пакет выпуска OpenFMT: папку и zip рядом с ней.

    python build/openfmt/make_release.py [папка для выпуска]

Берёт OpenFMT.exe новой оболочки (python shell/build.py qt) и всё, что нужно
рядом с ним: библиотеки и переходники плагинов (Release из build/vs2022win10;
другую папку с ними задаёт OPENFMT_RELEASE_BIN), раскладки клавиатуры, README, COPYING,
NOTICE и лицензии компонентов. Библиотеку инструментов и демо Furnace не
кладёт — они не наши.
"""
import hashlib
import os
import re
import shutil
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TRACKER = ROOT / 'bin/shell/qt/OpenFMT.exe'
BIN = Path(os.environ.get('OPENFMT_RELEASE_BIN', ROOT / 'bin/release/vs2022-win10-static/amd64'))
BIN_X86 = BIN.parent / 'x86'

# Лицензии компонентов: тот же список, что у OpenMPT
# (build/auto/update_package_template.cmd), без UnRAR и с ymfm.
LICENSES = {
    'LICENSE.OpenMPT': 'License.OpenMPT.txt',
    'include/clap/LICENSE.txt': 'License.CLAP.txt',
    'include/vst3/LICENSE.txt': 'License.VST3-SDK.txt',
    'include/ymfm/LICENSE': 'License.ymfm.txt',
    'include/nsfplay/README.md': 'License.nsfplay.txt',
    'include/emu2413/README.md': 'License.emu2413.txt',
    'src/mpt/LICENSE.BSD-3-Clause.txt': 'License.mpt.BSD-3-Clause.txt',
    'src/mpt/LICENSE.BSL-1.0.txt': 'License.mpt.BSL-1.0.txt',
    'include/ancient/LICENSE': 'License.ancient.txt',
    'include/ancient/LICENSE.bzip2': 'License.ancient.bzip2.txt',
    'include/flac/COPYING.Xiph': 'License.FLAC.txt',
    'include/lame/COPYING': 'License.lame.txt',
    'include/lhasa/COPYING.md': 'License.lhasa.txt',
    'include/mpg123/COPYING': 'License.mpg123.txt',
    'include/mpg123/AUTHORS': 'License.mpg123.Authors.txt',
    'include/nlohmann-json/LICENSE.MIT': 'License.nlohmann-json.txt',
    'include/ogg/COPYING': 'License.ogg.txt',
    'include/opus/COPYING': 'License.Opus.txt',
    'include/opusenc/COPYING': 'License.Opusenc.txt',
    'include/opusenc/AUTHORS': 'License.Opusenc.Authors.txt',
    'include/opusfile/COPYING': 'License.Opusfile.txt',
    'include/portaudio/LICENSE.txt': 'License.PortAudio.txt',
    'include/r8brain/LICENSE': 'License.R8Brain.txt',
    'shell/qt/licenses/LGPL-3.0-only.txt': 'License.Qt.LGPL-3.0.txt',
    'shell/qt/licenses/Qt-ThirdParty.txt': 'License.Qt-ThirdParty.txt',
    'include/rtaudio/LICENSE': 'License.RtAudio.txt',
    'include/rtkit/rtkit.h': 'License.RealtimeKit.txt',
    'include/rtmidi/LICENSE': 'License.RtMidi.txt',
    'include/SignalsmithStretch/SignalsmithStretch/LICENSE.txt': 'License.SignalsmithStretch.txt',
    'include/rubberband/COPYING': 'License.RubberBand.txt',
    'soundlib/Nanowarp.LICENSE.txt': 'License.nanowarp.txt',
    'include/vorbis/COPYING': 'License.Vorbis.txt',
    'include/zlib/LICENSE': 'License.zlib.txt',
    'include/zlib/contrib/minizip/LICENSE.Info-Zip': 'License.minizip.txt',
}

PROGRAM = ['openmpt-lame.dll', 'openmpt-mpg123.dll',
           'PluginBridge-amd64.exe', 'PluginBridgeLegacy-amd64.exe']


def version():
    text = (ROOT / 'mptrack/OpenFMTVersion.h').read_text(encoding='utf-8')
    return re.search(r'#define OPENFMT_VERSION_A "([^"]+)"', text).group(1)


def documents(out):
    out.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ROOT / 'README.md', out / 'README.md')
    shutil.copy2(ROOT / 'CHANGELOG.md', out / 'CHANGELOG.md')
    shutil.copy2(ROOT / 'CHANGELOG.ru.md', out / 'CHANGELOG.ru.md')
    shutil.copy2(ROOT / 'COPYING', out / 'COPYING.txt')
    shutil.copy2(ROOT / 'NOTICE.md', out / 'NOTICE.md')
    licenses = out / 'Licenses'
    licenses.mkdir()
    for source, dest in LICENSES.items():
        shutil.copy2(ROOT / source, licenses / dest)


def main():
    if len(sys.argv) == 3 and sys.argv[1] == '--documents':  # для linux/package.sh
        documents(Path(sys.argv[2]))
        return
    target = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT.parent.parent / 'release'
    name = f'OpenFMT-{version()}-win64'
    out = target / name
    if out.exists():
        # Если из этой папки уже запускали программу, в ней лежат чьи-то
        # настройки — стирать её нельзя.
        if (out / 'mptrack.ini').exists():
            sys.exit(f'{out} is in use (mptrack.ini found) — not overwriting it. Pass another folder.')
        shutil.rmtree(out)
    out.mkdir(parents=True)

    shutil.copy2(TRACKER, out / 'OpenFMT.exe')
    for file in PROGRAM:
        shutil.copy2(BIN / file, out / file)
    for file in ('PluginBridge-x86.exe', 'PluginBridgeLegacy-x86.exe'):
        shutil.copy2(BIN_X86 / file, out / file)
    shutil.copytree(ROOT / 'packageTemplate/extraKeymaps', out / 'extraKeymaps')
    (out / 'OpenFMT.portable').write_bytes(b'')
    documents(out)

    archive = target / f'{name}.zip'
    if archive.exists():
        archive.unlink()
    with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for path in sorted(out.rglob('*')):
            if path.is_file():
                z.write(path, Path(name) / path.relative_to(out))
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    # Перевод строки только LF: иначе `sha256sum -c` считает \r частью имени файла.
    (target / f'{name}.zip.sha256').write_bytes(f'{digest}  {archive.name}\n'.encode('ascii'))
    print(archive, archive.stat().st_size, digest)


if __name__ == '__main__':
    main()
