#!/usr/bin/env python3
"""Draw the yadw icon theme: app icons on a rounded square with a soft gradient and a white glyph,
folders, file types and menu actions, all in one style. Writes icons/yadw/ (an icon theme that
falls back to Papirus for anything it doesn't have).

usage: python3 icons/make-icons.py   (from the repo root)"""
import math
import os

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "yadw")
S = 128


def grad(id_, a, b, x1=0, y1=0, x2=0, y2=1):
    return (f'<linearGradient id="{id_}" x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}">'
            f'<stop offset="0" stop-color="{a}"/><stop offset="1" stop-color="{b}"/></linearGradient>')


SHADOW = ('<filter id="sh" x="-20%" y="-20%" width="140%" height="150%">'
          '<feGaussianBlur in="SourceAlpha" stdDeviation="3"/><feOffset dy="3" result="b"/>'
          '<feComponentTransfer><feFuncA type="linear" slope="0.35"/></feComponentTransfer>'
          '<feMerge><feMergeNode/><feMergeNode in="SourceGraphic"/></feMerge></filter>'
          '<filter id="gs" x="-20%" y="-20%" width="140%" height="150%">'
          '<feGaussianBlur in="SourceAlpha" stdDeviation="1.6"/><feOffset dy="1.5" result="b"/>'
          '<feComponentTransfer><feFuncA type="linear" slope="0.30"/></feComponentTransfer>'
          '<feMerge><feMergeNode/><feMergeNode in="SourceGraphic"/></feMerge></filter>')


def squircle(x=10, y=8, w=108, h=108):
    """A superellipse-ish rounded square (continuous corners), like a phone app icon."""
    r = w * 0.235
    k = r * 0.62
    return (f'M{x + r},{y} H{x + w - r} C{x + w - r + k},{y} {x + w},{y + r - k} {x + w},{y + r} '
            f'V{y + h - r} C{x + w},{y + h - r + k} {x + w - r + k},{y + h} {x + w - r},{y + h} '
            f'H{x + r} C{x + r - k},{y + h} {x},{y + h - r + k} {x},{y + h - r} '
            f'V{y + r} C{x},{y + r - k} {x + r - k},{y} {x + r},{y} Z')


def app(top, bot, glyph, defs=""):
    """An app icon: gradient tile, light rim at the top, glyph on top with a small shadow."""
    p = squircle()
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {S} {S}" width="{S}" height="{S}"><defs>'
            f'{grad("bg", top, bot)}{grad("rim", "#ffffff", "#ffffff00")}'
            f'<radialGradient id="gl" cx="0.5" cy="0" r="0.9"><stop offset="0" stop-color="#fff" stop-opacity="0.22"/>'
            f'<stop offset="1" stop-color="#fff" stop-opacity="0"/></radialGradient>'
            f'<clipPath id="cl"><path d="{p}"/></clipPath>{SHADOW}{defs}</defs>'
            f'<path d="{p}" fill="url(#bg)" filter="url(#sh)"/>'
            f'<g clip-path="url(#cl)"><rect x="0" y="0" width="{S}" height="70" fill="url(#gl)"/></g>'
            f'<path d="{p}" fill="none" stroke="url(#rim)" stroke-opacity="0.35" stroke-width="1.5"/>'
            f'<g filter="url(#gs)">{glyph}</g></svg>')


W = 'fill="#fff"'
LINE = 'fill="none" stroke-linecap="round" stroke-linejoin="round"'
WS = LINE + ' stroke="#fff"'


def gear(cx, cy, r_out, r_in, teeth, hole):
    pts = []
    n = teeth * 4
    for i in range(n):
        a = 2 * math.pi * i / n - math.pi / n
        r = r_out if (i % 4) in (1, 2) else r_in
        pts.append(f"{cx + r * math.cos(a):.2f},{cy + r * math.sin(a):.2f}")
    d = "M" + " L".join(pts) + " Z"
    d += (f" M{cx + hole},{cy} A{hole},{hole} 0 1 0 {cx - hole},{cy} A{hole},{hole} 0 1 0 {cx + hole},{cy} Z")
    return f'<path d="{d}" fill-rule="evenodd" {W}/>'


