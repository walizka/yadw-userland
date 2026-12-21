#!/bin/sh
# Install yadw-userland on yadwOS PC (or any FreeBSD with X): the packages it needs, the desktop and
# its apps, and the desktop session for a user.
#
# usage (as root):  ./install.sh [USER] [ROOT]
#   USER: who gets the yadwOS session (default jadwiga)
#   ROOT: install into a system mounted there instead of this one (default /)
set -e
cd "$(dirname "$0")"
U=${1:-jadwiga}
R=${2:-/}
R=${R%/}

env ASSUME_ALWAYS_YES=yes pkg ${R:+-r "$R"} install -q \
    xorg-minimal xinit xauth st libXft cairo pango librsvg2-rust \
    papirus-icon-theme adwaita-icon-theme noto-basic noto-sans-sc noto-emoji dejavu thunar dbus

[ -x de/yadwde ] && [ -x apps/yadw-about ] && [ -x apps/yadw-term ] && [ -x apps/yadw-settings ] || make
make install DESTDIR="$R"
[ -z "${R#/}" ] && fc-cache -f >/dev/null 2>&1

H=$(pw ${R:+-R "$R"} usershow "$U" | cut -d: -f9)
UID_=$(pw ${R:+-R "$R"} usershow "$U" | cut -d: -f3)
GID_=$(pw ${R:+-R "$R"} usershow "$U" | cut -d: -f4)
H="$R$H"
install -d -o "$UID_" -g "$GID_" "$H/.config" "$H/.config/gtk-3.0" "$H/.config/yadwde"
install -m 644 -o "$UID_" -g "$GID_" share/gtk-settings.ini "$H/.config/gtk-3.0/settings.ini"
install -m 644 -o "$UID_" -g "$GID_" share/xinitrc "$H/.xinitrc"
echo "yadw-userland installed for $U. Log out (Y menu > Log Out) or restart to start the new desktop."
