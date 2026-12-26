#!/usr/bin/env python3
"""Builds the tracker for Linux: the same sources as in Windows (build/vs2022win10/OpenMPT.vcxproj),
shell/mfc and shell/qt on Qt, shell/linux in place of the system functions of Windows.

    python3 shell/linux/build.py [ninja arguments]

Packages (Debian names): g++ ninja-build mold llvm qt6-base-dev qt6-base-private-dev libxcb1-dev libwine-dev (declarations
of the Windows API only) libflac-dev libogg-dev libopus-dev libopusenc-dev libopusfile-dev libvorbis-dev
libmpg123-dev libasound2-dev libpulse-dev zlib1g-dev
"""
import glob, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import build  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
WINE = os.environ.get('WINE_HEADERS', '/usr/include/wine/wine/windows')
OBJ = os.path.join(ROOT, 'build', 'obj', 'shell', 'linux')
OUT = os.path.join(ROOT, 'bin', 'shell', 'linux')
PACKAGES = 'Qt6Widgets xcb flac libopusenc opusfile vorbis vorbisenc vorbisfile ogg opus libmpg123 alsa libpulse-simple zlib'.split()

# Файлы, у которых в Linux нет смысла; то, что от них нужно остальным, есть в shell/linux
WINDOWS_ONLY = {'mptrack/ExceptionHandler.cpp', 'mptrack/IPCWindow.cpp', 'mptrack/LinkResolver.cpp',
                'mptrack/MPTrackUtilWine.cpp', 'mptrack/MPTrackWine.cpp', 'misc/mptWine.cpp',
                'misc/mptFileCompression.cpp', 'mptrack/WineSetup.cpp', 'mptrack/WineSoundDeviceStub.cpp'}
SKIP_DEFINES = ('MPT_BUILD_MSVC', 'WIN32', 'NOMINMAX', '_CRT_', 'MPT_WITH_ASIO', 'MPT_WITH_DMO', 'FLAC__NO_DLL', 'LINK_MPG123_DLL', 'MPG123_NO_LARGENAME')
SYSTEM_INCLUDES = ('flac', 'lame', 'mpg123', 'ogg', 'opus', 'opusenc', 'opusfile', 'vorbis', 'asiomodern')


def run(*args):
    return subprocess.run(args, capture_output=True, text=True, check=True).stdout.split()


def real(path):
    """имя файла с теми буквами, какие у него на диске"""
    at = ROOT
    for part in path.split('/'):
        if not os.path.exists(os.path.join(at, part)):
            part = next(f for f in os.listdir(at) if f.lower() == part.lower())
        at = os.path.join(at, part)
    return os.path.relpath(at, ROOT)


def write(name, text):
    """только если изменилось: от времени файла зависит, что собирать заново"""
    path = os.path.join(ROOT, name)
    if not os.path.exists(path) or open(path).read() != text:
        with open(path, 'w') as f:
            f.write(text)