# ---------------------------------------------------------------- glyphs
FOLDER_GLYPH = (f'<path d="M30,42 a6,6 0 0 1 6,-6 h16 l7,7 h33 a6,6 0 0 1 6,6 v36 a6,6 0 0 1 -6,6 h-56 '
                f'a6,6 0 0 1 -6,-6 z" {W}/>'
                '<path d="M30,52 h68" stroke="#3f8de0" stroke-opacity="0.35" stroke-width="3"/>')

TERMINAL = (f'<rect x="26" y="32" width="76" height="60" rx="8" fill="#0b0f14" fill-opacity="0.55"/>'
            f'<path d="M38,50 l13,11 l-13,11" {LINE} stroke="#5ef0b4" stroke-width="7"/>'
            f'<path d="M58,76 h24" {WS} stroke-width="7"/>')

GLOBE = (f'<circle cx="64" cy="62" r="32" {WS} stroke-width="5"/>'
         f'<ellipse cx="64" cy="62" rx="14" ry="32" {WS} stroke-width="4.5"/>'
         f'<path d="M33,52 h62 M33,72 h62" {WS} stroke-width="4.5"/>'
         f'<path d="M64,30 v64" {WS} stroke-width="4"/>')

MONITOR = (f'<rect x="24" y="32" width="80" height="58" rx="8" fill="#000" fill-opacity="0.35"/>'
           '<path d="M24,51 h80 M24,71 h80 M51,32 v58 M77,32 v58" stroke="#fff" stroke-opacity="0.08" stroke-width="1.5"/>'
           f'<path d="M30,64 h14 l6,-16 l9,32 l9,-26 l6,10 h30" {LINE} stroke="#62f58c" stroke-width="5.5"/>')

matrix = []
for i, (x, n, o) in enumerate([(30, 5, 0), (43, 3, 2), (56, 6, 1), (69, 4, 0), (82, 5, 2), (95, 3, 1)]):
    for k in range(n):
        y = 26 + (o + k) * 12
        a = 0.25 + 0.75 * (k + 1) / n
        fill = "#d9ffe3" if k == n - 1 else "#3cf07a"
        matrix.append(f'<rect x="{x}" y="{y}" width="8" height="8" rx="2" fill="{fill}" fill-opacity="{a:.2f}"/>')
MATRIX = "".join(matrix)

SNAKE = (f'<path d="M32,86 h28 a10,10 0 0 0 0,-20 h-10 a10,10 0 0 1 0,-20 h34" {WS} stroke-width="12"/>'
         '<circle cx="86" cy="46" r="9" fill="#fff"/><circle cx="89" cy="43" r="2.4" fill="#2f7d32"/>'
         '<circle cx="90" cy="84" r="9" fill="#ff5a5f"/><path d="M90,75 q3,-6 8,-6" stroke="#2f7d32" stroke-width="3" fill="none"/>')

TRAIN = (f'<rect x="30" y="38" width="48" height="36" rx="5" {W}/>'
         '<rect x="38" y="45" width="14" height="12" rx="2" fill="#e86f2c"/>'
         f'<rect x="76" y="52" width="24" height="22" rx="4" {W}/><rect x="82" y="40" width="9" height="14" rx="2" {W}/>'
         '<circle cx="42" cy="84" r="8" fill="#fff" stroke="#e86f2c" stroke-width="3"/>'
         '<circle cx="64" cy="84" r="8" fill="#fff" stroke="#e86f2c" stroke-width="3"/>'
         '<circle cx="88" cy="84" r="8" fill="#fff" stroke="#e86f2c" stroke-width="3"/>'
         '<circle cx="86" cy="30" r="4" fill="#fff" fill-opacity="0.7"/><circle cx="94" cy="24" r="5" fill="#fff" fill-opacity="0.5"/>')

YADW = f'<path d="M40,34 L64,62 L88,34 M64,62 V96" {WS} stroke-width="13"/>'

EDITOR = ('<rect x="34" y="26" width="52" height="72" rx="6" fill="#fff"/>'
          '<path d="M44,44 h32 M44,56 h32 M44,68 h20" stroke="#c4a25a" stroke-width="4" stroke-linecap="round"/>'
          '<path d="M74,92 l22,-38 l9,5 l-22,38 l-11,5 z" fill="#3a3f47" stroke="#fff" stroke-width="3" stroke-linejoin="round"/>')

