#!/bin/sh
# Собирает на Windows (Git Bash) то, что в пакете для Linux запускает плагины Windows, в bin/shell/windows.
# Запускать из корня проекта после сборки оболочки (python shell/build.py win32). Папка с openmpt-lame.dll и openmpt-mpg123.dll — первый аргумент.
set -e
msbuild=${MSBUILD:-/c/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/MSBuild/Current/Bin/MSBuild.exe}
mkdir -p bin/shell/windows
for platform in x64 Win32; do
	MSYS2_ARG_CONV_EXCL='*' "$msbuild" build/vs2022win10/PluginBridge.vcxproj -p:Configuration=Release -p:Platform=$platform -p:SpectreMitigation=false -m -v:m -nologo
done
cp bin/shell/win32/OpenFMT.exe bin/release/vs2022-win10-static/amd64/PluginBridge-amd64.exe bin/release/vs2022-win10-static/x86/PluginBridge-x86.exe "$1/openmpt-lame.dll" "$1/openmpt-mpg123.dll" bin/shell/windows/
