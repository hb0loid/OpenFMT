#!/usr/bin/env python3
"""mptrack.rc -> mptrack.res with llvm-rc. File names are looked up in Windows style, without regard to case."""
import os, re, shutil, subprocess, sys

rc, out = (os.path.abspath(p) for p in sys.argv[1:3])
folder = os.path.dirname(rc)
temp = out + '.dir'
shutil.rmtree(temp, ignore_errors=True)
os.makedirs(temp)


def find(name):
    """путь к файлу ресурсов, как его понимает Windows"""
    at = folder
    for part in re.split(r'[\\/]+', name):
        if part in ('.', '..'):
            at = os.path.join(at, part)
            continue
        match = [f for f in os.listdir(at) if f.lower() == part.lower()]
        if not match:
            return None
        at = os.path.join(at, match[0])
    return at


def convert(path, name):
    data = open(path, 'rb').read()
    try:
        text = data.decode('utf-8-sig')
    except UnicodeDecodeError:
        text = data.decode('cp1252')

    def include(m):
        found = find(m.group(1))
        if not found:
            return ''  # afxres.rc: в нём только то, что уже есть у shell/mfc
        if found.lower().endswith(('.h',)):
            return f'#include "{found}"'
        return f'#include "{convert(found, os.path.basename(found))}"'

    def file(m):
        found = find(m.group(3).replace('\\\\', '\\'))
        return f'{m.group(1)}{m.group(2)}"{found}"' if found else m.group(0)

    text = re.sub(r'^#include\s+"([^"]+)"[^\n]*', include, text, flags=re.M)
    text = re.sub(r'^(\s*[\w.]+\s+(?:"[^"]*"|\w+)\s+)((?:(?:MOVEABLE|DISCARDABLE|PURE|LOADONCALL|PRELOAD|FIXED)\s+)*)"([^"\n]+)"\s*$', file, text, flags=re.M)
    text = re.sub(r'^#if \(MAKEHEX.*$', '#if 0', text, flags=re.M)  # так склеивает только препроцессор Microsoft
    target = os.path.join(temp, name)
    with open(target, 'w', encoding='utf-8') as f:
        f.write(text)
    return target


main = convert(rc, 'main.rc')
here = os.path.dirname(os.path.abspath(__file__))
pre = os.path.join(temp, 'pre.rc')
wine = os.environ.get('WINE_HEADERS', '/usr/include/wine/wine/windows')
text = subprocess.run(['gcc', '-E', '-P', '-x', 'c', '-DRC_INVOKED', '-DVER_ARCHNAME="amd64"', '-I' + here, '-I' + folder, '-I' + os.path.dirname(folder), '-idirafter', wine, '-include', 'afxres.h', main], stdout=subprocess.PIPE, check=True, encoding='utf-8').stdout
text = re.sub(r'typedef\s[^;{]*(?:\{[^}]*\}[^;]*)?;', '', text)  # объявления для программы, а не для ресурсов
with open(pre, 'w', encoding='utf-8') as f:
    f.write(text)
subprocess.run(['llvm-rc', '/no-preprocess', '/C', '65001', '/FO', out, pre], check=True)