CALC = ''.join(f'<rect x="{30 + c * 18}" y="{52 + r * 16}" width="14" height="12" rx="3" '
               f'fill="{"#ff9f2e" if c == 3 else "#fff"}" fill-opacity="{1 if c == 3 else 0.9}"/>'
               for r in range(3) for c in range(4)) + \
    '<rect x="30" y="26" width="68" height="18" rx="4" fill="#000" fill-opacity="0.35"/>' \
    '<path d="M80,35 h12" stroke="#fff" stroke-width="4" stroke-linecap="round"/>'

IMAGE = ('<rect x="26" y="32" width="76" height="60" rx="8" fill="#fff"/>'
         '<circle cx="84" cy="48" r="7" fill="#ffc542"/>'
         '<path d="M30,88 l22,-28 l16,18 l10,-10 l20,20 z" fill="#33a46b"/>')

MUSIC = f'<path d="M56,40 l36,-10 v46" {WS} stroke-width="7"/><circle cx="48" cy="84" r="11" {W}/><circle cx="84" cy="78" r="11" {W}/><path d="M56,40 v44" {WS} stroke-width="7"/>'

VIDEO = f'<circle cx="64" cy="62" r="30" fill="#fff" fill-opacity="0.18"/><path d="M54,44 L84,62 L54,80 Z" {W} stroke="#fff" stroke-width="6" stroke-linejoin="round"/>'

HELP = (f'<path d="M48,48 a16,16 0 1 1 22,15 c-4,2 -6,5 -6,9 v4" {WS} stroke-width="10"/>'
        f'<circle cx="64" cy="92" r="6" {W}/>')

SEARCH = f'<circle cx="58" cy="56" r="20" {WS} stroke-width="9"/><path d="M73,71 l18,18" {WS} stroke-width="11"/>'

WALL = ('<rect x="24" y="32" width="80" height="60" rx="8" fill="#fff" fill-opacity="0.95"/>'
        '<path d="M28,74 q18,-14 36,-4 t40,-8 v22 a6,6 0 0 1 -6,6 h-64 a6,6 0 0 1 -6,-6 z" fill="#7a5cf0"/>'
        '<path d="M28,82 q20,-10 40,-2 t36,-4 v10 a6,6 0 0 1 -6,6 h-64 a6,6 0 0 1 -6,-6 z" fill="#3f8de0"/>'
        '<circle cx="82" cy="50" r="7" fill="#ffb347"/>')

POWER = f'<path d="M48,40 a28,28 0 1 0 32,0" {WS} stroke-width="9"/><path d="M64,30 v30" {WS} stroke-width="9"/>'
REBOOT = (f'<path d="M86,56 a24,24 0 1 1 -8,-20" {WS} stroke-width="9"/>'
          f'<path d="M70,26 l14,12 l-16,8" {WS} stroke-width="8"/>')
LOGOUT = (f'<path d="M66,34 h-28 a6,6 0 0 0 -6,6 v44 a6,6 0 0 0 6,6 h28" {WS} stroke-width="8"/>'
          f'<path d="M56,62 h40 M82,48 l14,14 l-14,14" {WS} stroke-width="8"/>')
CLOCK = (f'<circle cx="64" cy="62" r="32" {W}/><path d="M64,42 v22 l14,9" fill="none" stroke="#2f6fd6" stroke-width="6" stroke-linecap="round" stroke-linejoin="round"/>')
CAL = ('<rect x="30" y="30" width="68" height="64" rx="10" fill="#fff"/>'
       '<path d="M30,40 a10,10 0 0 1 10,-10 h48 a10,10 0 0 1 10,10 v8 h-68 z" fill="#ff5a5f"/>'
       '<text x="64" y="86" font-family="Noto Sans, sans-serif" font-weight="700" font-size="34" text-anchor="middle" fill="#2b2f36">21</text>')
APPGEN = f'<path d="M64,30 l30,17 v34 l-30,17 l-30,-17 v-34 z" {WS} stroke-width="7"/><path d="M34,47 l30,17 l30,-17 M64,64 v34" {WS} stroke-width="6"/>'
TRASHG = (f'<path d="M38,44 h52 l-5,48 a6,6 0 0 1 -6,5 h-30 a6,6 0 0 1 -6,-5 z" {W}/>'
          f'<path d="M32,40 h64 M54,40 v-6 h20 v6" {WS} stroke-width="6"/>'
          '<path d="M54,56 v30 M74,56 v30" stroke="#6b7480" stroke-width="4" stroke-linecap="round"/>')