def main():
    defines, includes, sources = build.read_project()
    defines = [d for d in defines if not d.startswith(SKIP_DEFINES)] + ['UNICODE', '_UNICODE', 'OPENFMT_QT', 'WINVER=0x0A00', '_FILE_OFFSET_BITS=64', 'MPT_WITH_PULSEAUDIO', 'MPT_WITH_PULSEAUDIOSIMPLE']
    rel = lambda p: os.path.relpath(p, ROOT)
    includes = ['shell/linux', 'shell/mfc'] + [rel(i) for i in includes if rel(i).split('/')[1:2] == [] or rel(i).split('/')[1] not in SYSTEM_INCLUDES] + ['build/pch', '.']
    qt = run('pkg-config', '--cflags', *PACKAGES)
    qt_dir, qt_version = run('pkg-config', '--variable=includedir', 'Qt6Widgets')[0], run('pkg-config', '--modversion', 'Qt6Widgets')[0]
    private = [f'-I{qt_dir}/Qt{m}/{qt_version}{s}' for m in ('Core', 'Gui', 'Widgets') for s in ('', f'/Qt{m}')]
    moc = os.path.join(run('pkg-config', '--variable=libexecdir', 'Qt6Core')[0], 'moc')
    optimize = os.environ.get('OPENFMT_OPT', '-O2')
    # Без последнего ключа программа держала бы свою копию переменных Qt, а Qt мог бы пользоваться своей
    base = f'{optimize} -g1 -pthread -fno-strict-aliasing -fno-delete-null-pointer-checks -fwrapv -ffunction-sections -fdata-sections -mno-direct-extern-access'
    flags = ' '.join([f'-D{d}' for d in defines] + [f'-I{i}' for i in includes] + qt + private + [f'-idirafter {WINE}'])
    os.makedirs(OBJ, exist_ok=True)
    os.makedirs(OUT, exist_ok=True)
    os.environ['CCACHE_SLOPPINESS'] = 'pch_defines,time_macros'
    compiler = 'ccache ' if subprocess.run(['which', 'ccache'], capture_output=True).returncode == 0 else ''
    lines = ['ninja_required_version = 1.5', f'builddir = {rel(OBJ)}', f'base = {base}', f'flags = {flags}', f'moc = {moc}',
             # В исходниках встречается то, что MSVC прощает и при строгой проверке
             'cpp = -std=gnu++20 -fpermissive -fpch-preprocess -w',
             f'rule cc\n  command = {compiler}g++ -c $cpp $base $flags $extra -MMD -MF $out.d -o $out $in\n  depfile = $out.d\n  deps = gcc\n  description = $in',
             f'rule c\n  command = {compiler}gcc -c -std=gnu17 -w $base $extra -MMD -MF $out.d -o $out $in\n  depfile = $out.d\n  deps = gcc\n  description = $in',
             'rule pch\n  command = g++ -x c++-header $cpp $base $flags -MMD -MF $out.d -o $out $in\n  depfile = $out.d\n  deps = gcc\n  description = PCH',
             'rule moc\n  command = $moc $in -o $out',
             'rule rc\n  command = python3 shell/linux/resources.py $in $out\n  description = resources',
             'rule link\n  command = g++ -pthread -fuse-ld=mold -Wl,--gc-sections -o $out @$out.rsp $libs\n  rspfile = $out.rsp\n  rspfile_content = $in\n  description = $out', '']
    header = f'{rel(OBJ)}/all.h'
    write(header, '#include "shell/linux/platform.h"\n#include "build/pch/PCH.h"\n')
    lines += [f'build {header}.gch: pch {header}']
    objects = []

    def add(path, rule, extra='', order=''):
        out = f'{rel(OBJ)}/{path}.o'
        objects.append(out)
        # Циклы по точкам: с -O2 GCC оставил бы их по одной точке за шаг
        if path.startswith(('shell/', 'mptrack/')) and rule == 'cc':
            extra += ' -fvect-cost-model=dynamic'
        lines.extend([f'build {out}: {rule} {path}{order}', f'  extra = {extra}'])

    for s in sources:
        path = real(rel(s.path))
        if path in WINDOWS_ONLY or s.pch == 'Create':
            continue
        extra = ' '.join([f'-D{d}' for d in s.defines] + [f'-I{rel(i)}' for i in s.includes])
        if s.c:
            add(path, 'c', extra)
        elif s.pch == 'Use' or s.forced:
            if path == 'mptrack/FTInstrDlg.cpp':
                extra += ' -include shell/linux/widestream.h'
            if path == 'mptrack/Mptrack.cpp':
                tracker = extra
            add(path, 'cc', f'-include {header} {extra}', f' | {header}.gch')
        else:
            add(path, 'cc', f'-include shell/linux/platform.h {extra}')
    for folder in ('mfc', 'qt', 'linux'):
        for path in sorted(glob.glob(f'shell/{folder}/*.cpp', root_dir=ROOT)):
            if path in ('shell/linux/program.cpp', 'shell/linux/instances.cpp', 'shell/linux/crash.cpp', 'shell/linux/http.cpp'):
                add(path, 'cc', f'-include {header} {tracker}', f' | {header}.gch')
                continue
            add(path, 'cc', '-include shell/linux/platform.h -DOPENFMT_QT_LAYER' if folder != 'mfc' else '-include shell/linux/platform.h')
    # Библиотеки, которых нет в дистрибутивах или которые там без нужного
    for path in sorted(glob.glob('include/ancient/src/**/*.cpp', root_dir=ROOT, recursive=True)):
        lines += [f'build {rel(OBJ)}/{path}.o: ancient {path}']
        objects.append(f'{rel(OBJ)}/{path}.o')
    lines.insert(10, f'rule ancient\n  command = {compiler}g++ -c -std=gnu++20 -w $base $extra -Iinclude/ancient/api -Iinclude/ancient/api/ancient -Iinclude/ancient/src -MMD -MF $out.d -o $out $in\n  depfile = $out.d\n  deps = gcc')
    parts = ('bit_stream_reader', 'lh_new_decoder', 'pma_common', 'tree_decode')  # их включают в себя другие
    for path in sorted(p for p in glob.glob('include/lhasa/lib/*.c', root_dir=ROOT) if os.path.basename(p)[:-2] not in parts):
        add(path, 'c', '-Iinclude/lhasa/lib/public -Iinclude/lhasa/lib -Iinclude/lhasa/lib/public/lhasa')
    for name in ('ioapi', 'unzip', 'zip'):
        add(f'include/zlib/contrib/minizip/{name}.c', 'c', '-Iinclude/zlib')
    # Кодировщик MP3
    for path in sorted(glob.glob('include/lame/libmp3lame/*.c', root_dir=ROOT) + glob.glob('include/lame/libmp3lame/vector/xmm*.c', root_dir=ROOT)):
        add(path, 'c', '-DHAVE_CONFIG_H -Ishell/linux/lame -Iinclude/lame -Iinclude/lame/include -Iinclude/lame/libmp3lame -Iinclude/lame/mpglib')
    # В PortAudio из дистрибутива есть JACK, которого может не быть на другом компьютере
    audio = 'include/portaudio/src'
    for name in [f'common/pa_{n}' for n in ('allocation', 'converters', 'cpuload', 'debugprint', 'dither', 'front', 'process', 'ringbuffer', 'stream', 'trace')] + ['hostapi/alsa/pa_linux_alsa', 'os/unix/pa_unix_hostapis', 'os/unix/pa_unix_util']:
        add(f'{audio}/{name}.c', 'c', f'-DPA_USE_ALSA=1 -DPA_LITTLE_ENDIAN -DHAVE_CLOCK_GETTIME -Iinclude/portaudio/include -I{audio}/common -I{audio}/os/unix')
    for path, api in (('include/rtmidi/RtMidi.cpp', '-D__LINUX_ALSA__'), ('include/rtaudio/RtAudio.cpp', '-D__LINUX_ALSA__ -D__LINUX_PULSE__')):
        lines += [f'build {rel(OBJ)}/{path}.o: ancient {path}', f'  extra = {api}']
        objects.append(f'{rel(OBJ)}/{path}.o')
    # Ресурсы: те же, что внутри программы для Windows
    res = f'{rel(OBJ)}/mptrack.res'
    deps = [os.path.join(d, f) for d, _, names in os.walk(os.path.join(ROOT, 'mptrack', 'res')) for f in sorted(names)] + [os.path.join(ROOT, 'mptrack', 'resource.h')]
    lines += [f'build {res}: rc mptrack/mptrack.rc | shell/linux/resources.py {" ".join(rel(d).replace(" ", "$ ") for d in deps)}']
    asm = f'{rel(OBJ)}/resources.s'
    write(asm, f'.section .rodata\n.balign 16\n.global OpenFMTResources\n.global OpenFMTResourcesEnd\nOpenFMTResources:\n.incbin "{res}"\nOpenFMTResourcesEnd:\n.byte 0\n.section .note.GNU-stack,"",@progbits\n')
    lines += [f'rule as\n  command = gcc -c $in -o $out', f'build {asm}.o: as {asm} | {res}']
    objects.append(f'{asm}.o')
    exe = f'{rel(OUT)}/openfmt'
    libs = ' '.join(run('pkg-config', '--libs', *PACKAGES)) + ' -ldl -latomic'
    lines += [f'build {exe}: link {" ".join(objects)}', f'  libs = {libs}', f'default {exe}', '']
    path = f'{rel(OBJ)}/build.ninja'
    write(path, '\n'.join(lines))
    sys.exit(subprocess.run(['ninja', '-f', path] + sys.argv[1:], cwd=ROOT).returncode)


if __name__ == '__main__':
    main()
