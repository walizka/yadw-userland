#!/bin/sh
# Render every wallpaper: start yadwde with each one on a virtual screen and save a screenshot.
# usage: test/walls.sh <dir with built de/yadwde> <output dir>
SRC=$1; OUT=$2
mkdir -p "$OUT"
pkill -x Xvfb 2>/dev/null; sleep 1
Xvfb :7 -screen 0 1280x800x24 >/dev/null 2>&1 &
sleep 2
export DISPLAY=:7 HOME=/tmp/yadwwalls
for n in 0 1 2 3 4; do
    rm -rf $HOME; mkdir -p $HOME/.config/yadwde; echo "wallpaper=$n" > $HOME/.config/yadwde/settings
    "$SRC/de/yadwde" >/dev/null 2>&1 & DE=$!
    sleep 2.5; xwd -root -silent > "$OUT/wall-$n.xwd"
    kill $DE; sleep 0.5
done
pkill -x Xvfb