NETWORK = (f'<path d="M30,56 a48,48 0 0 1 68,0 M40,67 a33,33 0 0 1 48,0 M50,78 a18,18 0 0 1 28,0" {WS} stroke-width="8"/>'
           f'<circle cx="64" cy="90" r="6" {W}/>')
STORE = (f'<path d="M36,46 h56 l-5,42 a6,6 0 0 1 -6,5 h-34 a6,6 0 0 1 -6,-5 z" {W}/>'
         f'<path d="M50,46 v-6 a14,14 0 0 1 28,0 v6" {WS} stroke-width="6"/>'
         '<path d="M64,58 v22 M55,71 l9,9 l9,-9" fill="none" stroke="#2f80ed" stroke-width="6" stroke-linecap="round" stroke-linejoin="round"/>')
INFO = f'<circle cx="64" cy="40" r="7" {W}/><path d="M64,56 v38" {WS} stroke-width="12"/>'

PALETTE = ('<path d="M64,28 c-21,0 -38,16 -38,35 c0,19 16,33 34,33 c6,0 8,-4 6,-9 c-2,-5 0,-9 6,-9 h8 c11,0 20,-7 20,-18 c0,-18 -16,-32 -36,-32 z" fill="#fff"/>'
           '<circle cx="46" cy="58" r="6" fill="#ff5a5f"/><circle cx="60" cy="44" r="6" fill="#ffb347"/>'
           '<circle cx="78" cy="46" r="6" fill="#3fd67a"/><circle cx="88" cy="62" r="6" fill="#3f8de0"/>')
DOCKG = ('<rect x="26" y="34" width="76" height="46" rx="6" fill="#fff" fill-opacity="0.35"/>'
         '<rect x="24" y="82" width="80" height="18" rx="7" fill="#fff"/>'
         '<rect x="31" y="86" width="10" height="10" rx="3" fill="#3f8de0"/><rect x="45" y="86" width="10" height="10" rx="3" fill="#ff5a5f"/>'
         '<rect x="59" y="86" width="10" height="10" rx="3" fill="#3fd67a"/><rect x="73" y="86" width="10" height="10" rx="3" fill="#ffb347"/>'
         '<rect x="87" y="86" width="10" height="10" rx="3" fill="#8a5cf0"/>')

DISPLAYG = ('<rect x="24" y="30" width="80" height="54" rx="7" fill="#fff"/>'
            '<rect x="30" y="36" width="68" height="42" rx="3" fill="#3a7bd5"/>'
            '<path d="M30,70 l18,-14 l14,10 l12,-8 l24,14 v6 h-68 z" fill="#8fd3ff"/>'
            '<rect x="56" y="84" width="16" height="10" fill="#fff"/><rect x="44" y="94" width="40" height="6" rx="3" fill="#fff"/>')
SOUNDG = ('<path d="M30,52 h14 l20,-16 v56 l-20,-16 h-14 z" fill="#fff"/>'
          '<path d="M74,50 a16,16 0 0 1 0,28 M82,40 a28,28 0 0 1 0,48" fill="none" stroke="#fff" stroke-width="7" stroke-linecap="round"/>')
KEYBG = ('<rect x="20" y="40" width="88" height="50" rx="8" fill="#fff"/>'
         + ''.join(f'<rect x="{27 + 13*i}" y="{47 + 12*j}" width="9" height="8" rx="2" fill="#6b7686"/>' for j in range(2) for i in range(6))
         + '<rect x="40" y="73" width="48" height="9" rx="2" fill="#6b7686"/>')
USERSG = ('<circle cx="52" cy="50" r="14" fill="#fff"/><path d="M26,96 a26,24 0 0 1 52,0 z" fill="#fff"/>'
          '<circle cx="82" cy="48" r="11" fill="#fff" fill-opacity="0.7"/><path d="M68,74 a22,20 0 0 1 36,22 h-20 z" fill="#fff" fill-opacity="0.7"/>')

