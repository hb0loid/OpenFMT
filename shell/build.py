#!/usr/bin/env python3
"""Builds the tracker without Visual Studio's own project: with the MFC replacement (shell/mfc)
and, optionally, on Qt (shell/qt). Sources and settings come from OpenMPT.vcxproj.

    python shell/build.py [mfc|win32|qt] [ninja arguments]

mfc    the original library, to compare against
win32  shell/mfc on real windows
qt     shell/mfc on Qt
"""
import os, re, subprocess, sys
import xml.etree.ElementTree as ET

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
PROJ = os.path.join(ROOT, 'build', 'vs2022win10')
VS = r'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools'
# Готовые библиотеки (flac, opus...) и lame/mpg123 собраны в основной папке проекта.
LIBS = os.environ.get('OPENFMT_LIBS', os.path.normpath(os.path.join(ROOT, '..', 'OpenMPT-FMT')))
QT = os.environ.get('OPENFMT_QT_DIR', os.path.normpath(os.path.join(ROOT, '..', 'qt', 'static')))
CONFIG = 'Release|x64'
NS = '{http://schemas.microsoft.com/developer/msbuild/2003}'
QT_LIBS = '''qwindows.lib Qt6Widgets.lib Qt6Gui.lib Qt6Core.lib Qt6BundledFreetype.lib Qt6BundledHarfbuzz.lib
Qt6BundledLibpng.lib Qt6BundledPcre2.lib Qt6BundledZLIB.lib'''.split()
WIN_LIBS = '''kernel32 user32 gdi32 winspool comdlg32 advapi32 shell32 ole32 oleaut32 uuid odbc32 odbccp32 comctl32
shlwapi uxtheme msimg32 oleacc imm32 winmm htmlhelp gdiplus rpcrt4 ws2_32 version'''.split()
QT_WIN_LIBS = '''netapi32 userenv dwmapi setupapi shcore wtsapi32 d3d11 d3d12 dxgi dxguid dwrite d2d1 d3d9 synchronization
runtimeobject ntdll authz icuuc icuin mpr mscms uiautomationcore'''.split()


def vc_env():
    out = subprocess.run(f'"{VS}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul 2>&1 && set', shell=True, capture_output=True, text=True, errors='replace').stdout
    env = dict(l.split('=', 1) for l in out.splitlines() if '=' in l)
    if 'INCLUDE' not in env:
        sys.exit('vcvars64.bat failed')
    return env


def deps_prefix(env):
    # Начало строк cl /showIncludes зависит от языка Visual Studio; ninja сравнивает байты.
    probe = os.path.join(ROOT, 'build', 'obj', 'shell', 'probe')
    os.makedirs(probe, exist_ok=True)
    with open(os.path.join(probe, 'a.h'), 'w') as f:
        f.write('\n')
    with open(os.path.join(probe, 'a.cpp'), 'w') as f:
        f.write('#include "a.h"\n')
    cl = subprocess.run('where cl', shell=True, env=env, capture_output=True, text=True).stdout.splitlines()[0]
    out = subprocess.run([cl, '/nologo', '/c', '/showIncludes', '/Fo' + os.path.join(probe, 'a.obj'), os.path.join(probe, 'a.cpp')], env=env, capture_output=True).stdout
    line = next(l for l in out.splitlines() if l.rstrip().endswith(b'a.h'))
    return line[:line.index(probe.encode('ascii'))].rstrip()


def applies(node):
    c = node.get('Condition', '')
    return not c or CONFIG in c


def native(folder, name):
    return os.path.normpath(os.path.join(folder, name.replace('\\', os.sep)))


def split(text, *parents):
    out = []
    for part in (text or '').split(';'):
        part = part.strip()
        if part.startswith('%('):
            for p in parents:
                out += p
        elif part:
            out.append(part)
    return out


class Source:
    def __init__(self, path):
        self.path = path
        self.defines, self.includes, self.pch, self.forced, self.c, self.loose = [], [], 'Use', True, path.lower().endswith('.c'), False


