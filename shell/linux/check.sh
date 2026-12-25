#!/bin/bash
# check.sh <files...>: compile without linking or writing anything, report the errors of each file (/tmp/chk)
# Needs qt6-base-dev, qt6-base-private-dev and libwine-dev: only the declarations of Wine are used, none of its code.
WINE=${WINE_HEADERS:-/usr/include/wine/wine/windows}
QI=$(pkg-config --variable=includedir Qt6Widgets); QV=$(pkg-config --modversion Qt6Widgets)
QTPRIV=$(for m in Core Gui Widgets; do echo "-I$QI/Qt$m/$QV -I$QI/Qt$m/$QV/Qt$m"; done)
DEFS="-DNDEBUG -DOPENFMT_QT -DUNICODE -D_UNICODE -DMODPLUG_TRACKER -DMPT_WITH_MFC -DMPT_WITH_ANCIENT -DMPT_WITH_FLAC -DMPT_WITH_LAME -DMPT_WITH_LHASA
 -DMPT_WITH_MPG123 -DJSON_USE_IMPLICIT_CONVERSIONS=0 -DMPT_WITH_NLOHMANNJSON -DMPT_WITH_OGG -DMPT_WITH_OPUS -DMPT_WITH_OPUSENC -DMPT_WITH_OPUSFILE -DMPT_WITH_PORTAUDIO
 -DMPT_WITH_R8BRAIN -DMPT_WITH_RTAUDIO -DMPT_WITH_RTMIDI -DMPT_WITH_SIGNALSMITH_STRETCH -DMPT_WITH_VORBIS -DMPT_WITH_VORBISENC -DMPT_WITH_VORBISFILE -DMPT_WITH_VST -DMPT_WITH_ZLIB
 -DMPT_WITH_LAZYUSF2 -DMPT_BUILD_ENABLE_PCH -D_AFX_NO_MFC_CONTROLS_IN_DIALOGS -D_CSTRING_DISABLE_NARROW_WIDE_CONVERSION -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000008"
INC="shell/linux shell/mfc shell . include/ancient/api include/flac/include include/lame/include include/lhasa/lib/public include/mpg123/src/include include/nlohmann-json/include include/ogg/include
 include/opus/include include/opusenc/include include/opusfile/include include/portaudio/include include/rtaudio include/SignalsmithStretch include include/vorbis/include mptrack/plugins include/zlib src common soundlib build/pch"
BASE="-std=c++20 -w -fpermissive -fmax-errors=${MAXERR:-400} $DEFS $(for i in $INC; do echo -I$i; done) $(pkg-config --cflags Qt6Widgets) $QTPRIV -idirafter $WINE"
mkdir -p /tmp/chk/pch; rm -f /tmp/chk/*.txt
if [ -n "$PCH" ]; then
	printf '#include "shell/linux/platform.h"\n#include "build/pch/PCH.h"\n' > /tmp/chk/pch/all.h
	g++ $BASE -I. -x c++-header /tmp/chk/pch/all.h -o /tmp/chk/pch/all.h.gch > /tmp/chk/PCH.txt 2>&1 || { grep -m 60 'error:' /tmp/chk/PCH.txt; exit 1; }
	BASE="$BASE -include /tmp/chk/pch/all.h"
else
	BASE="$BASE -include shell/linux/platform.h"
fi
FLAGS="-fsyntax-only $BASE"
one() { n=$(echo "$1" | tr / _); g++ $FLAGS "$1" > /tmp/chk/$n.txt 2>&1; echo "$(grep -c 'error:' /tmp/chk/$n.txt) $1"; }
export -f one; export FLAGS
printf '%s\n' "$@" | xargs -P 6 -I{} bash -c 'one {}' | sort -n
echo '--- частые'; cat /tmp/chk/*.txt | grep 'error:' | sed 's/^[^ ]* //' | sort | uniq -c | sort -rn | head -${TOP:-60}