APPS = {
    "preferences-desktop-theme": ("#ff9a8b", "#c7509e", PALETTE, ["preferences-desktop-color", "applications-graphics", "yadw-appearance"]),
    "preferences-desktop-dock": ("#7fb2ff", "#4258d9", DOCKG, ["yadw-dock"]),
    "preferences-desktop-display": ("#6fc3ff", "#2a62c9", DISPLAYG, ["video-display", "display", "preferences-desktop-screensaver"]),
    "multimedia-volume-control": ("#ff8f6b", "#d94a62", SOUNDG, ["audio-volume-high", "preferences-desktop-sound", "audio-card"]),
    "preferences-desktop-keyboard": ("#9aa5b4", "#4f5a69", KEYBG, ["input-keyboard", "preferences-desktop-peripherals", "input-mouse"]),
    "system-users": ("#c48bff", "#7a45d6", USERSG, ["preferences-system-users", "user-info", "system-config-users"]),
    # name: (top, bottom, glyph, aliases)
    "utilities-terminal": ("#465263", "#1c222b", TERMINAL,
                           ["terminal", "yadw-term", "Yadw-term", "st", "xterm", "org.gnome.Terminal", "utilities-x-terminal"]),
    "system-file-manager": ("#5fb6ff", "#2d72d9", FOLDER_GLYPH,
                            ["org.xfce.thunar", "thunar", "Thunar", "file-manager", "org.gnome.Nautilus", "nautilus"]),
    "web-browser": ("#4fd1ff", "#1e5fd8", GLOBE,
                    ["firefox", "org.mozilla.firefox", "firefox-esr", "internet-web-browser", "chromium", "browser"]),
    "preferences-system": ("#a3acb9", "#5b6472", gear(64, 62, 33, 25, 10, 11),
                           ["preferences-desktop", "systemsettings", "gnome-settings", "settings", "yadw-settings", "configure"]),
    "utilities-system-monitor": ("#2f3a46", "#11161c", MONITOR,
                                 ["htop", "top", "gnome-system-monitor", "yadw-monitor", "system-monitor"]),
    "yadw-matrix": ("#103d22", "#020805", MATRIX, ["cmatrix"]),
    "yadw-snake": ("#7ed957", "#2f8f3a", SNAKE, ["snake", "nsnake"]),
    "yadw-train": ("#ffb15e", "#e05a2a", TRAIN, ["sl"]),
    "yadwos": ("#4ddcf0", "#1677c9", YADW, ["yadw-about", "distributor-logo", "start-here", "yadw"]),
    "accessories-text-editor": ("#ffe28a", "#f2b53d", EDITOR, ["text-editor", "gedit", "mousepad", "org.xfce.mousepad", "nano", "vim"]),
    "accessories-calculator": ("#4a4f58", "#1f2228", CALC, ["calculator", "gnome-calculator", "galculator"]),
    "image-viewer": ("#8fd3ff", "#3b8ee0", IMAGE, ["eog", "ristretto", "org.xfce.ristretto", "feh", "gpicview", "viewnior"]),
    "multimedia-audio-player": ("#ff8fb1", "#e0336b", MUSIC, ["audio-player", "music", "rhythmbox", "audacious"]),
    "multimedia-video-player": ("#ff7a6b", "#c9302c", VIDEO, ["video-player", "mpv", "vlc", "totem", "parole", "org.xfce.Parole"]),
    "help-browser": ("#6fb6ff", "#2e6fe0", HELP, ["help", "help-contents", "yelp"]),
    "system-search": ("#9aa7ff", "#5a4fe0", SEARCH, ["search", "edit-find", "yadw-launcher"]),
    "preferences-desktop-wallpaper": ("#ffd6e8", "#c9b6ff", WALL, ["wallpaper", "background"]),
    "system-shutdown": ("#ff7a7a", "#d9363e", POWER, ["shutdown", "gnome-shutdown", "system-shutdown-symbolic"]),
    "system-reboot": ("#ffcf6b", "#e8912c", REBOOT, ["reboot", "system-restart", "view-refresh"]),
    "system-log-out": ("#9fb0c4", "#5b6b80", LOGOUT, ["logout", "application-exit", "gnome-logout"]),
    "preferences-system-time": ("#6aa8ff", "#2f6fd6", CLOCK, ["clock", "org.gnome.clocks", "accessories-clock"]),
    "office-calendar": ("#f4f6f8", "#c9d0d8", CAL, ["calendar", "org.gnome.Calendar"]),
    "application-x-executable": ("#8b95a3", "#4b5462", APPGEN, ["application-default-icon", "yadw-app", "exec", "unknown"]),
    "user-trash-full": ("#a5aeb9", "#6b7480", TRASHG, []),
    "preferences-system-network": ("#5ee0c8", "#159a8a", NETWORK, ["network-wireless", "nm-device-wireless", "network"]),
    "system-software-install": ("#6fc3ff", "#2f80ed", STORE, ["pkg", "software-store", "gnome-software", "system-software-update"]),
    "dialog-information": ("#6fb6ff", "#2e6fe0", INFO, ["help-about", "info"]),
}