def read_project():
    tree = ET.parse(os.path.join(PROJ, 'OpenMPT.vcxproj')).getroot()
    defines, includes = [], []
    for group in tree.findall(NS + 'ItemDefinitionGroup'):
        if not applies(group):
            continue
        cl = group.find(NS + 'ClCompile')
        if cl is not None:
            defines = split(cl.findtext(NS + 'PreprocessorDefinitions'), defines)
            includes = split(cl.findtext(NS + 'AdditionalIncludeDirectories'), includes)
    includes = [native(PROJ, i) for i in includes if '$(' not in i]
    sources = []

    def add(node, folder, variables):
        text = node.get('Include')
        for k, v in variables.items():
            text = text.replace(k, v)
        for name in text.split(';'):
            s = Source(native(folder, name))
            for e in node:
                if not applies(e):
                    continue
                tag, val = e.tag[len(NS):], e.text or ''
                for k, v in variables.items():
                    val = val.replace(k, v)
                if tag == 'PreprocessorDefinitions':
                    s.defines = split(val)
                elif tag == 'AdditionalIncludeDirectories':
                    s.includes = [native(folder, i) for i in split(val)]
                elif tag == 'PrecompiledHeader':
                    s.pch = val
                elif tag == 'ForcedIncludeFiles':
                    s.forced = bool(val)
                elif tag == 'ConformanceMode':
                    s.loose = val == 'false'
                elif tag == 'ExcludedFromBuild' and val == 'true':
                    s = None
                    break
            if s:
                sources.append(s)

    for group in tree.findall(NS + 'ItemGroup'):
        for node in group.findall(NS + 'ClCompile'):
            if node.get('Include') and applies(node):
                add(node, PROJ, {})
    folder = os.path.join(ROOT, 'build') + os.sep
    usf = ET.parse(os.path.join(folder, 'lazyusf2.targets')).getroot()
    variables = {'$(LazyUSF2Dir)': os.path.join(ROOT, 'include', 'lazyusf2') + os.sep, '$(MSBuildThisFileDirectory)': folder}
    for group in usf.findall(NS + 'ItemGroup'):
        for node in group.findall(NS + 'ClCompile'):
            if node.get('Include'):
                add(node, folder, variables)
    return defines + ['MPT_WITH_LAZYUSF2'], includes, sources


def esc(p):
    return p.replace('$', '$$').replace(' ', '$ ').replace(':', '$:')


