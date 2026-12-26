#!/bin/sh
# Adds OpenFMT from this folder to the menu of the current user, without administrator rights.
#
#     ./install.sh             copy the program to ~/.local and add it to the menu
#     ./install.sh --remove    remove it; settings and songs stay
set -e
here=$(dirname "$(realpath "$0")")
data=${XDG_DATA_HOME:-$HOME/.local/share}
program=$HOME/.local/lib/openfmt
remove()
{
	[ ! -e "$program/openfmt" ] || rm -r "$program"
	[ ! -L "$HOME/.local/bin/openfmt" ] || rm "$HOME/.local/bin/openfmt"
	rm -f "$data/applications/openfmt.desktop" "$data/mime/packages/openfmt.xml" "$data/icons/hicolor/256x256/apps/openfmt.png"
}
update()
{
	! command -v update-mime-database > /dev/null || update-mime-database "$data/mime" 2> /dev/null || true
	! command -v update-desktop-database > /dev/null || update-desktop-database "$data/applications" 2> /dev/null || true
}
if [ "$1" = --remove ]; then
	remove
	update
	echo 'OpenFMT has been removed.'
	exit
fi
if [ "$here" = "$program" ]; then
	echo 'OpenFMT is already installed. Run install.sh from the folder of the new version.'
	exit 1
fi
remove
mkdir -p "$HOME/.local/lib" "$HOME/.local/bin" "$data/applications" "$data/mime/packages" "$data/icons/hicolor/256x256/apps"
cp -r "$here" "$program"
[ -e "$HOME/.local/bin/openfmt" ] || ln -s "$program/openfmt" "$HOME/.local/bin/openfmt"
sed "s|^Exec=openfmt|Exec=\"$program/openfmt\"|" "$here/share/openfmt.desktop" > "$data/applications/openfmt.desktop"
cp "$here/share/openfmt-mime.xml" "$data/mime/packages/openfmt.xml"
cp "$here/share/openfmt.png" "$data/icons/hicolor/256x256/apps/openfmt.png"
update
echo 'OpenFMT has been installed. To remove it, run ~/.local/lib/openfmt/install.sh --remove'