# ---------------------------------------------------------------- folders
FOLDER_EMBLEM = {
    "folder": "",
    "folder-documents": '<path d="M54,64 h22 l8,8 v22 h-30 z" fill="#fff" fill-opacity="0.85"/>',
    "folder-download": '<path d="M64,58 v26 M53,74 l11,11 l11,-11" fill="none" stroke="#fff" stroke-opacity="0.9" stroke-width="7" stroke-linecap="round" stroke-linejoin="round"/>',
    "folder-pictures": '<path d="M48,92 l12,-16 l9,10 l6,-6 l12,12 z" fill="#fff" fill-opacity="0.9"/><circle cx="78" cy="68" r="5" fill="#fff" fill-opacity="0.9"/>',
    "folder-music": '<path d="M60,68 l20,-5 v22" fill="none" stroke="#fff" stroke-opacity="0.9" stroke-width="5" stroke-linecap="round"/><circle cx="56" cy="88" r="6" fill="#fff" fill-opacity="0.9"/><circle cx="76" cy="85" r="6" fill="#fff" fill-opacity="0.9"/><path d="M60,68 v20" stroke="#fff" stroke-opacity="0.9" stroke-width="5"/>',
    "folder-videos": '<path d="M57,66 L79,79 L57,92 Z" fill="#fff" fill-opacity="0.9"/>',
    "user-desktop": '<rect x="48" y="66" width="32" height="20" rx="3" fill="none" stroke="#fff" stroke-opacity="0.9" stroke-width="4"/><path d="M58,92 h12" stroke="#fff" stroke-opacity="0.9" stroke-width="4" stroke-linecap="round"/>',
    "user-home": '<path d="M48,78 l16,-14 l16,14 v14 h-10 v-9 h-12 v9 h-10 z" fill="#fff" fill-opacity="0.9"/>',
    "folder-publicshare": '<circle cx="56" cy="78" r="6" fill="#fff" fill-opacity="0.9"/><circle cx="76" cy="68" r="6" fill="#fff" fill-opacity="0.9"/><circle cx="76" cy="90" r="6" fill="#fff" fill-opacity="0.9"/><path d="M56,78 l20,-10 M56,78 l20,12" stroke="#fff" stroke-opacity="0.9" stroke-width="3"/>',
    "folder-templates": '<rect x="52" y="64" width="24" height="28" rx="3" fill="none" stroke="#fff" stroke-opacity="0.9" stroke-width="4" stroke-dasharray="5 4"/>',
    "folder-remote": '<circle cx="64" cy="78" r="13" fill="none" stroke="#fff" stroke-opacity="0.9" stroke-width="4"/><path d="M51,78 h26 M64,65 c-7,8 -7,18 0,26 c7,-8 7,-18 0,-26" fill="none" stroke="#fff" stroke-opacity="0.9" stroke-width="3"/>',
}
FOLDER_ALIASES = {
    "folder": ["inode-directory", "folder-open", "folder-drag-accept", "gtk-directory", "folder-visiting"],
    "folder-documents": ["folder-text"],
    "folder-download": ["folder-downloads"],
    "folder-pictures": ["folder-images"],
    "folder-music": ["folder-sound"],
    "folder-videos": ["folder-video"],
    "user-desktop": ["folder-desktop"],
    "user-home": ["folder-home", "go-home"],
    "folder-publicshare": ["folder-public"],
    "folder-templates": [],
    "folder-remote": ["network-workgroup", "folder-network"],
}


def folder(emblem):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {S} {S}" width="{S}" height="{S}"><defs>'
            f'{grad("back", "#3d8be6", "#2a6cc9")}{grad("front", "#7cc4ff", "#3f93ee")}{SHADOW}</defs>'
            '<g filter="url(#sh)">'
            '<path d="M12,30 a8,8 0 0 1 8,-8 h28 a8,8 0 0 1 6,3 l7,7 h47 a8,8 0 0 1 8,8 v56 a8,8 0 0 1 -8,8 h-88 a8,8 0 0 1 -8,-8 z" fill="url(#back)"/>'
            '<rect x="18" y="34" width="92" height="30" rx="4" fill="#fff" fill-opacity="0.92"/>'
            '<path d="M12,52 a8,8 0 0 1 8,-8 h88 a8,8 0 0 1 8,8 v46 a8,8 0 0 1 -8,8 h-88 a8,8 0 0 1 -8,-8 z" fill="url(#front)"/>'
            '<path d="M13,52 a7,7 0 0 1 7,-7 h88 a7,7 0 0 1 7,7" fill="none" stroke="#fff" stroke-opacity="0.45" stroke-width="1.5"/>'
            f'</g>{emblem}</svg>')


