#!/bin/sh
# Собирает пакет .deb родного окна для Linux. Запускать в Linux из корня проекта:
#
#     sh build/openfmt/make_deb.sh [папка для пакета]
#
# Нужны те же пакеты, что для сборки окна (README.md), и dpkg-dev, python3.
# Пакет ставится на систему не старее той, где собран.
set -e
out=$(realpath "${1:-.}")
version=$(sed -n 's/^#define OPENFMT_VERSION_A "\(.*\)"/\1/p' mptrack/OpenFMTVersion.h | tr -d '\r')
arch=$(dpkg --print-architecture)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
root=$work/root
make -j"$(nproc)" CONFIG=gcc QT=1 PREFIX=/usr DESTDIR="$root" install-openfmt
# Общие списки типов каждая система строит сама.
find "$root/usr/share/mime" -mindepth 1 -maxdepth 1 ! -name packages -exec rm -r {} +
rm -f "$root/usr/share/applications/mimeinfo.cache"
strip --strip-unneeded "$root/usr/bin/openfmt"
python3 build/openfmt/make_release.py --documents "$root/usr/share/doc/openfmt"
find "$root" -type d -exec chmod 755 {} +
find "$root" -type f -exec chmod 644 {} +
chmod 755 "$root/usr/bin/openfmt"
mkdir -p "$work/debian" "$root/DEBIAN"
printf 'Source: openfmt\n\nPackage: openfmt\nArchitecture: any\n' > "$work/debian/control"
depends=$(cd "$work" && dpkg-shlibdeps -O root/usr/bin/openfmt 2>/dev/null | sed -n 's/^shlibs:Depends=//p')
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
Description: Chip music and tracker module player
 Plays OpenFMT, Furnace, DefleMask, FamiTracker, VGM, SPC, USF songs
 and tracker modules, with patterns and oscilloscopes.
EOF
dpkg-deb --root-owner-group --build "$root" "$out/openfmt_${version}_$arch.deb"
