#!/bin/sh
# Скачивает набор General MIDI для пакета Linux в bin/shell/soundfont и сверяет суммы; --check только сверяет.
# Запускать из корня проекта до package.sh, вне контейнера: в нём нет сертификатов.
set -e
bank=bin/shell/soundfont
source=https://raw.githubusercontent.com/mrbumpy409/GeneralUser-GS/684543d5e5efaef08d02be50dcda8d552478fa60
if [ "$1" != --check ]; then
	mkdir -p "$bank"
	[ -e "$bank/GeneralUser-GS.sf2" ] || curl -fL -o "$bank/GeneralUser-GS.sf2" "$source/GeneralUser-GS.sf2"
	[ -e "$bank/LICENSE.txt" ] || curl -fL -o "$bank/LICENSE.txt" "$source/documentation/LICENSE.txt"
fi
sha256sum -c - <<EOF
9575028c7a1f589f5770fccc8cff2734566af40cd26ed836944e9a5152688cfe  $bank/GeneralUser-GS.sf2
7b32efefdf95ce38a043799f0659853ddc00fbaa14d8c50f0aca16b9b8b405be  $bank/LICENSE.txt
EOF
