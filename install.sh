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
    papirus-icon-theme adwaita-icon-theme noto-basic noto-sans-sc noto-emoji dejavu thunar dbus \
    doas xrandr xset setxkbmap xinput

[ -x de/yadwde ] && [ -x apps/yadw-about ] && [ -x apps/yadw-term ] && [ -x apps/yadw-settings ] && [ -x apps/yadw-installer ] && [ -x login/yadw-login ] || make
make install DESTDIR="$R"
[ -z "${R#/}" ] && fc-cache -f >/dev/null 2>&1

H=$(pw ${R:+-R "$R"} usershow "$U" | cut -d: -f9)
UID_=$(pw ${R:+-R "$R"} usershow "$U" | cut -d: -f3)
GID_=$(pw ${R:+-R "$R"} usershow "$U" | cut -d: -f4)
H="$R$H"
install -d -o "$UID_" -g "$GID_" "$H/.config" "$H/.config/gtk-3.0" "$H/.config/yadwde"
install -m 644 -o "$UID_" -g "$GID_" share/gtk-settings.ini "$H/.config/gtk-3.0/settings.ini"
install -m 644 -o "$UID_" -g "$GID_" share/xinitrc "$H/.xinitrc"
# System Settings may change a few system things (screen size, time zone, ...) through yadw-admin, for admins
D="$R/usr/local/etc/doas.conf"
grep -q yadw-admin "$D" 2>/dev/null || echo "permit nopass :wheel as root cmd /usr/local/libexec/yadw-admin" >> "$D"

# the login screen replaces logging in on the text console and startx
sysrc ${R:+-R "$R"} dbus_enable=YES yadw_login_enable=YES >/dev/null
sed -i '' 's|^ttyv0\([[:space:]]*\)"/usr/libexec/getty yadwos.Pc"|ttyv0\1"/usr/libexec/getty Pc"|' "$R/etc/ttys"
[ -f "$H/.profile" ] && sed -i '' -e '/^# start the desktop on the first console$/d' -e '/exec startx$/d' "$H/.profile"
# an account without a password can't use the login screen: log it in automatically instead
HASH=$(pw ${R:+-R "$R"} usershow "$U" | cut -d: -f2)
if [ "$HASH" = "*" ] || [ "$HASH" = "*LOCKED*" ]; then
    sysrc ${R:+-R "$R"} yadw_login_autologin="$U" >/dev/null
    echo "$U has no password: logging in automatically. Set one (passwd $U) and turn that off in Settings > Users & Login."
fi

echo "yadw-userland installed for $U. Log out (Y menu > Log Out) or restart to start the new desktop."
