#!/bin/sh
# Собирает трекер для Linux вместе со своими библиотеками: архив, который работает из любой папки, и пакет .deb.
# Запускать из корня проекта в среде из Containerfile:
#
#     podman build -t openfmt-build build/openfmt/linux        (рядом нужны исходники Qt)
#     sh build/openfmt/linux/soundfont.sh                     (скачивает набор General MIDI)
#     podman run --rm -v "$PWD:/src" -v "$HOME/out:/out" openfmt-build sh build/openfmt/linux/package.sh /out
set -e
out=$(realpath "${1:-.}")
version=$(sed -n 's/^#define OPENFMT_VERSION_A "\(.*\)"/\1/p' mptrack/OpenFMTVersion.h | tr -d '\r')
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
name=OpenFMT-$version-linux-x64  # по этому имени выпуск находит UpdateCheck.cpp
app=$work/$name
python3 shell/linux/build.py
install -D bin/shell/linux/openfmt "$app/openfmt"
qt=$(pkg-config --variable=prefix Qt6Core)
mkdir -p "$app/lib/plugins" "$work/licenses"
for kind in platforms platformthemes platforminputcontexts wayland-shell-integration wayland-decoration-client; do
	[ -d "$qt/plugins/$kind" ] && cp -r "$qt/plugins/$kind" "$app/lib/plugins/"
done
rm -f "$app"/lib/plugins/platforms/libq*fb.so "$app"/lib/plugins/platforms/libqvnc.so "$app"/lib/plugins/platforms/libqminimal*.so "$app"/lib/plugins/platforms/libqvkkhr*.so

# Своё берём только то, чего может не быть на другом компьютере или что там другой версии.
# Остальное (libc, X11, шрифты, звук, GTK) должно быть из самой системы.
own='^(libQt6|libxcb-(cursor|icccm|image|keysyms|render-util|util|xinerama|xkb|xinput)\.|libxkbcommon|libFLAC|libogg|libopus|libvorbis|libmpg123)'
queue=$(find "$app" -type f \( -name '*.so' -o -name openfmt \))
while [ -n "$queue" ]; do
	next=
	for file in $queue; do
		for library in $(ldd "$file" | awk '/=> \//{print $3}'); do
			soname=$(basename "$library")
			if echo "$soname" | grep -Eq "$own" && [ ! -e "$app/lib/$soname" ]; then
				cp -L "$library" "$app/lib/$soname"
				next="$next $app/lib/$soname"
				package=$(dpkg -S "$(realpath "$library")" 2>/dev/null | sed -n '1s/:.*//p')
				[ -z "$package" ] || cp -L "/usr/share/doc/$package/copyright" "$work/licenses/$package.txt"
			fi
		done
	done
	queue=$next
done
patchelf --set-rpath '$ORIGIN/lib' "$app/openfmt"
find "$app/lib" -maxdepth 1 -type f -exec patchelf --set-rpath '$ORIGIN' {} +
find "$app/lib/plugins" -name '*.so' -exec patchelf --set-rpath '$ORIGIN/../..' {} +
find "$app" -type f \( -name '*.so*' -o -name openfmt \) -exec strip --strip-unneeded {} +
printf '[Paths]\nPrefix = .\nPlugins = lib/plugins\n' > "$app/qt.conf"
cp -r packageTemplate/extraKeymaps "$app/"
# Набор инструментов General MIDI: в Windows он входит в систему, здесь его кладём сами
bank=bin/shell/soundfont
sh build/openfmt/linux/soundfont.sh --check
mkdir "$app/soundfont"
cp "$bank/GeneralUser-GS.sf2" "$app/soundfont/"
cp "$bank/LICENSE.txt" "$work/licenses/License.GeneralUser-GS.txt"
# Плагины для Windows работают через Wine; их хосты собирает Windows (build/openfmt/linux/windows-hosts.sh)
if [ -d bin/shell/windows ]; then
	mkdir "$app/windows"
	cp bin/shell/windows/OpenFMT.exe bin/shell/windows/PluginBridge-amd64.exe bin/shell/windows/PluginBridge-x86.exe bin/shell/windows/openmpt-lame.dll bin/shell/windows/openmpt-mpg123.dll "$app/windows/"
else
	echo 'Нет bin/shell/windows: пакет получится без плагинов для Windows' >&2
fi
python3 build/openfmt/make_release.py --documents "$app/doc"
cp "$work"/licenses/* "$app/doc/Licenses/"
mkdir -p "$app/share"
cp shell/linux/openfmt.desktop qt/openfmt-mime.xml qt/openfmt.png "$app/share/"
install -m 755 build/openfmt/linux/install.sh "$app/install.sh"
find "$app" -type d -exec chmod 755 {} +
find "$app" -type f ! -name openfmt ! -name install.sh -exec chmod 644 {} +
tar -C "$work" --owner=0 --group=0 --sort=name -I 'xz -9 -T0' -cf "$out/$name.tar.xz" "$name"
(cd "$out" && sha256sum "$name.tar.xz" > "$name.tar.xz.sha256")

root=$work/root
mkdir -p "$root/usr/lib" "$root/usr/bin" "$root/usr/share/doc" "$root/DEBIAN" "$work/debian"
cp -r "$app" "$root/usr/lib/openfmt"
rm "$root/usr/lib/openfmt/install.sh"
mv "$root/usr/lib/openfmt/doc" "$root/usr/share/doc/openfmt"
install -D -m 644 "$app/share/openfmt.desktop" "$root/usr/share/applications/openfmt.desktop"
install -D -m 644 "$app/share/openfmt-mime.xml" "$root/usr/share/mime/packages/openfmt.xml"
install -D -m 644 "$app/share/openfmt.png" "$root/usr/share/icons/hicolor/256x256/apps/openfmt.png"
rm -r "$root/usr/lib/openfmt/share"
ln -s ../lib/openfmt/openfmt "$root/usr/bin/openfmt"
printf 'Source: openfmt\n\nPackage: openfmt\nArchitecture: any\n' > "$work/debian/control"
# Без GTK окна выбора файлов рисует Qt, без Wayland работает X11, поэтому их плагины здесь не учитываются
depends=$(cd "$work" && dpkg-shlibdeps -O -lroot/usr/lib/openfmt/lib --ignore-missing-info root/usr/lib/openfmt/openfmt root/usr/lib/openfmt/lib/*.so* root/usr/lib/openfmt/lib/plugins/platforms/libqxcb.so 2>/dev/null | sed -n 's/^shlibs:Depends=//p')
[ -n "$depends" ]
cat > "$root/DEBIAN/control" <<EOF
Package: openfmt
Version: $version
Architecture: $(dpkg --print-architecture)
Maintainer: hb0loid <294565471+hb0loid@users.noreply.github.com>
Installed-Size: $(du -sk "$root/usr" | cut -f1)
Depends: $depends
Suggests: wine
Recommends: libcurl4t64 | libcurl4, libgtk-3-0t64 | libgtk-3-0
Section: sound
Priority: optional
Homepage: https://github.com/hb0loid/OpenFMT
Description: Chip music tracker
 Tracker with FM and PSG chips, samples, a timeline and plugins.
 Opens OpenFMT, Furnace, DefleMask, FamiTracker, VGM, SPC, USF songs
 and tracker modules.
EOF
dpkg-deb --root-owner-group --build "$root" "$out/openfmt_${version}_$(dpkg --print-architecture).deb"
ls -la "$out"