def generate(mode, env):
    defines, includes, sources = read_project()
    obj = os.path.join(ROOT, 'build', 'obj', 'shell', mode)
    out = os.path.join(ROOT, 'bin', 'shell', mode)
    os.makedirs(obj, exist_ok=True)
    os.makedirs(out, exist_ok=True)
    shell_dir = os.path.join(ROOT, 'shell')
    defines = defines + ['_UNICODE', 'UNICODE']
    if mode != 'mfc':
        includes = [os.path.join(shell_dir, 'mfc')] + includes
    if mode == 'qt':
        defines.append('OPENFMT_QT')
    includes.append(os.path.join(ROOT, 'build', 'pch'))
    base = '/nologo /c /utf-8 /W3 /wd4828 /wd4267 /wd4244 /wd4996 /diagnostics:column /O2 /Oi /GF /Gm- /EHsc /MT /GS /Gy /fp:precise /Zc:wchar_t /Zc:forScope /Zc:inline /Gd /FC /Gw /Zc:checkGwOdr /Z7 /bigobj'
    cpp = '/TP /std:c++20 /permissive- /Zc:preprocessor /Zc:__cplusplus'
    flags = ' '.join(f'/D{d}' for d in defines) + ' ' + ' '.join(f'/I"{i}"' for i in includes)
    lines = ['ninja_required_version = 1.5', f'builddir = {esc(obj)}', 'msvc_deps_prefix = @PREFIX@',
             f'base = {base}', f'flags = {flags}', f'cpp = {cpp}',
             'rule cc', '  command = cl $base $flags $extra /showIncludes /Fo$out $in', '  deps = msvc', '  description = $short',
             'rule rc', '  command = rc /nologo $flags $extra /fo $out $in', '  description = rc $in',
             'rule link', '  command = link @$out.rsp', '  rspfile = $out.rsp', '  rspfile_content = $args $in_newline', '  description = link $out',
             'rule moc', '  command = $moc $in -o $out', '  description = moc $in', '']
    pch = os.path.join(obj, 'PCH.pch')
    pch_src = next(s for s in sources if s.pch == 'Create')
    lines += [f'build {esc(os.path.join(obj, "PCH.obj"))} | {esc(pch)}: cc {esc(pch_src.path)}', f'  extra = $cpp /FI"PCH.h" /Yc"PCH.h" /Fp"{pch}"', '  short = PCH', '']
    objs = [os.path.join(obj, 'PCH.obj')]
    seen = set()
    for s in sources:
        if s is pch_src:
            continue
        rel = os.path.relpath(s.path, ROOT)
        o = os.path.join(obj, os.path.splitext(rel)[0] + '.obj')
        if o.lower() in seen:
            o = os.path.join(obj, rel + '.obj')
        seen.add(o.lower())
        objs.append(o)
        extra = '/TC /std:c17' if s.c else '$cpp'
        if s.loose:
            extra += ' /W1'
        dep = ''
        if s.pch == 'Use':
            extra += f' /FI"PCH.h" /Yu"PCH.h" /Fp"{pch}"'
            dep = f' | {esc(pch)}'
        elif s.forced:
            extra += ' /FI"PCH.h"'
        extra += ''.join(f' /D{d}' for d in s.defines) + ''.join(f' /I"{i}"' for i in s.includes)
        lines += [f'build {esc(o)}: cc {esc(s.path)}{dep}', f'  extra = {extra}', f'  short = {rel}']
    shell_sources = []
    if mode != 'mfc':
        shell_sources += [os.path.join(shell_dir, 'mfc', f) for f in sorted(os.listdir(os.path.join(shell_dir, 'mfc'))) if f.endswith('.cpp')]
    if mode == 'qt':
        lines += [f'moc = "{os.path.join(QT, "bin", "moc.exe")}"']
        shell_sources += [os.path.join(shell_dir, 'qt', f) for f in sorted(os.listdir(os.path.join(shell_dir, 'qt'))) if f.endswith('.cpp')]
    qt_dirs = ['', 'QtCore', 'QtGui', 'QtWidgets']
    if mode == 'qt':  # строке меню нужны и внутренние заголовки Qt
        version = next(d for d in os.listdir(os.path.join(QT, 'include', 'QtCore')) if d[0].isdigit())
        qt_dirs += [f'{m}/{version}{s}' for m in ('QtCore', 'QtGui', 'QtWidgets') for s in ('', '/' + m)]
    qt_inc = ' '.join(f'/I"{os.path.normpath(os.path.join(QT, "include", d))}"' for d in qt_dirs)
    for path in shell_sources:
        rel = os.path.relpath(path, ROOT)
        o = os.path.join(obj, os.path.splitext(rel)[0] + '.obj')
        objs.append(o)
        extra = '$cpp'
        if os.path.basename(os.path.dirname(path)) == 'qt':
            extra += f' /DQT_NO_DEBUG /DQT_STATICPLUGIN /DOPENFMT_QT_LAYER {qt_inc}'
        lines += [f'build {esc(o)}: cc {esc(path)}', f'  extra = {extra}', f'  short = {rel}']
    res = os.path.join(obj, 'mptrack.res')
    rc = os.path.join(ROOT, 'mptrack', 'mptrack.rc')
    rc_flags = '/DVER_ARCHNAME=\\"amd64\\"'
    rc_deps = [os.path.join(ROOT, 'mptrack', 'res', 'MPTRACK.RC2'), os.path.join(ROOT, 'mptrack', 'resource.h')]
    # Словари, картинки и прочее, что лежит внутри ресурсов
    rc_deps += [os.path.join(d, f) for d, _, names in os.walk(os.path.join(ROOT, 'mptrack', 'res')) for f in sorted(names) if f.lower() != 'mptrack.rc2']
    lines += [f'build {esc(res)}: rc {esc(rc)} | {" ".join(esc(d) for d in rc_deps)}', f'  extra = {rc_flags}']
    lib_dir = os.path.join(LIBS, 'build', 'lib', 'vs2022win10', 'x86_64', 'Release')
    libs = [os.path.join(lib_dir, f'openmpt-{n}.lib') for n in 'ancient flac lhasa minizip ogg opus opusenc opusfile portaudio rtaudio rtmidi vorbis zlib'.split()]
    libs += [os.path.join(LIBS, 'bin', 'release', 'vs2022-win10-static', 'amd64', f'openmpt-{n}.lib') for n in ('lame', 'mpg123')]
    win = [w + '.lib' for w in WIN_LIBS]
    args = ['/nologo', f'/OUT:"{os.path.join(out, "OpenFMT.exe")}"', '/INCREMENTAL:NO', '/MANIFEST', '/MANIFEST:EMBED', '''"/MANIFESTUAC:level='asInvoker' uiAccess='false'"''']
    args += [f'/MANIFESTINPUT:"{os.path.join(ROOT, *m.split("/"))}"' for m in ('build/vs/win10.manifest', 'build/vs/win11-locale-legacy.manifest', 'mptrack/res/OpenMPT.manifest')]
    args += [f'/DEBUG:FULL /PDB:"{os.path.join(out, "OpenFMT.pdb")}"', '/SUBSYSTEM:WINDOWS,10.0', '/LARGEADDRESSAWARE', '/OPT:REF', '/OPT:ICF', '/LTCG', '/ENTRY:wWinMainCRTStartup',
             '/DYNAMICBASE', '/NXCOMPAT', '/MACHINE:X64', f'/IMPLIB:"{os.path.join(obj, "OpenFMT.lib")}"', '/DELAYLOAD:mf.dll', '/DELAYLOAD:mfplat.dll', '/DELAYLOAD:mfreadwrite.dll', '/DELAYLOAD:propsys.dll', 'delayimp.lib', f'"{res}"']
    args += [f'"{l}"' for l in libs]
    if mode == 'qt':
        args += [f'/LIBPATH:"{os.path.join(QT, "lib")}"', f'/LIBPATH:"{os.path.join(QT, "plugins", "platforms")}"', f'/LIBPATH:"{os.path.join(QT, "plugins", "styles")}"'] + QT_LIBS
        win += [w + '.lib' for w in QT_WIN_LIBS]
    args += win
    exe = os.path.join(out, 'OpenFMT.exe')
    lines += [f'build {esc(exe)}: link {" ".join(esc(o) for o in objs)} | {esc(res)}', f'  args = {" ".join(args)}', f'default {esc(exe)}', '']
    path = os.path.join(obj, 'build.ninja')
    data = '\n'.join(lines).encode('utf-8').replace(b'@PREFIX@', deps_prefix(env))
    if not os.path.exists(path) or open(path, 'rb').read() != data:
        with open(path, 'wb') as f:
            f.write(data)
    return path