# ---------------------------------------------------------------- file types
def page(color, label, glyph=""):
    lab = (f'<text x="64" y="104" font-family="Noto Sans, sans-serif" font-weight="700" font-size="15" '
           f'text-anchor="middle" fill="#fff">{label}</text>') if label else ""
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {S} {S}" width="{S}" height="{S}"><defs>{SHADOW}'
            f'{grad("pg", "#ffffff", "#e8ecf1")}</defs><g filter="url(#sh)">'
            '<path d="M30,12 h46 l26,26 v76 a6,6 0 0 1 -6,6 h-66 a6,6 0 0 1 -6,-6 v-96 a6,6 0 0 1 6,-6 z" fill="url(#pg)"/>'
            '<path d="M76,12 v20 a6,6 0 0 0 6,6 h20 z" fill="#cfd6de"/>'
            f'<rect x="24" y="88" width="80" height="22" fill="{color}"/></g>{glyph}{lab}</svg>')


LINES = '<path d="M38,46 h30 M38,56 h52 M38,66 h52 M38,76 h40" stroke="#b6bfca" stroke-width="4" stroke-linecap="round"/>'
MIME = {
    "text-x-generic": ("#7d8896", "TXT", LINES, ["text-plain", "text-x-readme", "text-x-log", "application-x-zerosize"]),
    "text-x-script": ("#2fb36b", "SH", '<path d="M40,50 l12,10 l-12,10 M58,72 h22" fill="none" stroke="#2fb36b" stroke-width="6" stroke-linecap="round" stroke-linejoin="round"/>',
                      ["application-x-shellscript", "text-x-python", "text-x-csrc", "text-x-chdr", "text-x-makefile"]),
    "image-x-generic": ("#3b8ee0", "IMG", '<path d="M38,78 l14,-18 l10,12 l8,-8 l18,14 z" fill="#3b8ee0"/><circle cx="76" cy="54" r="6" fill="#ffb347"/>',
                        ["image-png", "image-jpeg", "image-svg+xml", "image-gif"]),
    "audio-x-generic": ("#e0336b", "MP3", '<path d="M56,52 l22,-6 v26" fill="none" stroke="#e0336b" stroke-width="5" stroke-linecap="round"/><circle cx="52" cy="74" r="7" fill="#e0336b"/><circle cx="74" cy="72" r="7" fill="#e0336b"/><path d="M56,52 v22" stroke="#e0336b" stroke-width="5"/>',
                        ["audio-mpeg", "audio-x-wav", "audio-flac"]),
    "video-x-generic": ("#c9302c", "MP4", '<path d="M54,48 L78,62 L54,76 Z" fill="#c9302c"/>', ["video-mp4", "video-x-matroska", "video-webm"]),
    "package-x-generic": ("#c58a3b", "PKG", '<path d="M44,50 l20,-10 l20,10 v22 l-20,10 l-20,-10 z M44,50 l20,10 l20,-10 M64,60 v22" fill="none" stroke="#c58a3b" stroke-width="4" stroke-linejoin="round"/>',
                          ["application-zip", "application-x-tar", "application-x-compressed-tar", "application-x-xz", "application-gzip", "application-x-archive"]),
    "application-pdf": ("#e2483d", "PDF", LINES, ["application-x-pdf"]),
    "text-html": ("#e8912c", "HTML", '<path d="M48,50 l-10,12 l10,12 M80,50 l10,12 l-10,12 M70,46 l-12,32" fill="none" stroke="#e8912c" stroke-width="5" stroke-linecap="round" stroke-linejoin="round"/>',
                  ["application-xhtml+xml", "text-css", "application-json", "text-xml"]),
}

