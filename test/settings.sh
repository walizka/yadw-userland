#!/bin/sh
# Drive System Settings on a virtual screen: every section, changing options, and check that the
# terminal and the desktop pick the changes up at once.   usage: test/settings.sh <out dir>  (after make install)
OUT=$1
mkdir -p "$OUT"; rm -f "$OUT"/*.xwd
pkill -x Xvfb 2>/dev/null; sleep 1
Xvfb :9 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
export DISPLAY=:9 HOME=/tmp/yadwset SHELL=/bin/sh
rm -rf $HOME; mkdir -p $HOME
yadwde > "$OUT/yadwde.log" 2>&1 & DE=$!
sleep 1.5
shot() { xwd -root -silent > "$OUT/$1.xwd"; }
yadw-term -e sh -c 'printf "\033[32mgreen\033[0m \033[34mblue\033[0m https://example.org\n"; ls /; exec sh' & sleep 1.5
WID=$(xdotool search --class Yadw-term | head -1); xdotool windowmove $WID 40 60; sleep 0.4
shot 01-terminal
yadw-settings & sleep 1.5
SW=$(xdotool search --class Settings | head -1); xdotool windowmove $SW 440 120; sleep 0.6
eval $(xdotool getwindowgeometry --shell $SW)
c() { xdotool mousemove $((X + $1)) $((Y + $2)) click 1; sleep ${3:-0.5}; }
shot 02-appearance
c 604 109; c 632 195; shot 03-purple-fast          # accent purple, animations fast
c 100 121 0.6; shot 04-wallpaper
c 507 127 1.2; shot 05-wallpaper-sunrise           # second thumbnail
c 100 161 0.6; c 708 243; shot 06-dock-large
c 100 201 0.6; shot 07-terminal
c 616 122; c 736 217; c 736 217 1; shot 08-terminal-ember-14
c 100 241 0.6; shot 09-network
c 100 281 0.6; shot 10-about
xdotool key Escape; sleep 0.5
xdotool mousemove 20 14 click 1; sleep 0.4; shot 11-ymenu-purple
xdotool key Escape
cat $HOME/.config/yadwde/settings $HOME/.config/yadw/terminal
kill -0 $DE && echo "yadwde alive"; xdotool search --class Yadw-term >/dev/null && echo "terminal alive"
kill $DE; pkill -x yadw-term; pkill -x Xvfb
