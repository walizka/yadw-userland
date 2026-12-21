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
- **dock**: real app icons from the **yadw icon theme** (below), then Papirus, .desktop files or the app's own icon.
  Icons magnify under the pointer, show a label, and bounce while an app starts.
  A dot marks running apps; open apps without a dock icon get one after the divider.
- **top bar**: the **Y** menu, the active app's name (it slides when you switch), battery and clock
- **Y menu**: About This yadwOS, Terminal, Files, Search Apps, Change Wallpaper, Restart, Shut Down, Log Out.
  Restart, Shut Down and Log Out ask first.
- **launcher** (Alt+Space): searches apps, yadwOS apps (cmatrix, snake...) and commands.
  If nothing matches, Enter installs it with `pkg`.
- **Alt+Tab**: a switcher with each window's icon
- **wallpapers**: five layered hill landscapes drawn by the code (Dusk, Sunrise, Night with stars, Meadow,
  Graphite). Right-click the desktop to change; they cross-fade.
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

- **yadw-settings**: System Settings (Y menu, dock gear, or the desktop's right-click menu).
  Appearance: accent color, animation speed (Normal, Fast, Off). Wallpaper: previews of all five.
  Display: resolution (live with a real graphics driver, at the next start on the UEFI framebuffer).
  Dock: icon size with a live preview, magnification. Sound: volume, mute, output device.
  Keyboard & Mouse: layout, key repeat, pointer speed, natural scrolling. Terminal: color theme, text size,
  cursor shape, blinking, see-through background. Network: addresses and the Wi-Fi driver.
  Date & Time: 24-hour clock, date in the top bar, time zone, automatic time. Users & Login: automatic login,
  password. About. Changes apply at once: the desktop and open terminals reload their settings.
  System changes (resolution, time zone, ...) go through `yadw-admin`, which doas lets the wheel group run.
- **yadw-login**: the login screen: clock, the computer's users, password, Restart and Shut Down.
  It starts the X server itself (service `yadw_login`), checks the password with PAM and starts the
  user's `~/.xinitrc`; after Log Out it comes back. `yadw_login_autologin=USER` in rc.conf skips it once at start.
- **yadw-term**: the yadwOS terminal. Real scrollback (10,000 lines): the mouse wheel scrolls it
  smoothly, with a scroll bar that fades in. Shift+PageUp/PageDown and Shift+Home/End also scroll;
  typing jumps back down. In full-screen apps (top, less, vim) the wheel moves through them.
  Select with the mouse (double-click selects a word, triple-click a line); middle-click pastes.
  Ctrl+Shift+C / Ctrl+Shift+V copy and paste; Ctrl + / - / 0 change the text size.
  Themes (yadw, Midnight, Light, Ember, Matrix), blinking cursor, Ctrl+Shift+N new window,
  Ctrl+click opens a link. Solid by default (see-through is an option). 256 colors and true color,
  UTF-8 with Polish letters, symbols and Chinese (through font fallback).
- **yadw-about**: About This yadwOS (version, kernel, processor, memory, display); More Info runs fastfetch
- the dock also has Files (Thunar), Terminal (yadw-term running yadwsh), Firefox (when installed),
  Matrix, Snake and Monitor

## Icons

`icons/yadw` is the yadwOS icon theme, drawn by `icons/make-icons.py`. It has app icons (terminal, files,
browser, settings, monitor, Matrix, Snake, editor, calculator...), folders, file types, devices and the
Y menu actions, all in one style. It is installed as the GTK icon theme too, so Thunar uses it, and
falls back to Papirus for anything it doesn't have.

## Dock

Edit `~/.config/yadwde/dock` (see `share/dock.example`), one app per line:
`Name | command | window class | icon`.

## Install

On yadwOS PC or FreeBSD 15 with X, as root:

```sh
./install.sh jadwiga
```

This installs the packages it needs (cairo, pango, librsvg, Xft, Papirus icons, Noto fonts with Chinese and emoji,
Thunar), builds and installs `yadwde`, `yadw-term`, `yadw-about`, `yadw-settings` and `yadw-login`, the yadw icon theme,
turns the login screen on, and sets up the user's `~/.xinitrc` and GTK dark theme.

To build only: `make` (needs libX11, Xcomposite, Xdamage, Xfixes, Xrender, Xcursor, Xft, cairo, pango, librsvg).

## Test

`test/xtest.sh <built tree> <out dir>` runs the desktop on a virtual screen (Xvfb), drives it with xdotool
(opening windows, the dock, menus, launcher, minimize, Alt+Tab, zoom, snapping, dialogs, closing)
and saves screenshots, some in the middle of animations. `test/walls.sh` renders every wallpaper; `test/settings.sh` drives System Settings and checks that the desktop and terminal follow.
