#!/bin/sh
# Drive yadwde on a virtual 1280x800 screen (Xvfb) and take screenshots, some in the middle of animations.
# usage: test/xtest.sh <dir with built de/ and apps/> <output dir>   (after make install)
SRC=$1; OUT=$2
mkdir -p "$OUT"; rm -f "$OUT"/*.xwd
pkill -x Xvfb 2>/dev/null; sleep 1
Xvfb :5 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
export DISPLAY=:5 HOME=/tmp/yadwtest SHELL=/bin/sh YADWDE_SHARE=/usr/local/share/yadwde PATH=$SRC/apps:$PATH
rm -rf $HOME; mkdir -p $HOME
"$SRC/de/yadwde" > "$OUT/yadwde.log" 2>&1 &
DE=$!
shot() { xwd -root -silent > "$OUT/$1.xwd"; }
key() { xdotool key --clearmodifiers "$@"; }
sleep 0.3; shot 00-login-fade
sleep 1.5; shot 01-desktop
yadw-term -e sh -c 'fastfetch; seq 1 200; exec sh' & sleep 0.09; shot 02-opening
sleep 1.2; shot 03-terminal
yadw-about & sleep 1.2; shot 04-about
xdotool mousemove 640 770; sleep 0.6; shot 05-dock-magnify
xdotool mousemove 20 14 click 1; sleep 0.4; shot 06-ymenu
xdotool mousemove 60 100; sleep 0.3; shot 07-ymenu-hover
key Escape; sleep 0.3
key alt+space; sleep 0.3; xdotool type --delay 60 ter; sleep 0.4; shot 08-launcher
key Escape; sleep 0.4
key super+m; sleep 0.05; shot 09a-minimizing; sleep 0.08; shot 09b-minimizing; sleep 0.08; shot 09c-minimizing
sleep 0.6; shot 10-minimized
xdotool keydown alt key Tab; sleep 0.4; shot 11-alttab
xdotool keyup alt; sleep 0.6; shot 12-restored
key super+f; sleep 0.1; shot 13-zooming
sleep 0.6; shot 14-zoomed
key super+f; sleep 0.6
xdotool mousemove 1160 520 click 3; sleep 0.4; shot 15-desktop-menu
key Escape; sleep 0.3
WID=$(xdotool search --class Yadw-term | head -1)
eval $(xdotool getwindowgeometry --shell "$WID")
xdotool mousemove $((X + 200)) $((Y - 15)) mousedown 1; sleep 0.2
xdotool mousemove 640 300; sleep 0.1; xdotool mousemove 3 300; sleep 0.5; shot 16-snap-preview
xdotool mouseup 1; sleep 0.6; shot 17-snapped
xdotool mousemove 20 14 click 1; sleep 0.3
xdotool mousemove 60 236 click 1; sleep 0.5; shot 18-shutdown-dialog
key Escape; sleep 0.4
key alt+F4; sleep 0.08; shot 19-closing
sleep 0.8; shot 20-closed
xdotool search --class About >/dev/null && echo "about window alive"; kill -0 $DE 2>/dev/null && echo "yadwde still running" || echo "YADWDE DIED"
kill $DE; sleep 0.3; pkill -f yadw-about; pkill -x yadw-term; pkill -x Xvfb