# ---------------------------------------------------------------- devices / places for the file manager sidebar
DEV_TOP = '<rect x="22" y="40" width="84" height="48" rx="8" fill="url(#bg)"/><rect x="22" y="40" width="84" height="48" rx="8" fill="none" stroke="#fff" stroke-opacity="0.3" stroke-width="1.5"/>'
DEVICES = {
    "drive-harddisk": DEV_TOP + '<circle cx="90" cy="76" r="4" fill="#62f58c"/><path d="M34,76 h36" stroke="#fff" stroke-opacity="0.5" stroke-width="4" stroke-linecap="round"/>',
    "drive-removable-media": DEV_TOP + '<rect x="40" y="28" width="48" height="14" rx="3" fill="#c9d0d8"/><circle cx="90" cy="76" r="4" fill="#5aa8f2"/>',
    "computer": '<rect x="20" y="28" width="88" height="60" rx="8" fill="url(#bg)"/><rect x="26" y="34" width="76" height="46" rx="3" fill="#1677c9"/><path d="M48,100 h32 M58,88 v12 M70,88 v12" stroke="#8b95a3" stroke-width="6" stroke-linecap="round"/>',
}
DEV_ALIASES = {"drive-harddisk": ["drive-harddisk-system", "drive-harddisk-root"], "drive-removable-media": ["drive-removable-media-usb", "media-removable"], "computer": ["user-computer", "system"]}


def device(glyph):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {S} {S}" width="{S}" height="{S}"><defs>'
            f'{grad("bg", "#8b95a3", "#4b5462")}{SHADOW}</defs><g filter="url(#sh)">{glyph}</g></svg>')


def trash(full):
    junk = ('<path d="M44,38 l12,-10 l10,8 l12,-12 l8,14" fill="#fff" fill-opacity="0.9" stroke="#c9d0d8" stroke-width="2"/>'
            if full else "")
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {S} {S}" width="{S}" height="{S}"><defs>'
            f'{grad("bin", "#eef2f6", "#b9c3ce")}{SHADOW}</defs><g filter="url(#sh)">{junk}'
            '<path d="M30,40 h68 l-7,70 a8,8 0 0 1 -8,7 h-38 a8,8 0 0 1 -8,-7 z" fill="url(#bin)"/>'
            '<rect x="26" y="34" width="76" height="10" rx="5" fill="#dfe5eb"/>'
            '<path d="M48,56 l3,48 M64,56 v48 M80,56 l-3,48" stroke="#8b95a3" stroke-opacity="0.6" stroke-width="4" stroke-linecap="round"/></g></svg>')


def write(cat, name, svg, aliases=()):
    d = os.path.join(OUT, "scalable", cat)
    os.makedirs(d, exist_ok=True)
    with open(os.path.join(d, name + ".svg"), "w") as f:
        f.write(svg)
    for a in aliases:
        p = os.path.join(d, a + ".svg")
        if os.path.lexists(p):
            os.remove(p)
        os.symlink(name + ".svg", p)


def main():
    for name, (top, bot, glyph, aliases) in APPS.items():
        cat = "actions" if name.startswith("system-") and name not in ("system-file-manager", "system-search", "system-software-install") else "apps"
        write(cat, name, app(top, bot, glyph), aliases)
    for name, emblem in FOLDER_EMBLEM.items():
        write("places", name, folder(emblem), FOLDER_ALIASES[name])
    write("places", "user-trash", trash(False), ["trashcan_empty", "user-trash-empty"])
    write("places", "user-trash-full-places", trash(True), [])
    os.replace(os.path.join(OUT, "scalable/places/user-trash-full-places.svg"), os.path.join(OUT, "scalable/places/user-trash-full.svg"))
    for name, (color, label, glyph, aliases) in MIME.items():
        write("mimetypes", name, page(color, label, glyph), aliases)
    for name, glyph in DEVICES.items():
        write("devices", name, device(glyph), DEV_ALIASES[name])
    with open(os.path.join(OUT, "index.theme"), "w") as f:
        f.write("[Icon Theme]\nName=yadw\nComment=The yadwOS icons\nInherits=Papirus-Dark,Papirus,Adwaita,hicolor\n"
                "Directories=scalable/apps,scalable/places,scalable/mimetypes,scalable/devices,scalable/actions\n\n")
        for cat, ctx in (("apps", "Applications"), ("places", "Places"), ("mimetypes", "MimeTypes"),
                         ("devices", "Devices"), ("actions", "Actions")):
            f.write(f"[scalable/{cat}]\nSize=128\nMinSize=8\nMaxSize=512\nType=Scalable\nContext={ctx}\n\n")


if __name__ == "__main__":
    main()
