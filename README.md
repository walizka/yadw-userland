# yadw-userland

Everything you see in [yadwOS PC](https://github.com/walizka/yadwos-pc) on top of the
[JNU kernel](https://github.com/walizka/jnu-bsd): the desktop, its apps, icons and look.
The shell lives in its own repo, [yadwsh](https://github.com/walizka/yadwsh).

## yadwde, the desktop

One C program that is the whole desktop: window manager, **compositor**, top bar, dock, launcher,
window switcher, menus and wallpaper. It draws everything itself with cairo and animates
everything itself, with no picom or other compositor needed:

- **windows**: rounded corners, soft shadows, title bar with close / minimize / zoom buttons
  (symbols show on hover). They zoom and fade in when they open and out when they close.
  Drag the title to move, drag any edge to resize, double-click the title to zoom.
- **minimize** flies the window into its dock icon, and back out when you click it
- **zoom and snapping**: zoom fills the screen smoothly. Drag a window to the left or right edge
  for half the screen, or to the top for full; a preview shows where it will go.
- **dock**: real app icons (Papirus theme, .desktop files, or the app's own icon).
  Icons magnify under the pointer, show a label, and bounce while an app starts.
  A dot marks running apps; open apps without a dock icon get one after the divider.
- **top bar**: the **Y** menu, the active app's name (it slides when you switch), battery and clock
- **Y menu**: About This yadwOS, Terminal, Files, Search Apps, Change Wallpaper, Restart, Shut Down, Log Out.
  Restart, Shut Down and Log Out ask first.
- **launcher** (Alt+Space): searches apps, yadwOS apps (cmatrix, snake...) and commands.
  If nothing matches, Enter installs it with `pkg`.
- **Alt+Tab**: a switcher with each window's icon
- **wallpapers**: four, made by the code. Right-click the desktop to change; they cross-fade.
- the desktop fades in when you log in

## Keys

Super or Alt (QEMU often keeps Super for the host):

| keys | what |
|---|---|
| Alt/Super + Space | launcher |
| Alt/Super + Enter | terminal |
| Alt + Tab (Shift goes back) | switch windows |
| Alt + F4, Super + Q | close the window |
| Super + F, Super + Up | zoom |
| Super + M | minimize |
| Super + Down | unzoom, or minimize |
| Super + Left / Right | snap to the left / right half |
| Super + E | Files |
| Alt + drag, Alt + right-drag | move / resize a window from anywhere in it |

## Apps

- **yadw-about**: About This yadwOS (version, kernel, processor, memory, display); More Info runs fastfetch
- the dock also has Files (Thunar), Terminal (st running yadwsh), Firefox (when installed),
  Matrix, Snake and Monitor

## Dock

Edit `~/.config/yadwde/dock` (see `share/dock.example`), one app per line:
`Name | command | window class | icon`.

## Install

On yadwOS PC or FreeBSD 15 with X, as root:

```sh
./install.sh jadwiga
```

This installs the packages it needs (cairo, pango, librsvg, Papirus icons, Noto fonts, Thunar, st),
builds and installs `yadwde` and `yadw-about`, and sets up the user's `~/.xinitrc` and GTK dark theme.

To build only: `make` (needs libX11, Xcomposite, Xdamage, Xfixes, Xrender, Xcursor, cairo, pango, librsvg).

## Test

`test/xtest.sh <built tree> <out dir>` runs the desktop on a virtual screen (Xvfb), drives it with xdotool
(opening windows, the dock, menus, launcher, minimize, Alt+Tab, zoom, snapping, dialogs, closing)
and saves screenshots, some in the middle of animations.