def without_headers(ninja, path):
    """Объектные файлы, у которых ninja не знает заголовков: такие не пересобираются, когда заголовок меняется,
    и части программы расходятся в устройстве классов. Бывает, когда cl ответил не на том языке, что при пробе."""
    text = subprocess.run([ninja, '-f', path, '-t', 'deps'], cwd=ROOT, capture_output=True).stdout.decode('utf-8', 'replace')
    source = dict(re.findall(r'^build (\S+): cc (\S+)', open(path, encoding='utf-8', errors='replace').read(), re.M))
    key = lambda name: name.replace('$:', ':').replace('\\', '/').lower()
    source = {key(o): s.replace('$:', ':') for o, s in source.items()}
    bad = []
    for name in re.findall(r'^(.+?): #deps 0,', text, re.M):
        src = source.get(key(name))
        if src and os.path.exists(name) and re.search(rb'^[ \t]*#[ \t]*include[ \t]*"', open(os.path.join(ROOT, src), 'rb').read(), re.M):
            bad.append(name)
    return bad


def main():
    args = sys.argv[1:]
    mode = args.pop(0) if args and args[0] in ('mfc', 'win32', 'qt') else 'win32'
    env = vc_env()
    env['VSLANG'] = '1033'
    path = generate(mode, env)
    ninja = os.path.join(VS, 'Common7', 'IDE', 'CommonExtensions', 'Microsoft', 'CMake', 'Ninja', 'ninja.exe')
    for name in without_headers(ninja, path):
        os.remove(name)
    run = subprocess.Popen([ninja, '-f', path, '-j', os.environ.get('OPENFMT_JOBS', '12')] + args, env=env, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    for line in run.stdout:
        print(line.decode('cp866', 'replace').rstrip('\r\n'), flush=True)
    code = run.wait()
    bad = without_headers(ninja, path)
    if bad:
        print(f'build.py: error C0: fatal: headers unknown for {len(bad)} objects, e.g. {bad[0]}')
        code = code or 1
    sys.exit(code)


if __name__ == '__main__':
    main()
