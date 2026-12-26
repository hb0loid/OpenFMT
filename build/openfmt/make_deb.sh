#!/bin/sh
# Собирает пакет .deb трекера для Linux. Запускать в Linux из корня проекта:
#
#     sh build/openfmt/make_deb.sh [папка для пакета]
#
# Нужны те же пакеты, что для сборки (shell/linux/build.py), и dpkg-dev, python3.
# Пакет ставится на систему не старее той, где собран.
set -e
out=$(realpath "${1:-.}")
version=$(sed -n 's/^#define OPENFMT_VERSION_A "\(.*\)"/\1/p' mptrack/OpenFMTVersion.h | tr -d '\r')
arch=$(dpkg --print-architecture)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
root=$work/root
python3 shell/linux/build.py
install -D bin/shell/linux/openfmt "$root/usr/lib/openfmt/openfmt"
strip --strip-unneeded "$root/usr/lib/openfmt/openfmt"
cp -r packageTemplate/extraKeymaps "$root/usr/lib/openfmt/"
mkdir -p "$root/usr/bin"
ln -s ../lib/openfmt/openfmt "$root/usr/bin/openfmt"
install -D shell/linux/openfmt.desktop "$root/usr/share/applications/openfmt.desktop"
install -D qt/openfmt-mime.xml "$root/usr/share/mime/packages/openfmt.xml"
install -D qt/openfmt.png "$root/usr/share/icons/hicolor/256x256/apps/openfmt.png"
python3 build/openfmt/make_release.py --documents "$root/usr/share/doc/openfmt"
find "$root" -type d -exec chmod 755 {} +
find "$root" -type f -exec chmod 644 {} +
chmod 755 "$root/usr/lib/openfmt/openfmt"
mkdir -p "$work/debian" "$root/DEBIAN"
printf 'Source: openfmt\n\nPackage: openfmt\nArchitecture: any\n' > "$work/debian/control"
depends=$(cd "$work" && dpkg-shlibdeps -O root/usr/lib/openfmt/openfmt 2>/dev/null | sed -n 's/^shlibs:Depends=//p')
cat > "$root/DEBIAN/control" <<EOF
Package: openfmt
Version: $version
Architecture: $arch
Maintainer: hb0loid <294565471+hb0loid@users.noreply.github.com>
Installed-Size: $(du -sk "$root/usr" | cut -f1)
Depends: $depends
Section: sound
Priority: optional
Homepage: https://github.com/hb0loid/OpenFMT
Description: Chip music tracker
 Tracker with FM and PSG chips, samples, a timeline and plugins.
 Opens OpenFMT, Furnace, DefleMask, FamiTracker, VGM, SPC, USF songs
 and tracker modules.
EOF
dpkg-deb --root-owner-group --build "$root" "$out/openfmt_${version}_$arch.deb"
