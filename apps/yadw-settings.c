/* yadw-settings: System Settings for yadwOS.
 *
 * Sections: Appearance (accent color, animation speed), Wallpaper, Dock (icon size, magnification),
 * Terminal (theme, text size, cursor, see-through), Network (addresses, Wi-Fi driver), About.
 * Everything applies at once: the desktop settings go to ~/.config/yadwde/settings and the terminal
 * settings to ~/.config/yadw/terminal, then yadwde and open yadw-term windows get SIGUSR1 to reload.
 *
 * usage: yadw-settings [section]   (appearance, wallpaper, dock, terminal, network, about) */
#define _DEFAULT_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <cairo.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <librsvg/rsvg.h>
#include <math.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <pango/pangocairo.h>
#include <signal.h>
#include <stdarg.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <pwd.h>
#include <time.h>
#include <unistd.h>

#include "../common/wallpaper.h"

#define W        800
#define H        560
#define SIDE     210
#define FONT     "Noto Sans 10"
#define FONT_B   "Noto Sans Bold 10"
#define FONT_T   "Noto Sans Bold 17"
#define FONT_S   "Noto Sans 9"
#define BG       0x1c2026
#define SIDEBG   0x16191e
#define CARD     0x242a32
#define CARD2    0x2d343d
#define TXT      0xe9edf2
#define TXT2     0x9aa3ad

static Display *dpy;
static Window win;
static int scr;
static Pixmap back;
static cairo_surface_t *backs;
static Atom a_delete;

/* ---------------------------------------------------------------- settings */
static const struct { const char *name; unsigned rgb; } ACCENTS[] = {
    { "Teal", 0x1f9ed1 }, { "Blue", 0x2f6fe0 }, { "Purple", 0x8a5cf0 }, { "Pink", 0xe0457b },
    { "Orange", 0xf08a24 }, { "Green", 0x2fae66 }, { "Graphite", 0x6b7480 },
};
#define NACC (int)(sizeof ACCENTS / sizeof *ACCENTS)
static const char *ANIMS[] = { "normal", "fast", "off" };
static const int DOCK_SIZES[] = { 44, 52, 64 };
static const struct { const char *name; unsigned bg, fg, c1, c2, c3; } TTHEMES[] = {
    { "yadw", 0x13171c, 0xe6eaef, 0x7ed491, 0x5aa8f2, 0x3fd6f2 },
    { "Midnight", 0x0b0e1a, 0xd8def5, 0x7ee0b0, 0x6f9bff, 0x8aa4ff },
    { "Light", 0xf7f8fa, 0x24292f, 0x1a7f37, 0x0969da, 0x1f6feb },
    { "Ember", 0x1b1411, 0xf0e3d4, 0xa5c96b, 0xf5b85a, 0xffa657 },
    { "Matrix", 0x020804, 0x8cff9e, 0x3cf07a, 0x2fbf5a, 0x3cf07a },
};
#define NTT (int)(sizeof TTHEMES / sizeof *TTHEMES)
static const int OPACITIES[] = { 100, 95, 90, 85 };

static struct {
    int wall, dock, magnify, anim, accent;          /* dock: index in DOCK_SIZES, anim: index in ANIMS */
    int ttheme, tsize, tcursor, tblink, topacity;   /* topacity: index in OPACITIES */
    char tfont[128];
    int clock24, show_date, natural, repeat, pointer;  /* repeat, pointer: index in SPEEDS */
    char keyboard[16];
} S = { 0, 1, 1, 0, 0, 0, 12, 0, 1, 0, "Noto Sans Mono", 1, 1, 0, 1, 1, "" };
static const char *SPEEDS[] = { "slow", "normal", "fast" };

static void cfg_path(char *out, size_t n, const char *dir, const char *file) {
    snprintf(out, n, "%s/.config/%s%s%s", getenv("HOME") ? getenv("HOME") : ".", dir, file ? "/" : "", file ? file : "");
}

static void load(void) {
    char path[512], line[256];
    cfg_path(path, sizeof path, "yadwde", "settings");
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(line, "wallpaper")) S.wall = ((atoi(v) % NWALL) + NWALL) % NWALL;
        else if (!strcmp(line, "dock_size")) {
            int px = atoi(v);
            S.dock = px <= 46 ? 0 : px >= 60 ? 2 : 1;
        } else if (!strcmp(line, "magnify")) S.magnify = atoi(v) != 0;
        else if (!strcmp(line, "animations")) S.anim = !strcmp(v, "fast") ? 1 : !strcmp(v, "off") ? 2 : 0;
        else if (!strcmp(line, "clock24")) S.clock24 = atoi(v) != 0;
        else if (!strcmp(line, "show_date")) S.show_date = atoi(v) != 0;
        else if (!strcmp(line, "natural")) S.natural = atoi(v) != 0;
        else if (!strcmp(line, "keyboard")) snprintf(S.keyboard, sizeof S.keyboard, "%s", v);
        else if (!strcmp(line, "repeat")) { for (int i = 0; i < 3; i++) if (!strcmp(v, SPEEDS[i])) S.repeat = i; }
        else if (!strcmp(line, "pointer")) { for (int i = 0; i < 3; i++) if (!strcmp(v, SPEEDS[i])) S.pointer = i; }
        else if (!strcmp(line, "accent")) {
            unsigned c = (unsigned)strtoul(v + (v[0] == '#'), NULL, 16);
            for (int i = 0; i < NACC; i++) if (ACCENTS[i].rgb == c) S.accent = i;
        }
    }
    if (f) fclose(f);
    cfg_path(path, sizeof path, "yadw", "terminal");
    f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(line, "theme")) { for (int i = 0; i < NTT; i++) if (!strcasecmp(TTHEMES[i].name, v)) S.ttheme = i; }
        else if (!strcmp(line, "size")) S.tsize = atoi(v);
        else if (!strcmp(line, "font")) snprintf(S.tfont, sizeof S.tfont, "%s", v);
        else if (!strcmp(line, "cursor")) S.tcursor = !strcmp(v, "underline") ? 1 : !strcmp(v, "bar") ? 2 : 0;
        else if (!strcmp(line, "blink")) S.tblink = atoi(v) != 0;
        else if (!strcmp(line, "opacity")) {
            int o = atoi(v);
            for (int i = 0; i < 4; i++) if (OPACITIES[i] == o) S.topacity = i;
        }
    }
    if (f) fclose(f);
    if (S.tsize < 8) S.tsize = 8;
    if (S.tsize > 24) S.tsize = 24;
}

/* Tell running programs of this user called NAME to reload their settings (SIGUSR1). Not pkill: on
 * FreeBSD it leaves out its own parents, and yadwde is the parent of this app when the dock starts it. */
static void signal_apps(const char *name) {
    FILE *p = popen("ps -x -o pid= -o uid= -o comm=", "r");
    if (!p) return;
    char line[256];
    uid_t me = getuid();
    while (fgets(line, sizeof line, p)) {
        long pid;
        unsigned long uid;
        char comm[128];
        if (sscanf(line, "%ld %lu %127s", &pid, &uid, comm) == 3 && uid == me && !strcmp(comm, name) && pid != getpid())
            kill((pid_t)pid, SIGUSR1);
    }
    pclose(p);
}

static void save_desktop(void) {
    char path[512];
    cfg_path(path, sizeof path, "", NULL);
    mkdir(path, 0755);
    cfg_path(path, sizeof path, "yadwde", NULL);
    mkdir(path, 0755);
    cfg_path(path, sizeof path, "yadwde", "settings");
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "wallpaper=%d\ndock_size=%d\nmagnify=%d\naccent=%06x\nanimations=%s\n", S.wall, DOCK_SIZES[S.dock],
            S.magnify, ACCENTS[S.accent].rgb, ANIMS[S.anim]);
    fprintf(f, "clock24=%d\nshow_date=%d\nnatural=%d\nrepeat=%s\npointer=%s\n", S.clock24, S.show_date, S.natural,
            SPEEDS[S.repeat], SPEEDS[S.pointer]);
    if (S.keyboard[0]) fprintf(f, "keyboard=%s\n", S.keyboard);
    fclose(f);
    signal_apps("yadwde");
}

static void save_terminal(void) {
    char path[512];
    cfg_path(path, sizeof path, "", NULL);
    mkdir(path, 0755);
    cfg_path(path, sizeof path, "yadw", NULL);
    mkdir(path, 0755);
    cfg_path(path, sizeof path, "yadw", "terminal");
    FILE *f = fopen(path, "w");
    if (!f) return;
    static const char *cur[] = { "block", "underline", "bar" };
    fprintf(f, "font=%s\nsize=%d\ntheme=%s\ncursor=%s\nblink=%d\nopacity=%d\n", S.tfont, S.tsize, TTHEMES[S.ttheme].name,
            cur[S.tcursor], S.tblink, OPACITIES[S.topacity]);
    fclose(f);
    signal_apps("yadw-term");
}

/* ---------------------------------------------------------------- drawing helpers */
static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static double frame_dt = 16;
static int animating;
static void approach(double *v, double target, double tau) {
    *v += (target - *v) * (1 - exp(-frame_dt / tau));
    if (fabs(target - *v) < 0.002 * (fabs(target) > 1 ? fabs(target) : 1)) *v = target;
    else animating = 1;
}

static void col(cairo_t *cr, unsigned rgb, double a) {
    cairo_set_source_rgba(cr, ((rgb >> 16) & 255) / 255.0, ((rgb >> 8) & 255) / 255.0, (rgb & 255) / 255.0, a);
}

static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r > h / 2) r = h / 2;
    if (r > w / 2) r = w / 2;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

/* text; align 0 left, 1 center, 2 right; returns the width */
static int text(cairo_t *cr, const char *s, const char *font, double x, double y, unsigned rgb, double a, int align, int maxw) {
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string(font);
    pango_layout_set_font_description(l, fd);
    pango_layout_set_text(l, s, -1);
    if (maxw > 0) {
        pango_layout_set_width(l, maxw * PANGO_SCALE);
        pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    }
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    double tx = align == 1 ? x - tw / 2.0 : align == 2 ? x - tw : x;
    cairo_move_to(cr, tx, y - th / 2.0);
    col(cr, rgb, a);
    pango_cairo_show_layout(cr, l);
    cairo_new_path(cr);                       /* no current point left over for the next shape */
    pango_font_description_free(fd);
    g_object_unref(l);
    return tw;
}

typedef struct Icon { char name[96]; int size; cairo_surface_t *s; struct Icon *next; } Icon;
static Icon *icons;

static cairo_surface_t *icon(const char *name, int size) {
    for (Icon *i = icons; i; i = i->next)
        if (i->size == size && !strcmp(i->name, name)) return i->s;
    static const char *dirs[] = { "apps", "actions", "places", "devices" };
    const char *base = getenv("YADW_ICONS") ? getenv("YADW_ICONS") : "/usr/local/share/icons/yadw";
    cairo_surface_t *s = NULL;
    for (int d = 0; d < 4 && !s; d++) {
        char path[512];
        snprintf(path, sizeof path, "%s/scalable/%s/%s.svg", base, dirs[d], name);
        if (access(path, R_OK)) continue;
        RsvgHandle *h = rsvg_handle_new_from_file(path, NULL);
        if (!h) continue;
        s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
        cairo_t *cr = cairo_create(s);
        RsvgRectangle vp = { 0, 0, size, size };
        rsvg_handle_render_document(h, cr, &vp, NULL);
        cairo_destroy(cr);
        g_object_unref(h);
    }
    Icon *i = calloc(1, sizeof *i);
    snprintf(i->name, sizeof i->name, "%s", name);
    i->size = size;
    i->s = s;
    i->next = icons;
    icons = i;
    return s;
}

static void draw_icon(cairo_t *cr, const char *name, double x, double y, int size, double a) {
    cairo_surface_t *s = icon(name, size);
    if (!s) return;
    cairo_set_source_surface(cr, s, x, y);
    cairo_paint_with_alpha(cr, a);
}

/* ---------------------------------------------------------------- hit areas (rebuilt every frame) */
enum { H_SECTION, H_ACCENT, H_ANIM, H_WALL, H_DOCK, H_MAG, H_TTHEME, H_TSIZE, H_TCURSOR, H_TBLINK, H_TOPAC, H_ABOUT, H_TERM,
       H_RES, H_RESTART, H_VOLUME, H_MUTE, H_SOUNDDEV, H_LAYOUT, H_REPEAT, H_POINTER, H_NATURAL, H_CLOCK24, H_DATE,
       H_NTP, H_ZONE, H_AUTOLOGIN, H_PASSWD, H_MON, H_DMODE, H_DRATE, H_MIRROR, H_DON, H_DMAIN, H_KEEP };
typedef struct { double x, y, w, h; int kind, val; } Hit;
static Hit hits[128];
static int nhits;
static int mx = -1, my = -1, pressed_hit = -1;

static int hit(double x, double y, double w, double h, int kind, int val) {
    if (nhits < 128) hits[nhits++] = (Hit){ x, y, w, h, kind, val };
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

static int hit_at(int x, int y) {
    for (int i = nhits - 1; i >= 0; i--)
        if (x >= hits[i].x && x < hits[i].x + hits[i].w && y >= hits[i].y && y < hits[i].y + hits[i].h) return i;
    return -1;
}

/* ---------------------------------------------------------------- state and animation */
static const struct { const char *name, *icon, *key; } SECTIONS[] = {
    { "Appearance", "preferences-desktop-theme", "appearance" },
    { "Wallpaper", "preferences-desktop-wallpaper", "wallpaper" },
    { "Display", "preferences-desktop-display", "display" },
    { "Dock", "preferences-desktop-dock", "dock" },
    { "Sound", "multimedia-volume-control", "sound" },
    { "Keyboard & Mouse", "preferences-desktop-keyboard", "keyboard" },
    { "Terminal", "utilities-terminal", "terminal" },
    { "Network", "preferences-system-network", "network" },
    { "Date & Time", "preferences-system-time", "datetime" },
    { "Users & Login", "system-users", "users" },
    { "About", "yadwos", "about" },
};
#define NSEC (int)(sizeof SECTIONS / sizeof *SECTIONS)
static int section;
static double sel_y = -1, content_t = 0, open_t = 0;
static double anim_val[16];       /* knobs and highlights that slide: per control */
static double hover_a[128];

static unsigned accent(void) { return ACCENTS[S.accent].rgb; }

/* a segmented control: options side by side, the selected one highlighted (the highlight slides) */
static void segmented(cairo_t *cr, double x, double y, double w, const char **opts, int n, int sel, int kind, int slot) {
    double h = 30, sw = w / n;
    rrect(cr, x, y, w, h, 8);
    col(cr, CARD2, 1);
    cairo_fill(cr);
    if (anim_val[slot] < 0) anim_val[slot] = sel;
    approach(&anim_val[slot], sel, 45);
    rrect(cr, x + 3 + anim_val[slot] * sw, y + 3, sw - 6, h - 6, 6);
    col(cr, accent(), 1);
    cairo_fill(cr);
    for (int i = 0; i < n; i++) {
        int hov = hit(x + i * sw, y, sw, h, kind, i);
        text(cr, opts[i], i == sel ? FONT_B : FONT, x + i * sw + sw / 2, y + h / 2, TXT, i == sel || hov ? 1 : 0.75, 1, 0);
    }
}

static void toggle(cairo_t *cr, double x, double y, int on, int kind, int slot) {
    double w = 44, h = 26;
    hit(x, y, w, h, kind, !on);
    if (anim_val[slot] < 0) anim_val[slot] = on;
    approach(&anim_val[slot], on, 50);
    double t = anim_val[slot];
    rrect(cr, x, y, w, h, h / 2);
    unsigned off = 0x3a424c, onc = accent();
    double r = (((off >> 16) & 255) * (1 - t) + ((onc >> 16) & 255) * t) / 255,
           g = (((off >> 8) & 255) * (1 - t) + ((onc >> 8) & 255) * t) / 255,
           b = ((off & 255) * (1 - t) + (onc & 255) * t) / 255;
    cairo_set_source_rgb(cr, r, g, b);
    cairo_fill(cr);
    cairo_arc(cr, x + h / 2 + t * (w - h), y + h / 2, h / 2 - 3, 0, 2 * M_PI);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.25);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill(cr);
}

static void row_label(cairo_t *cr, double x, double y, const char *title, const char *sub) {
    text(cr, title, FONT, x, sub ? y - 8 : y, TXT, 1, 0, 0);
    if (sub) text(cr, sub, FONT_S, x, y + 9, TXT2, 1, 0, 230);
}

static void card(cairo_t *cr, double x, double y, double w, double h) {
    rrect(cr, x, y, w, h, 12);
    col(cr, CARD, 1);
    cairo_fill(cr);
}

/* ---------------------------------------------------------------- sections */
static void sec_appearance(cairo_t *cr, double x, double y, double w) {
    card(cr, x, y, w, 70);
    row_label(cr, x + 18, y + 35, "Accent color", "Menus, the launcher, switches and highlights");
    for (int i = 0; i < NACC; i++) {
        double cx = x + w - 30 - (NACC - 1 - i) * 34, cy = y + 35;
        int hov = hit(cx - 14, cy - 14, 28, 28, H_ACCENT, i);
        approach(&hover_a[i], hov ? 1 : 0, 60);
        double r = 11 + 2 * hover_a[i];
        if (i == S.accent) {
            cairo_arc(cr, cx, cy, r + 4, 0, 2 * M_PI);
            col(cr, ACCENTS[i].rgb, 0.45);
            cairo_set_line_width(cr, 2.5);
            cairo_stroke(cr);
        }
        cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
        col(cr, ACCENTS[i].rgb, 1);
        cairo_fill(cr);
    }
    card(cr, x, y + 86, w, 70);
    row_label(cr, x + 18, y + 121, "Animations", "Opening, closing, minimizing, the dock and menus");
    static const char *o[] = { "Normal", "Fast", "Off" };
    segmented(cr, x + w - 18 - 240, y + 106, 240, o, 3, S.anim, H_ANIM, 0);
    text(cr, "Changes apply at once.", FONT_S, x + 4, y + 180, TXT2, 1, 0, 0);
}

static void sec_wallpaper(cairo_t *cr, double x, double y, double w) {
    static cairo_surface_t *thumb[NWALL];
    double tw = (w - 2 * 16) / 3, th = tw * 0.62;
    for (int i = 0; i < NWALL; i++) {
        double tx = x + (i % 3) * (tw + 16), ty = y + (i / 3) * (th + 44);
        if (!thumb[i]) {
            thumb[i] = cairo_image_surface_create(CAIRO_FORMAT_RGB24, (int)tw, (int)th);
            cairo_t *c = cairo_create(thumb[i]);
            wall_draw(c, (int)tw, (int)th, i);
            cairo_destroy(c);
        }
        int hov = hit(tx, ty, tw, th + 26, H_WALL, i);
        approach(&hover_a[20 + i], hov ? 1 : 0, 70);
        double lift = 3 * hover_a[20 + i];
        cairo_save(cr);
        rrect(cr, tx, ty - lift, tw, th, 10);
        cairo_clip(cr);
        cairo_set_source_surface(cr, thumb[i], tx, ty - lift);
        cairo_paint(cr);
        cairo_restore(cr);
        rrect(cr, tx - 0.5, ty - lift - 0.5, tw + 1, th + 1, 10.5);
        if (i == S.wall) {
            col(cr, accent(), 1);
            cairo_set_line_width(cr, 3);
        } else {
            cairo_set_source_rgba(cr, 1, 1, 1, 0.12 + 0.2 * hover_a[20 + i]);
            cairo_set_line_width(cr, 1);
        }
        cairo_stroke(cr);
        text(cr, WALL[i].name, i == S.wall ? FONT_B : FONT, tx + tw / 2, ty + th + 16, TXT, i == S.wall ? 1 : 0.8, 1, 0);
    }
}

static void sec_dock(cairo_t *cr, double x, double y, double w) {
    /* a live preview of the dock at the chosen size */
    double ph = 120;
    cairo_save(cr);
    rrect(cr, x, y, w, ph, 12);
    cairo_clip(cr);
    static cairo_surface_t *bg;
    static int bg_wall = -1;
    if (bg && bg_wall != S.wall) { cairo_surface_destroy(bg); bg = NULL; }
    if (!bg) {
        bg_wall = S.wall;
        bg = cairo_image_surface_create(CAIRO_FORMAT_RGB24, (int)w, 400);
        cairo_t *c = cairo_create(bg);
        wall_draw(c, (int)w, 400, S.wall);
        cairo_destroy(c);
    }
    cairo_set_source_surface(cr, bg, x, y - 260);
    cairo_paint(cr);
    if (anim_val[3] < 0) anim_val[3] = DOCK_SIZES[S.dock];
    approach(&anim_val[3], DOCK_SIZES[S.dock], 50);
    double is = anim_val[3] * 0.8, pad = 6, gap = 7;
    static const char *ic[] = { "system-file-manager", "utilities-terminal", "web-browser", "yadw-matrix", "yadw-snake", "preferences-system", "yadwos" };
    int n = 7;
    double dw = n * is + (n - 1) * gap + 2 * pad, dx = x + (w - dw) / 2, dy = y + ph - is - 2 * pad - 10;
    rrect(cr, dx, dy, dw, is + 2 * pad, 14);
    cairo_set_source_rgba(cr, 0.1, 0.12, 0.15, 0.6);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.15);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    for (int i = 0; i < n; i++) {
        cairo_surface_t *s = icon(ic[i], 96);
        if (!s) continue;
        double big = (S.magnify && i == 3) ? 1.35 : 1;
        double sz = is * big, ix = dx + pad + i * (is + gap) - (sz - is) / 2, iy = dy + pad - (sz - is);
        cairo_save(cr);
        cairo_translate(cr, ix, iy);
        cairo_scale(cr, sz / 96, sz / 96);
        cairo_set_source_surface(cr, s, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
    }
    cairo_restore(cr);
    card(cr, x, y + ph + 16, w, 70);
    row_label(cr, x + 18, y + ph + 51, "Icon size", NULL);
    static const char *o[] = { "Small", "Medium", "Large" };
    segmented(cr, x + w - 18 - 260, y + ph + 36, 260, o, 3, S.dock, H_DOCK, 1);
    card(cr, x, y + ph + 102, w, 70);
    row_label(cr, x + 18, y + ph + 137, "Magnification", "Icons grow under the pointer");
    toggle(cr, x + w - 18 - 44, y + ph + 124, S.magnify, H_MAG, 2);
}

static void sec_terminal(cairo_t *cr, double x, double y, double w) {
    double cw = (w - 4 * 12) / NTT, chh = 74;
    for (int i = 0; i < NTT; i++) {
        double tx = x + i * (cw + 12);
        int hov = hit(tx, y, cw, chh + 24, H_TTHEME, i);
        approach(&hover_a[30 + i], hov ? 1 : 0, 70);
        rrect(cr, tx, y, cw, chh, 9);
        col(cr, TTHEMES[i].bg, 1);
        cairo_fill_preserve(cr);
        if (i == S.ttheme) { col(cr, accent(), 1); cairo_set_line_width(cr, 3); }
        else { cairo_set_source_rgba(cr, 1, 1, 1, 0.12 + 0.25 * hover_a[30 + i]); cairo_set_line_width(cr, 1); }
        cairo_stroke(cr);
        text(cr, "$ ls", "Noto Sans Mono 8", tx + 9, y + 16, TTHEMES[i].fg, 1, 0, 0);
        cairo_rectangle(cr, tx + 9, y + 30, cw * 0.35, 5);
        col(cr, TTHEMES[i].c1, 1);
        cairo_fill(cr);
        cairo_rectangle(cr, tx + 9 + cw * 0.4, y + 30, cw * 0.3, 5);
        col(cr, TTHEMES[i].c2, 1);
        cairo_fill(cr);
        cairo_rectangle(cr, tx + 9, y + 42, cw * 0.55, 5);
        col(cr, TTHEMES[i].fg, 0.6);
        cairo_fill(cr);
        cairo_rectangle(cr, tx + 9, y + 54, 7, 11);
        col(cr, TTHEMES[i].c3, 1);
        cairo_fill(cr);
        text(cr, TTHEMES[i].name, i == S.ttheme ? FONT_B : FONT, tx + cw / 2, y + chh + 14, TXT, i == S.ttheme ? 1 : 0.8, 1, 0);
    }
    double ry = y + chh + 36;
    card(cr, x, ry, w, 4 * 52 + 8);
    /* text size: a stepper */
    row_label(cr, x + 18, ry + 30, "Text size", NULL);
    char sz[16];
    snprintf(sz, sizeof sz, "%d", S.tsize);
    double sx = x + w - 18 - 120;
    for (int k = 0; k < 2; k++) {
        double bx = sx + k * 84;
        int hov = hit(bx, ry + 15, 36, 30, H_TSIZE, k ? 1 : -1);
        rrect(cr, bx, ry + 15, 36, 30, 8);
        col(cr, hov ? 0x3a424c : CARD2, 1);
        cairo_fill(cr);
        text(cr, k ? "+" : "\xe2\x88\x92", FONT_T, bx + 18, ry + 29, TXT, 1, 1, 0);
    }
    text(cr, sz, FONT_B, sx + 60, ry + 30, TXT, 1, 1, 0);
    static const char *cur[] = { "Block", "Underline", "Bar" };
    row_label(cr, x + 18, ry + 82, "Cursor", NULL);
    segmented(cr, x + w - 18 - 260, ry + 67, 260, cur, 3, S.tcursor, H_TCURSOR, 4);
    row_label(cr, x + 18, ry + 134, "Blinking cursor", NULL);
    toggle(cr, x + w - 18 - 44, ry + 121, S.tblink, H_TBLINK, 5);
    static const char *op[] = { "Solid", "95%", "90%", "85%" };
    row_label(cr, x + 18, ry + 186, "Background", "See-through: for new terminal windows");
    segmented(cr, x + w - 18 - 260, ry + 171, 260, op, 4, S.topacity, H_TOPAC, 6);
    for (int k = 1; k < 4; k++) {
        cairo_rectangle(cr, x + 18, ry + k * 52 + 4, w - 36, 1);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.06);
        cairo_fill(cr);
    }
    int hov = hit(x, ry + 4 * 52 + 22, 200, 30, H_TERM, 0);
    rrect(cr, x, ry + 4 * 52 + 22, 170, 30, 8);
    col(cr, hov ? 0x3a424c : CARD2, 1);
    cairo_fill(cr);
    text(cr, "Open a Terminal", FONT, x + 85, ry + 4 * 52 + 37, TXT, 1, 1, 0);
}

static int file_has(const char *cmd) { return system(cmd) == 0; }

static void sec_network(cairo_t *cr, double x, double y, double w) {
    static char lines[16][128];
    static int nl = -1, wifi = 0, rtw = 0;
    if (nl < 0) {
        nl = 0;
        struct ifaddrs *ifa = NULL, *i;
        if (!getifaddrs(&ifa)) {
            for (i = ifa; i && nl < 12; i = i->ifa_next) {
                if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || (i->ifa_flags & IFF_LOOPBACK)) continue;
                char ip[64];
                inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, ip, sizeof ip);
                snprintf(lines[nl++], sizeof lines[0], "%s\t%s", i->ifa_name, ip);
                if (!strncmp(i->ifa_name, "wlan", 4)) wifi = 1;
            }
            for (i = ifa; i; i = i->ifa_next) if (!strncmp(i->ifa_name, "wlan", 4)) wifi = 1;
            freeifaddrs(ifa);
        }
        rtw = file_has("kldstat -q -n if_rtw89 2>/dev/null");
    }
    double h = 52 + (nl ? nl : 1) * 34;
    card(cr, x, y, w, h);
    text(cr, "Connections", FONT_B, x + 18, y + 26, TXT, 1, 0, 0);
    if (!nl) text(cr, "Not connected", FONT, x + 18, y + 60, TXT2, 1, 0, 0);
    for (int k = 0; k < nl; k++) {
        char name[64];
        snprintf(name, sizeof name, "%.*s", (int)strcspn(lines[k], "\t"), lines[k]);
        const char *ip = strchr(lines[k], '\t') + 1;
        double ly = y + 60 + k * 34;
        cairo_arc(cr, x + 24, ly, 5, 0, 2 * M_PI);
        cairo_set_source_rgb(cr, 0.3, 0.85, 0.5);
        cairo_fill(cr);
        text(cr, strncmp(name, "wlan", 4) ? "Ethernet" : "Wi-Fi", FONT, x + 40, ly, TXT, 1, 0, 0);
        text(cr, name, FONT_S, x + 140, ly, TXT2, 1, 0, 0);
        text(cr, ip, FONT_B, x + w - 18, ly, TXT, 1, 2, 0);
    }
    double y2 = y + h + 16;
    card(cr, x, y2, w, 92);
    text(cr, "Wi-Fi", FONT_B, x + 18, y2 + 26, TXT, 1, 0, 0);
    text(cr, rtw ? "Realtek driver (rtw89) loaded" : "Realtek driver (rtw89) installed, loads when a card is found",
         FONT, x + 18, y2 + 52, TXT2, 1, 0, w - 36);
    text(cr, wifi ? "A Wi-Fi card is present" : "No Wi-Fi card here (a virtual machine has none)", FONT, x + 18, y2 + 74,
         TXT2, 1, 0, w - 36);
}

static void sec_about(cairo_t *cr, double x, double y, double w) {
    static char kern[96], mem[32], cpu[128];
    if (!kern[0]) {
        struct utsname u;
        uname(&u);
        snprintf(kern, sizeof kern, "%s %s", u.sysname, u.release);
        long pages = sysconf(_SC_PHYS_PAGES), psz = sysconf(_SC_PAGESIZE);
        snprintf(mem, sizeof mem, "%.1f GB", pages > 0 ? pages * (double)psz / (1 << 30) : 0.0);
        FILE *p = popen("sysctl -n hw.model 2>/dev/null", "r");
        if (p) { if (!fgets(cpu, sizeof cpu, p)) cpu[0] = 0; pclose(p); }
        cpu[strcspn(cpu, "\n")] = 0;
        if (!cpu[0]) snprintf(cpu, sizeof cpu, "unknown");
    }
    draw_icon(cr, "yadwos", x + (w - 112) / 2, y + 6, 112, 1);
    text(cr, "yadwOS", "Noto Sans Bold 22", x + w / 2, y + 144, TXT, 1, 1, 0);
    text(cr, "Version 1.0", FONT, x + w / 2, y + 170, TXT2, 1, 1, 0);
    card(cr, x, y + 192, w, 4 * 34 + 12);
    const char *k[] = { "Kernel", "Processor", "Memory", "Desktop" }, *v[] = { kern, cpu, mem, "yadwde" };
    for (int i = 0; i < 4; i++) {
        double ly = y + 192 + 23 + i * 34;
        text(cr, k[i], FONT, x + 18, ly, TXT2, 1, 0, 0);
        text(cr, v[i], FONT_B, x + w - 18, ly, TXT, 1, 2, (int)w - 160);
    }
    int hov = hit(x + w / 2 - 70, y + 350, 140, 30, H_ABOUT, 0);
    rrect(cr, x + w / 2 - 70, y + 350, 140, 30, 8);
    col(cr, accent(), hov ? 1 : 0.85);
    cairo_fill(cr);
    text(cr, "More Info...", FONT_B, x + w / 2, y + 365, 0xffffff, 1, 1, 0);
}

/* ---------------------------------------------------------------- running things */
static void spawn_argv(char *const argv[]) {
    pid_t p = fork();
    if (p == 0) {
        setsid();
        if (fork() == 0) { execvp(argv[0], argv); _exit(127); }
        _exit(0);
    }
    if (p > 0) waitpid(p, NULL, 0);
}

/* runs a program and waits; returns its exit status (0 = it worked) */
static int run_quiet(const char *prog, ...) {
    char *argv[12];
    int n = 0;
    va_list ap;
    va_start(ap, prog);
    argv[n++] = (char *)prog;
    for (char *a; n < 11 && (a = va_arg(ap, char *));) argv[n++] = a;
    va_end(ap);
    argv[n] = NULL;
    pid_t p = fork();
    if (p == 0) {
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        execvp(prog, argv);
        _exit(127);
    }
    int st = 1;
    if (p > 0) waitpid(p, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

/* the first line a command prints */
static void read_cmd(const char *cmd, char *out, size_t n) {
    out[0] = 0;
    FILE *p = popen(cmd, "r");
    if (!p) return;
    if (!fgets(out, (int)n, p)) out[0] = 0;
    pclose(p);
    out[strcspn(out, "\n")] = 0;
}

/* a short message at the bottom of the window that fades out */
static char toast_msg[160];
static double toast_t0 = -1e9;
static int toast_bad;
static void toast(const char *m, int bad) {
    snprintf(toast_msg, sizeof toast_msg, "%s", m);
    toast_t0 = now_ms();
    toast_bad = bad;
}
static void draw_toast(cairo_t *cr) {
    double age = now_ms() - toast_t0;
    if (age > 3200 || !toast_msg[0]) return;
    animating = 1;
    double a = age < 200 ? age / 200 : age > 2700 ? (3200 - age) / 500 : 1;
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string(FONT);
    pango_layout_set_font_description(l, fd);
    pango_layout_set_text(l, toast_msg, -1);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    double w = tw + 40, x = SIDE + (W - SIDE - w) / 2, y = H - 52 + (1 - a) * 8;
    rrect(cr, x, y, w, 34, 17);
    col(cr, toast_bad ? 0x8a2f35 : 0x2f3740, 0.96 * a);
    cairo_fill(cr);
    cairo_move_to(cr, x + 20, y + 17 - th / 2.0);
    col(cr, TXT, a);
    pango_cairo_show_layout(cr, l);
    pango_font_description_free(fd);
    g_object_unref(l);
    cairo_new_path(cr);
}

/* system changes go through yadw-admin as root (doas lets the wheel group run it without a password) */
static int admin(const char *what, const char *value, const char *ok_msg) {
    int r = run_quiet("doas", "-n", "/usr/local/libexec/yadw-admin", what, value, NULL);
    if (r == 0) toast(ok_msg, 0);
    else toast("That needs an administrator: your account isn't in the wheel group", 1);
    return r == 0;
}

/* a list of choices, one per row, with a check mark on the chosen one */
static double list_rows(cairo_t *cr, double x, double y, double w, const char **labels, const char **subs, int n,
                        int sel, int kind, int hover_base) {
    double rh = 32;
    card(cr, x, y, w, n * rh + 8);
    for (int i = 0; i < n; i++) {
        double ry = y + 4 + i * rh;
        int hov = hit(x, ry, w, rh, kind, i);
        approach(&hover_a[hover_base + i], hov ? 1 : 0, 50);
        if (hover_a[hover_base + i] > 0.01) {
            rrect(cr, x + 4, ry, w - 8, rh, 7);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.05 * hover_a[hover_base + i]);
            cairo_fill(cr);
        }
        text(cr, labels[i], i == sel ? FONT_B : FONT, x + 18, ry + rh / 2, TXT, 1, 0, 0);
        if (subs && subs[i]) text(cr, subs[i], FONT_S, x + w - 46, ry + rh / 2, TXT2, 1, 2, 0);
        if (i == sel) {
            cairo_move_to(cr, x + w - 30, ry + rh / 2);
            cairo_line_to(cr, x + w - 25, ry + rh / 2 + 5);
            cairo_line_to(cr, x + w - 16, ry + rh / 2 - 6);
            col(cr, accent(), 1);
            cairo_set_line_width(cr, 2.5);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            cairo_stroke(cr);
        }
    }
    return y + n * rh + 8;
}

/* ---------------------------------------------------------------- Display
 * The screens come from xrandr: each output with its modes and refresh rates. Changes go to xrandr at once,
 * a 15 second "Keep this?" puts the old setup back if the screen went dark, and what's kept is saved to
 * ~/.config/yadwde/displays, which yadwde runs when you log in. With the plain EFI/VESA framebuffer there is
 * one fixed mode: then the size is set in loader.conf for the next start, as before. */
static const char *EFI_SIZES[] = { "1280x720", "1280x800", "1366x768", "1440x900", "1600x900", "1920x1080", "2560x1440" };
#define NEFI (int)(sizeof EFI_SIZES / sizeof *EFI_SIZES)
static int res_pending = -1;
static char efi_cur[24];

typedef struct { int w, h, nr; char rate[8][10]; } Mode;
typedef struct {
    char name[24];
    int on, primary, x, y, w, h, nm, mode, rate;   /* mode, rate: indexes; -1 when off */
    Mode m[16];
} Out;
static Out outs[6], saved_outs[6];
static int nout = -1, dsel, mirror, saved_mirror, n_saved;
static double keep_t0 = -1;                      /* when the "Keep this?" countdown started */
static int drag_out = -1;                        /* a screen being dragged in the arrangement */
static double drag_dx, drag_dy, drag_px, drag_py, arr_scale, arr_x0, arr_y0;
static int arr_minx, arr_miny;

static int out_w(const Out *o) { return o->mode >= 0 ? o->m[o->mode].w : o->w; }
static int out_h(const Out *o) { return o->mode >= 0 ? o->m[o->mode].h : o->h; }

static void load_display(void) {
    if (nout >= 0) return;
    nout = 0;
    FILE *p = popen("xrandr -q 2>/dev/null", "r");
    char line[512];
    Out *o = NULL;
    while (p && fgets(line, sizeof line, p)) {
        if (line[0] != ' ' && line[0] != '\t') {
            o = NULL;
            char name[24], state[24];
            if (sscanf(line, "%23s %23s", name, state) != 2 || strcmp(state, "connected") || nout >= 6) continue;
            o = &outs[nout++];
            memset(o, 0, sizeof *o);
            snprintf(o->name, sizeof o->name, "%s", name);
            o->primary = strstr(line, " primary ") != NULL;
            o->mode = o->rate = -1;
            char *g = line + strlen(name) + 10;
            for (char *t = strtok(g, " "); t; t = strtok(NULL, " "))
                if (sscanf(t, "%dx%d+%d+%d", &o->w, &o->h, &o->x, &o->y) == 4) { o->on = 1; break; }
            continue;
        }
        if (!o) continue;
        int w, h;
        char res[32];
        if (sscanf(line, " %31s", res) != 1 || sscanf(res, "%dx%d", &w, &h) != 2 || strchr(res, 'i') || o->nm >= 16) continue;
        Mode *m = NULL;
        for (int i = 0; i < o->nm; i++) if (o->m[i].w == w && o->m[i].h == h) m = &o->m[i];
        if (!m) { m = &o->m[o->nm++]; memset(m, 0, sizeof *m); m->w = w; m->h = h; }
        char *t = strstr(line, res) + strlen(res);
        for (t = strtok(t, " \n"); t; t = strtok(NULL, " \n")) {
            if (!strcmp(t, "+") || !strcmp(t, "*") || !strcmp(t, "*+")) {
                if (strchr(t, '*') && m->nr) { o->mode = (int)(m - o->m); o->rate = m->nr - 1; }
                continue;
            }
            if (!isdigit((unsigned char)t[0]) || m->nr >= 8) continue;
            int cur = strchr(t, '*') != NULL;
            t[strspn(t, "0123456789.")] = 0;
            int dup = 0;
            for (int i = 0; i < m->nr; i++) dup |= !strcmp(m->rate[i], t);
            if (dup) continue;
            snprintf(m->rate[m->nr], sizeof m->rate[0], "%s", t);
            if (cur && o->on) { o->mode = (int)(m - o->m); o->rate = m->nr; }
            m->nr++;
        }
    }
    if (p) pclose(p);
    int prim = 0;
    for (int i = 0; i < nout; i++) if (outs[i].primary) prim = 1;
    for (int i = 0; i < nout && !prim; i++) if (outs[i].on) { outs[i].primary = 1; prim = 1; }
    if (dsel >= nout) dsel = 0;
    /* all on screens at the same place: mirrored */
    int non = 0, same = 1;
    for (int i = 0; i < nout; i++)
        if (outs[i].on) { if (non++ && (outs[i].x != outs[0].x || outs[i].y != outs[0].y)) same = 0; }
    mirror = non > 1 && same;
    read_cmd("sysrc -n -f /boot/loader.conf efi_max_resolution 2>/dev/null", efi_cur, sizeof efi_cur);
}

/* the driver can change modes: more than one mode, or more than one screen */
static int can_switch(void) { return nout > 1 || (nout == 1 && (outs[0].nm > 1 || outs[0].m[0].nr > 1)); }

/* the xrandr arguments for the setup in outs[] */
static int display_args(char *argv[], int max, char store[][40]) {
    int n = 0, ns = 0;
    argv[n++] = (char *)"xrandr";
    for (int i = 0; i < nout && n < max - 10; i++) {
        Out *o = &outs[i];
        argv[n++] = (char *)"--output";
        argv[n++] = o->name;
        if (!o->on || o->mode < 0) { argv[n++] = (char *)"--off"; continue; }
        snprintf(store[ns], 40, "%dx%d", o->m[o->mode].w, o->m[o->mode].h);
        argv[n++] = (char *)"--mode"; argv[n++] = store[ns++];
        if (o->rate >= 0 && o->rate < o->m[o->mode].nr && atof(o->m[o->mode].rate[o->rate]) > 0) {
            argv[n++] = (char *)"--rate"; argv[n++] = o->m[o->mode].rate[o->rate];
        }
        snprintf(store[ns], 40, "%dx%d", mirror ? 0 : o->x, mirror ? 0 : o->y);
        argv[n++] = (char *)"--pos"; argv[n++] = store[ns++];
        if (o->primary) argv[n++] = (char *)"--primary";
    }
    argv[n] = NULL;
    return n;
}

static int run_argv(char *const argv[]) {
    pid_t p = fork();
    if (p == 0) {
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        execvp(argv[0], argv);
        _exit(127);
    }
    int st = 1;
    if (p > 0) waitpid(p, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

static void save_displays(void) {
    char *argv[80], store[24][40], path[512];
    display_args(argv, 80, store);
    cfg_path(path, sizeof path, ".config/yadwde", "displays");
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "# the screens, as Settings > Display left them; yadwde runs this when you log in\n");
    for (int i = 0; argv[i]; i++) fprintf(f, "%s'%s'", i ? " " : "", argv[i]);
    fprintf(f, "\n");
    fclose(f);
}

/* no gaps and no overlaps: the arrangement starts at 0,0 */
static void normalize_positions(void) {
    int mx = 1 << 30, my = 1 << 30;
    for (int i = 0; i < nout; i++) if (outs[i].on) { if (outs[i].x < mx) mx = outs[i].x; if (outs[i].y < my) my = outs[i].y; }
    if (mx == 1 << 30) return;
    for (int i = 0; i < nout; i++) if (outs[i].on) { outs[i].x -= mx; outs[i].y -= my; }
}

/* screens that were side by side stay side by side when one changes size */
static void reflow(int changed, int oldw, int oldh) {
    Out *c = &outs[changed];
    for (int i = 0; i < nout; i++) {
        Out *o = &outs[i];
        if (i == changed || !o->on) continue;
        if (o->x >= c->x + oldw) o->x += out_w(c) - oldw;
        if (o->y >= c->y + oldh) o->y += out_h(c) - oldh;
    }
}

/* try the setup in outs[]: ask() = with the "Keep this?" countdown */
static void apply_display(int ask) {
    char *argv[80], store[24][40];
    if (!ask || keep_t0 < 0) { memcpy(saved_outs, outs, sizeof outs); saved_mirror = mirror; n_saved = nout; }
    normalize_positions();
    display_args(argv, 80, store);
    if (run_argv(argv) != 0) {
        toast("The screen didn't accept that setting", 1);
        memcpy(outs, saved_outs, sizeof outs);
        mirror = saved_mirror;
        keep_t0 = -1;
        return;
    }
    if (ask) keep_t0 = now_ms();
    else { keep_t0 = -1; save_displays(); toast("Display arrangement saved", 0); }
}

/* the snapshot before the change: put it back */
static void revert_display(void) {
    char *argv[80], store[24][40];
    memcpy(outs, saved_outs, sizeof outs);
    mirror = saved_mirror;
    nout = n_saved;
    display_args(argv, 80, store);
    run_argv(argv);
    keep_t0 = -1;
    toast("Went back to the previous setting", 0);
}

static void keep_display(void) {
    keep_t0 = -1;
    save_displays();
    toast("Display setting saved", 0);
}

static void set_mode(int i) {
    Out *o = &outs[dsel];
    if (i < 0 || i >= o->nm || (i == o->mode && o->on)) return;
    if (keep_t0 < 0) { memcpy(saved_outs, outs, sizeof outs); saved_mirror = mirror; n_saved = nout; }
    int ow_ = out_w(o), oh_ = out_h(o);
    double want = o->mode >= 0 && o->rate >= 0 ? atof(o->m[o->mode].rate[o->rate]) : 60;
    o->mode = i;
    o->rate = 0;                                     /* the closest rate to the one before */
    for (int r = 0; r < o->m[i].nr; r++)
        if (fabs(atof(o->m[i].rate[r]) - want) < fabs(atof(o->m[i].rate[o->rate]) - want)) o->rate = r;
    if (mirror)                                      /* mirrored screens all take the size, where they can */
        for (int k = 0; k < nout; k++)
            for (int j = 0; k != dsel && outs[k].on && j < outs[k].nm; j++)
                if (outs[k].m[j].w == o->m[i].w && outs[k].m[j].h == o->m[i].h) { outs[k].mode = j; outs[k].rate = 0; }
    reflow(dsel, ow_, oh_);
    apply_display(1);
}

static void set_rate(int r) {
    Out *o = &outs[dsel];
    if (o->mode < 0 || r == o->rate) return;
    if (keep_t0 < 0) { memcpy(saved_outs, outs, sizeof outs); saved_mirror = mirror; n_saved = nout; }
    o->rate = r;
    apply_display(1);
}

static void set_on(int on) {
    Out *o = &outs[dsel];
    int non = 0;
    for (int i = 0; i < nout; i++) non += outs[i].on;
    if (!on && non <= 1) { toast("At least one screen has to stay on", 1); return; }
    if (keep_t0 < 0) { memcpy(saved_outs, outs, sizeof outs); saved_mirror = mirror; n_saved = nout; }
    o->on = on;
    if (on) {
        if (o->mode < 0) { o->mode = 0; o->rate = 0; }
        int right = 0;                               /* a screen that comes on goes to the right of the others */
        for (int i = 0; i < nout; i++) if (i != dsel && outs[i].on && outs[i].x + out_w(&outs[i]) > right) right = outs[i].x + out_w(&outs[i]);
        o->x = right; o->y = 0;
    } else if (o->primary) {
        o->primary = 0;
        for (int i = 0; i < nout; i++) if (outs[i].on) { outs[i].primary = 1; break; }
    }
    apply_display(1);
}

static void set_main(void) {
    if (!outs[dsel].on || outs[dsel].primary) return;
    for (int i = 0; i < nout; i++) outs[i].primary = i == dsel;
    apply_display(0);
}

static void set_mirror(int m) {
    if (m == mirror) return;
    if (keep_t0 < 0) { memcpy(saved_outs, outs, sizeof outs); saved_mirror = mirror; n_saved = nout; }
    mirror = m;
    if (m) {                                         /* the biggest size every screen has */
        Out *a = &outs[dsel];
        for (int i = 0; i < a->nm; i++) {
            int all = 1;
            for (int k = 0; k < nout; k++) {
                if (!outs[k].on) continue;
                int has = 0;
                for (int j = 0; j < outs[k].nm; j++) has |= outs[k].m[j].w == a->m[i].w && outs[k].m[j].h == a->m[i].h;
                all &= has;
            }
            if (!all) continue;
            for (int k = 0; k < nout; k++)
                for (int j = 0; outs[k].on && j < outs[k].nm; j++)
                    if (outs[k].m[j].w == a->m[i].w && outs[k].m[j].h == a->m[i].h) { outs[k].mode = j; outs[k].rate = 0; }
            break;
        }
    } else {                                         /* side by side, left to right */
        int x = 0;
        for (int k = 0; k < nout; k++) if (outs[k].on) { outs[k].x = x; outs[k].y = 0; x += out_w(&outs[k]); }
    }
    apply_display(1);
}

/* a dropped screen goes next to the closest edge of another one, so there are no gaps */
static void drop_screen(int i, double nx, double ny) {
    Out *d = &outs[i];
    int bw = out_w(d), bh = out_h(d);
    double best = 1e18;
    int bx = (int)nx, by = (int)ny, any = 0;
    for (int k = 0; k < nout; k++) {
        if (k == i || !outs[k].on) continue;
        Out *o = &outs[k];
        int ow_ = out_w(o), oh_ = out_h(o);
        int cand[4][2] = {
            { o->x - bw, (int)ny }, { o->x + ow_, (int)ny }, { (int)nx, o->y - bh }, { (int)nx, o->y + oh_ } };
        for (int c = 0; c < 4; c++) {
            int cx = cand[c][0], cy = cand[c][1];
            /* keep them touching along the edge, and line up edges that are close */
            if (c < 2) { if (cy > o->y + oh_ - 40) cy = o->y + oh_ - 40; if (cy + bh < o->y + 40) cy = o->y + 40 - bh;
                         if (abs(cy - o->y) < 80) cy = o->y; if (abs(cy + bh - o->y - oh_) < 80) cy = o->y + oh_ - bh; }
            else { if (cx > o->x + ow_ - 40) cx = o->x + ow_ - 40; if (cx + bw < o->x + 40) cx = o->x + 40 - bw;
                   if (abs(cx - o->x) < 80) cx = o->x; if (abs(cx + bw - o->x - ow_) < 80) cx = o->x + ow_ - bw; }
            int overlap = 0;
            for (int j = 0; j < nout; j++) {
                if (j == i || !outs[j].on) continue;
                Out *q = &outs[j];
                if (cx < q->x + out_w(q) && cx + bw > q->x && cy < q->y + out_h(q) && cy + bh > q->y) overlap = 1;
            }
            if (overlap) continue;
            double dd = (cx - nx) * (cx - nx) + (cy - ny) * (cy - ny);
            if (dd < best) { best = dd; bx = cx; by = cy; any = 1; }
        }
    }
    if (!any) return;
    if (bx == d->x && by == d->y) return;
    d->x = bx;
    d->y = by;
    apply_display(0);
}

static void activate_res(int i) {
    if (admin("resolution", EFI_SIZES[i], "Takes effect when you restart")) {
        snprintf(efi_cur, sizeof efi_cur, "%s", EFI_SIZES[i]);
        res_pending = i;
    }
}

static void button(cairo_t *cr, double x, double y, double w, const char *label, int primary, int kind, int val) {
    int hov = hit(x, y, w, 28, kind, val);
    rrect(cr, x, y, w, 28, 8);
    if (primary) col(cr, accent(), hov ? 1 : 0.88);
    else col(cr, CARD2, hov ? 1 : 0.8);
    cairo_fill(cr);
    text(cr, label, FONT_B, x + w / 2, y + 14, 0xffffff, 1, 1, 0);
}

static void sec_display_efi(cairo_t *cr, double x, double y, double w) {
    char now[64];
    snprintf(now, sizeof now, "%d \xc3\x97 %d", DisplayWidth(dpy, scr), DisplayHeight(dpy, scr));
    card(cr, x, y, w, 62);
    draw_icon(cr, "preferences-desktop-display", x + 14, y + 11, 40, 1);
    text(cr, "Built-in display", FONT_B, x + 66, y + 22, TXT, 1, 0, 0);
    text(cr, now, FONT, x + 66, y + 42, TXT2, 1, 0, 0);
    text(cr, "Resolution", FONT_B, x + 4, y + 86, TXT, 1, 0, 0);
    const char *labels[NEFI], *subs[NEFI];
    int sel = -1;
    for (int i = 0; i < NEFI; i++) {
        labels[i] = EFI_SIZES[i];
        subs[i] = NULL;
        if (!strcmp(efi_cur, EFI_SIZES[i])) sel = i;
    }
    double yy = list_rows(cr, x, y + 102, w, labels, subs, NEFI, sel, H_RES, 80);
    text(cr, "This graphics driver sets the size when the computer starts.", FONT_S, x + 4, yy + 16, TXT2, 1, 0, 0);
    text(cr, "Refresh rate, more screens and mirroring come with the GPU driver.", FONT_S, x + 4, yy + 34, TXT2, 1, 0, 0);
    if (res_pending >= 0) button(cr, x + w - 130, yy + 4, 130, "Restart Now", 1, H_RESTART, 0);
}

/* a short name for an output: eDP/LVDS are the laptop's own screen */
static void out_label(const Out *o, char *b, size_t n) {
    if (!strncasecmp(o->name, "eDP", 3) || !strncasecmp(o->name, "LVDS", 4) || !strncasecmp(o->name, "DSI", 3))
        snprintf(b, n, "Built-in Display");
    else if (!strncasecmp(o->name, "HDMI", 4)) snprintf(b, n, "HDMI Display");
    else if (!strncasecmp(o->name, "DP", 2) || !strncasecmp(o->name, "DisplayPort", 11)) snprintf(b, n, "DisplayPort Display");
    else if (!strncasecmp(o->name, "VGA", 3)) snprintf(b, n, "VGA Display");
    else snprintf(b, n, "%s", o->name);
}

static void sec_display(cairo_t *cr, double x, double y, double w) {
    load_display();
    if (!can_switch()) { sec_display_efi(cr, x, y, w); return; }
    Out *o = &outs[dsel];
    char lb[64];
    if (nout > 1) {
        /* the arrangement: the screens to scale, dragged around with the mouse */
        double ch = 150;
        card(cr, x, y, w, ch);
        int minx = 1 << 30, miny = 1 << 30, maxx = -(1 << 30), maxy = -(1 << 30);
        for (int i = 0; i < nout; i++) {
            Out *q = &outs[i];
            int qx = q->on ? q->x : maxx, qy = q->on ? q->y : 0;
            if (!q->on) continue;
            if (qx < minx) minx = qx;
            if (qy < miny) miny = qy;
            if (qx + out_w(q) > maxx) maxx = qx + out_w(q);
            if (qy + out_h(q) > maxy) maxy = qy + out_h(q);
        }
        if (drag_out < 0) {                          /* the scale stays put while dragging */
            double sx = (w - 60) / (double)(maxx - minx), sy = (ch - 40) / (double)(maxy - miny);
            arr_scale = sx < sy ? sx : sy;
            if (arr_scale > 0.12) arr_scale = 0.12;
            arr_minx = minx; arr_miny = miny;
            arr_x0 = x + (w - (maxx - minx) * arr_scale) / 2;
            arr_y0 = y + 12 + (ch - 30 - (maxy - miny) * arr_scale) / 2;
        }
        for (int i = 0; i < nout; i++) {
            Out *q = &outs[i];
            if (!q->on) continue;
            double qx = arr_x0 + (q->x - arr_minx) * arr_scale, qy = arr_y0 + (q->y - arr_miny) * arr_scale;
            if (i == drag_out && !mirror) { qx = drag_px - drag_dx; qy = drag_py - drag_dy; }
            if (mirror && i != dsel) { qx += 6 * (i + 1); qy += 6 * (i + 1); }
            double qw = out_w(q) * arr_scale, qh = out_h(q) * arr_scale;
            hit(qx, qy, qw, qh, H_MON, i);
            rrect(cr, qx, qy, qw, qh, 5);
            cairo_set_source_rgb(cr, 0.20, 0.36, 0.62);
            cairo_fill_preserve(cr);
            col(cr, i == dsel ? accent() : 0x0d1014, 1);
            cairo_set_line_width(cr, i == dsel ? 2.5 : 1.5);
            cairo_stroke(cr);
            if (q->primary) {                         /* the bar is on the main screen */
                rrect(cr, qx + 3, qy + 3, qw - 6, 5, 2);
                cairo_set_source_rgba(cr, 1, 1, 1, 0.85);
                cairo_fill(cr);
            }
            out_label(q, lb, sizeof lb);
            text(cr, lb, FONT_S, qx + qw / 2, qy + qh / 2, 0xffffff, 1, 1, (int)qw - 8);
        }
        text(cr, mirror ? "The screens show the same picture." : "Drag the screens to match your desk. The white bar is on the main screen.",
             FONT_S, x + w / 2, y + ch - 12, TXT2, 1, 1, 0);
        y += ch + 12;
        static const char *MM[] = { "Extend", "Mirror" };
        segmented(cr, x, y, 190, MM, 2, mirror, H_MIRROR, 5);
        /* the selected screen: on or off, main or not */
        text(cr, "On", FONT, x + 230, y + 15, TXT, 1, 0, 0);
        toggle(cr, x + 258, y + 2, o->on, H_DON, 6);
        if (o->on && !mirror) {
            if (o->primary) text(cr, "Main screen", FONT_S, x + w, y + 15, TXT2, 1, 2, 0);
            else button(cr, x + w - 150, y + 1, 150, "Make Main Screen", 0, H_DMAIN, 0);
        }
        y += 44;
    } else {
        card(cr, x, y, w, 62);
        draw_icon(cr, "preferences-desktop-display", x + 14, y + 11, 40, 1);
        out_label(o, lb, sizeof lb);
        text(cr, lb, FONT_B, x + 66, y + 22, TXT, 1, 0, 0);
        char now[64];
        snprintf(now, sizeof now, "%d \xc3\x97 %d%s%s%s", out_w(o), out_h(o), o->rate >= 0 && o->mode >= 0 ? ", " : "",
                 o->rate >= 0 && o->mode >= 0 ? o->m[o->mode].rate[o->rate] : "", o->rate >= 0 && o->mode >= 0 ? " Hz" : "");
        text(cr, now, FONT, x + 66, y + 42, TXT2, 1, 0, 0);
        y += 78;
    }
    if (keep_t0 >= 0) {                              /* "Keep this?" with a countdown */
        double left = 15 - (now_ms() - keep_t0) / 1000;
        animating = 1;
        if (left <= 0) { revert_display(); return; }
        card(cr, x, y, w, 70);
        text(cr, "Keep this display setting?", FONT_B, x + 16, y + 24, TXT, 1, 0, 0);
        char t[80];
        snprintf(t, sizeof t, "Going back to the previous one in %d seconds.", (int)ceil(left));
        text(cr, t, FONT_S, x + 16, y + 46, TXT2, 1, 0, 0);
        button(cr, x + w - 196, y + 21, 88, "Go Back", 0, H_KEEP, 0);
        button(cr, x + w - 100, y + 21, 88, "Keep", 1, H_KEEP, 1);
        y += 84;
    }
    if (!o->on) {
        out_label(o, lb, sizeof lb);
        char t[96];
        snprintf(t, sizeof t, "%s is off. Turn it on to choose its resolution.", lb);
        text(cr, t, FONT, x + 4, y + 14, TXT2, 1, 0, 0);
        return;
    }
    /* resolution: a grid of sizes, biggest first (the order xrandr gives) */
    if (nout > 1) { out_label(o, lb, sizeof lb); char t[96]; snprintf(t, sizeof t, "Resolution \xe2\x80\x94 %s", lb); text(cr, t, FONT_B, x + 4, y + 8, TXT, 1, 0, 0); }
    else text(cr, "Resolution", FONT_B, x + 4, y + 8, TXT, 1, 0, 0);
    y += 22;
    int cols = 4, shown = o->nm > (keep_t0 >= 0 ? 8 : 12) ? (keep_t0 >= 0 ? 8 : 12) : o->nm;
    double gw = (w - (cols - 1) * 8) / cols;
    for (int i = 0; i < shown; i++) {
        double bx = x + (i % cols) * (gw + 8), by = y + (i / cols) * 36;
        int hov = hit(bx, by, gw, 30, H_DMODE, i);
        rrect(cr, bx, by, gw, 30, 8);
        if (i == o->mode) col(cr, accent(), 1);
        else col(cr, CARD2, hov ? 1 : 0.7);
        cairo_fill(cr);
        char t[40];
        snprintf(t, sizeof t, "%d \xc3\x97 %d", o->m[i].w, o->m[i].h);
        text(cr, t, i == o->mode ? FONT_B : FONT, bx + gw / 2, by + 15, TXT, 1, 1, (int)gw - 6);
    }
    y += ((shown + cols - 1) / cols) * 36 + 10;
    /* refresh rate of the chosen size */
    if (o->mode >= 0 && o->m[o->mode].nr > 0 && atof(o->m[o->mode].rate[0]) > 0) {
        text(cr, "Refresh rate", FONT_B, x + 4, y + 8, TXT, 1, 0, 0);
        y += 22;
        Mode *m = &o->m[o->mode];
        int nr = m->nr > 6 ? 6 : m->nr;
        static char rl[8][20];
        const char *opts[8];
        for (int i = 0; i < nr; i++) {
            double r = atof(m->rate[i]);
            if (fabs(r - floor(r + 0.5)) < 0.03) snprintf(rl[i], sizeof rl[i], "%.0f Hz", r);
            else snprintf(rl[i], sizeof rl[i], "%.2f Hz", r);
            opts[i] = rl[i];
        }
        double sw = nr * 92 > w ? w : nr * 92;
        segmented(cr, x, y, sw, opts, nr, o->rate < nr ? o->rate : 0, H_DRATE, 7);
    }
}

/* ---------------------------------------------------------------- Sound */
static char sound_names[8][96], sound_units[8][4];
static int n_snd, snd_default = -1, snd_loaded, muted;
static double volume = -1, vol_x, vol_w, vol_shown = -1;

static void load_sound(void) {
    if (snd_loaded) return;
    snd_loaded = 1;
    n_snd = 0;
    FILE *f = fopen("/dev/sndstat", "r");
    char line[256];
    while (f && fgets(line, sizeof line, f) && n_snd < 8) {
        int unit;
        if (sscanf(line, "pcm%d:", &unit) != 1) continue;
        char *a = strchr(line, '<'), *b = a ? strchr(a, '>') : NULL;
        snprintf(sound_names[n_snd], sizeof sound_names[0], "%.*s", a && b ? (int)(b - a - 1) : 20, a && b ? a + 1 : line);
        snprintf(sound_units[n_snd], sizeof sound_units[0], "%d", unit);
        if (strstr(line, "default")) snd_default = n_snd;
        n_snd++;
    }
    if (f) fclose(f);
    char v[64];
    read_cmd("mixer -o vol.volume 2>/dev/null", v, sizeof v);
    char *eq = strchr(v, '=');
    volume = eq ? atof(eq + 1) : atof(v);
    read_cmd("mixer -o vol.mute 2>/dev/null", v, sizeof v);
    eq = strchr(v, '=');
    muted = eq ? atoi(eq + 1) : 0;
}

static void set_volume(double v) {
    char arg[32];
    volume = v;
    snprintf(arg, sizeof arg, "vol.volume=%.2f", v);
    run_quiet("mixer", arg, NULL);
    if (muted && v > 0) { run_quiet("mixer", "vol.mute=0", NULL); muted = 0; }
}

static void set_mute(int m) {
    run_quiet("mixer", m ? "vol.mute=1" : "vol.mute=0", NULL);
    muted = m;
}

static void sec_sound(cairo_t *cr, double x, double y, double w) {
    load_sound();
    if (!n_snd) {
        card(cr, x, y, w, 90);
        draw_icon(cr, "multimedia-volume-control", x + 16, y + 21, 48, 0.5);
        text(cr, "No sound card found", FONT_B, x + 80, y + 36, TXT, 1, 0, 0);
        text(cr, "Under QEMU, start yadwOS with run-yadwos.sh: it adds a sound card.", FONT_S, x + 80, y + 56, TXT2, 1, 0, (int)w - 100);
        return;
    }
    card(cr, x, y, w, 120);
    text(cr, "Output volume", FONT, x + 18, y + 28, TXT, 1, 0, 0);
    vol_x = x + 56;
    vol_w = w - 56 - 70;
    if (vol_shown < 0) vol_shown = volume;
    approach(&vol_shown, muted ? 0 : volume, 35);
    double ty = y + 64;
    hit(vol_x - 10, ty - 14, vol_w + 20, 28, H_VOLUME, 0);
    draw_icon(cr, "multimedia-volume-control", x + 16, ty - 14, 28, muted ? 0.4 : 1);
    rrect(cr, vol_x, ty - 3, vol_w, 6, 3);
    col(cr, 0x3a424c, 1);
    cairo_fill(cr);
    rrect(cr, vol_x, ty - 3, vol_w * vol_shown, 6, 3);
    col(cr, accent(), 1);
    cairo_fill(cr);
    cairo_arc(cr, vol_x + vol_w * vol_shown, ty, 10, 0, 2 * M_PI);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill(cr);
    char pct[16];
    snprintf(pct, sizeof pct, "%d%%", (int)lround((muted ? 0 : volume) * 100));
    text(cr, pct, FONT_B, x + w - 18, ty, TXT, 1, 2, 0);
    text(cr, "Mute", FONT, x + 18, y + 100, TXT, 1, 0, 0);
    toggle(cr, x + w - 18 - 44, y + 87, muted, H_MUTE, 7);
    text(cr, "Output device", FONT_B, x + 4, y + 146, TXT, 1, 0, 0);
    const char *labels[8];
    for (int i = 0; i < n_snd; i++) labels[i] = sound_names[i];
    list_rows(cr, x, y + 162, w, labels, NULL, n_snd, snd_default, H_SOUNDDEV, 90);
}

/* ---------------------------------------------------------------- Keyboard & Mouse */
static const struct { const char *code, *name; } LAYOUTS[] = {
    { "us", "English (US)" }, { "pl", "Polish" }, { "gb", "English (UK)" }, { "de", "German" },
    { "fr", "French" }, { "es", "Spanish" }, { "ua", "Ukrainian" },
};
#define NLAY (int)(sizeof LAYOUTS / sizeof *LAYOUTS)

static void sec_keyboard(cairo_t *cr, double x, double y, double w) {
    text(cr, "Keyboard layout", FONT_B, x + 4, y + 8, TXT, 1, 0, 0);
    const char *labels[NLAY], *subs[NLAY];
    int sel = 0;
    for (int i = 0; i < NLAY; i++) {
        labels[i] = LAYOUTS[i].name;
        subs[i] = LAYOUTS[i].code;
        if (!strcmp(S.keyboard, LAYOUTS[i].code)) sel = i;
    }
    double yy = list_rows(cr, x, y + 22, w, labels, subs, NLAY, sel, H_LAYOUT, 100) + 14;
    card(cr, x, yy, w, 3 * 50 + 6);
    static const char *sp[] = { "Slow", "Normal", "Fast" };
    text(cr, "Key repeat", FONT, x + 18, yy + 28, TXT, 1, 0, 0);
    segmented(cr, x + w - 18 - 240, yy + 13, 240, sp, 3, S.repeat, H_REPEAT, 8);
    text(cr, "Pointer speed", FONT, x + 18, yy + 78, TXT, 1, 0, 0);
    segmented(cr, x + w - 18 - 240, yy + 63, 240, sp, 3, S.pointer, H_POINTER, 9);
    row_label(cr, x + 18, yy + 128, "Natural scrolling", "Content moves with your fingers");
    toggle(cr, x + w - 18 - 44, yy + 115, S.natural, H_NATURAL, 10);
}

/* ---------------------------------------------------------------- Date & Time */
static const struct { const char *zone, *name; } ZONES[] = {
    { "Europe/Warsaw", "Warsaw" }, { "Europe/London", "London" }, { "Europe/Berlin", "Berlin" },
    { "Europe/Kyiv", "Kyiv" }, { "America/New_York", "New York" }, { "America/Los_Angeles", "Los Angeles" },
    { "Asia/Tokyo", "Tokyo" }, { "UTC", "UTC" },
};
#define NZONE (int)(sizeof ZONES / sizeof *ZONES)
static char cur_zone[64];
static int ntp_on = -1;

static void sec_datetime(cairo_t *cr, double x, double y, double w) {
    if (ntp_on < 0) {
        char v[32];
        read_cmd("sysrc -n ntpd_enable 2>/dev/null", v, sizeof v);
        ntp_on = !strcasecmp(v, "YES");
        FILE *f = fopen("/var/db/zoneinfo", "r");
        if (f) { if (fgets(cur_zone, sizeof cur_zone, f)) cur_zone[strcspn(cur_zone, "\n")] = 0; fclose(f); }
    }
    tzset();
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char big[32], date[64];
    if (S.clock24) strftime(big, sizeof big, "%H:%M:%S", &tm);
    else strftime(big, sizeof big, "%I:%M:%S %p", &tm);
    strftime(date, sizeof date, "%A, %d %B %Y", &tm);
    animating = 1;                                    /* the clock ticks */
    card(cr, x, y, w, 64);
    text(cr, big, "Noto Sans Bold 20", x + 18, y + 24, TXT, 1, 0, 0);
    text(cr, date, FONT, x + 18, y + 48, TXT2, 1, 0, 0);
    double yy = y + 76;
    card(cr, x, yy, w, 3 * 50 + 6);
    text(cr, "24-hour time", FONT, x + 18, yy + 28, TXT, 1, 0, 0);
    toggle(cr, x + w - 18 - 44, yy + 15, S.clock24, H_CLOCK24, 11);
    text(cr, "Show the date in the top bar", FONT, x + 18, yy + 78, TXT, 1, 0, 0);
    toggle(cr, x + w - 18 - 44, yy + 65, S.show_date, H_DATE, 12);
    row_label(cr, x + 18, yy + 128, "Set time automatically", "From the internet (NTP)");
    toggle(cr, x + w - 18 - 44, yy + 115, ntp_on, H_NTP, 13);
    yy += 3 * 50 + 22;
    text(cr, "Time zone", FONT_B, x + 4, yy, TXT, 1, 0, 0);
    const char *labels[NZONE], *subs[NZONE];
    int sel = -1;
    for (int i = 0; i < NZONE; i++) {
        labels[i] = ZONES[i].name;
        subs[i] = ZONES[i].zone;
        if (!strcmp(cur_zone, ZONES[i].zone)) sel = i;
    }
    /* two columns of zones, to fit */
    double cw = (w - 12) / 2;
    list_rows(cr, x, yy + 14, cw, labels, NULL, NZONE / 2, sel, H_ZONE, 110);
    const char *l2[NZONE / 2];
    for (int i = 0; i < NZONE / 2; i++) l2[i] = labels[NZONE / 2 + i];
    int nh = nhits;
    list_rows(cr, x + cw + 12, yy + 14, cw, l2, NULL, NZONE / 2, sel >= NZONE / 2 ? sel - NZONE / 2 : -1, H_ZONE, 120);
    for (int i = nh; i < nhits; i++) hits[i].val += NZONE / 2;
    (void)subs;
}

/* ---------------------------------------------------------------- Users & Login */
static int autologin_on = -1;

static void sec_users(cairo_t *cr, double x, double y, double w) {
    struct passwd *pw = getpwuid(getuid());
    char full[128] = "";
    if (pw && pw->pw_gecos) snprintf(full, sizeof full, "%.*s", (int)strcspn(pw->pw_gecos, ","), pw->pw_gecos);
    char *amp = strchr(full, '&');
    if (amp && pw) {
        char rest[128];
        snprintf(rest, sizeof rest, "%s", amp + 1);
        snprintf(amp, sizeof full - (size_t)(amp - full), "%c%s%s", toupper((unsigned char)pw->pw_name[0]), pw->pw_name + 1, rest);
    }
    if (autologin_on < 0) {
        char v[64];
        read_cmd("sysrc -n yadw_login_autologin 2>/dev/null", v, sizeof v);
        autologin_on = pw && !strcmp(v, pw->pw_name);
    }
    card(cr, x, y, w, 96);
    /* the avatar: the first letter on an accent circle */
    cairo_arc(cr, x + 52, y + 48, 32, 0, 2 * M_PI);
    col(cr, accent(), 1);
    cairo_fill(cr);
    char initial[8] = "?";
    const char *nm = full[0] ? full : pw ? pw->pw_name : "?";
    snprintf(initial, sizeof initial, "%c", (char)toupper((unsigned char)nm[0]));
    text(cr, initial, "Noto Sans Bold 22", x + 52, y + 48, 0xffffff, 1, 1, 0);
    text(cr, full[0] ? full : pw ? pw->pw_name : "", "Noto Sans Bold 14", x + 100, y + 38, TXT, 1, 0, 0);
    char sub[160];
    snprintf(sub, sizeof sub, "%s  \xc2\xb7  Administrator", pw ? pw->pw_name : "");
    text(cr, sub, FONT, x + 100, y + 62, TXT2, 1, 0, 0);
    double yy = y + 112;
    card(cr, x, yy, w, 2 * 52 + 6);
    row_label(cr, x + 18, yy + 29, "Log in automatically", "Skip the login screen when the computer starts");
    toggle(cr, x + w - 18 - 44, yy + 16, autologin_on, H_AUTOLOGIN, 14);
    row_label(cr, x + 18, yy + 81, "Password", "Used on the login screen");
    int hov = hit(x + w - 18 - 160, yy + 66, 160, 30, H_PASSWD, 0);
    rrect(cr, x + w - 18 - 160, yy + 66, 160, 30, 8);
    col(cr, hov ? 0x3a424c : CARD2, 1);
    cairo_fill(cr);
    text(cr, "Change Password...", FONT, x + w - 18 - 80, yy + 81, TXT, 1, 1, 0);
}

/* ---------------------------------------------------------------- frame */
static void paint(void) {
    nhits = 0;
    animating = 0;
    cairo_t *cr = cairo_create(backs);
    col(cr, BG, 1);
    cairo_paint(cr);
    approach(&open_t, 1, 90);
    /* sidebar */
    cairo_rectangle(cr, 0, 0, SIDE, H);
    col(cr, SIDEBG, 1);
    cairo_fill(cr);
    double sy0 = 56, rowh = 41;
    double target = sy0 + section * rowh;
    if (sel_y < 0) sel_y = target;
    approach(&sel_y, target, 45);
    rrect(cr, 10, sel_y, SIDE - 20, rowh - 4, 8);
    col(cr, accent(), 0.9);
    cairo_fill(cr);
    text(cr, "Settings", FONT_T, 22, 28, TXT, 1, 0, 0);
    for (int i = 0; i < NSEC; i++) {
        double ry = sy0 + i * rowh;
        int hov = hit(10, ry, SIDE - 20, rowh - 4, H_SECTION, i);
        approach(&hover_a[60 + i], hov && i != section ? 1 : 0, 50);
        if (hover_a[60 + i] > 0.01) {
            rrect(cr, 10, ry, SIDE - 20, rowh - 4, 8);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.06 * hover_a[60 + i]);
            cairo_fill(cr);
        }
        draw_icon(cr, SECTIONS[i].icon, 20, ry + 4, 28, 1);
        text(cr, SECTIONS[i].name, i == section ? FONT_B : FONT, 58, ry + rowh / 2 - 2, TXT, 1, 0, 0);
    }
    /* content: fades and slides in when the section changes */
    approach(&content_t, 1, 70);
    double cx = SIDE + 30, cy = 24, cwid = W - SIDE - 60;
    cairo_push_group(cr);
    cairo_translate(cr, 0, (1 - content_t) * 10);
    text(cr, SECTIONS[section].name, FONT_T, cx, cy + 14, TXT, 1, 0, 0);
    double by = cy + 48;
    switch (section) {
    case 0: sec_appearance(cr, cx, by, cwid); break;
    case 1: sec_wallpaper(cr, cx, by, cwid); break;
    case 2: sec_display(cr, cx, by, cwid); break;
    case 3: sec_dock(cr, cx, by, cwid); break;
    case 4: sec_sound(cr, cx, by, cwid); break;
    case 5: sec_keyboard(cr, cx, by, cwid); break;
    case 6: sec_terminal(cr, cx, by, cwid); break;
    case 7: sec_network(cr, cx, by, cwid); break;
    case 8: sec_datetime(cr, cx, by, cwid); break;
    case 9: sec_users(cr, cx, by, cwid); break;
    case 10: sec_about(cr, cx, by, cwid); break;
    }
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, content_t);
    draw_toast(cr);
    if (open_t < 1) {                                  /* fade in from the background when opening */
        cairo_set_source_rgba(cr, ((BG >> 16) & 255) / 255.0, ((BG >> 8) & 255) / 255.0, (BG & 255) / 255.0, 1 - open_t);
        cairo_paint(cr);
    }
    cairo_destroy(cr);
    cairo_surface_flush(backs);
    XCopyArea(dpy, back, win, DefaultGC(dpy, scr), 0, 0, W, H, 0, 0);
    XFlush(dpy);
}

static void spawn(const char *prog) {
    pid_t p = fork();
    if (p == 0) {
        setsid();
        if (fork() == 0) { execlp(prog, prog, (char *)NULL); _exit(127); }
        _exit(0);
    }
    if (p > 0) waitpid(p, NULL, 0);
}

static void set_section(int s) {
    if (s < 0 || s >= NSEC || s == section) return;
    if (keep_t0 >= 0) revert_display();             /* leaving without answering "Keep this?" */
    if (SECTIONS[s].key[0] == 'd' && SECTIONS[s].key[1] == 'i') nout = -1;
    section = s;
    content_t = 0;
    for (int i = 0; i < 16; i++) anim_val[i] = -1;
}

static void activate(Hit *h) {
    switch (h->kind) {
    case H_RES: activate_res(h->val); break;
    case H_DMODE: set_mode(h->val); break;
    case H_DRATE: set_rate(h->val); break;
    case H_MIRROR: set_mirror(h->val); break;
    case H_DON: set_on(h->val); break;
    case H_DMAIN: set_main(); break;
    case H_KEEP: if (h->val) keep_display(); else revert_display(); break;
    case H_MON: break;
    case H_RESTART: run_quiet("shutdown", "-r", "now", NULL); break;
    case H_VOLUME: set_volume(h->val / 100.0); break;
    case H_MUTE: set_mute(h->val); break;
    case H_SOUNDDEV: admin("sound", sound_units[h->val], "Default sound card changed"); snd_loaded = 0; break;
    case H_LAYOUT: snprintf(S.keyboard, sizeof S.keyboard, "%s", LAYOUTS[h->val].code); save_desktop(); break;
    case H_REPEAT: S.repeat = h->val; save_desktop(); break;
    case H_POINTER: S.pointer = h->val; save_desktop(); break;
    case H_NATURAL: S.natural = h->val; save_desktop(); break;
    case H_CLOCK24: S.clock24 = h->val; save_desktop(); break;
    case H_DATE: S.show_date = h->val; save_desktop(); break;
    case H_NTP: if (admin("ntp", h->val ? "on" : "off", h->val ? "The time is now set automatically" : "Automatic time is off")) ntp_on = h->val; break;
    case H_ZONE:
        if (admin("timezone", ZONES[h->val].zone, "Time zone changed")) { snprintf(cur_zone, sizeof cur_zone, "%s", ZONES[h->val].zone); signal_apps("yadwde"); }
        break;
    case H_AUTOLOGIN: {
        struct passwd *pw = getpwuid(getuid());
        if (pw && admin("autologin", h->val ? pw->pw_name : "off", h->val ? "You'll be logged in automatically" : "The login screen will ask who you are"))
            autologin_on = h->val;
        break;
    }
    case H_PASSWD: {
        char *argv[] = { (char *)"yadw-term", (char *)"-t", (char *)"Change Password", (char *)"-e", (char *)"/bin/sh", (char *)"-c",
                         (char *)"doas -n /usr/local/libexec/yadw-admin password \"$USER\"; [ $? = 3 ] && passwd; "
                                 "echo; printf 'Press Enter to close. '; read x", NULL };
        spawn_argv(argv);
        break;
    }
    case H_SECTION: set_section(h->val); return;
    case H_ACCENT: S.accent = h->val; save_desktop(); break;
    case H_ANIM: S.anim = h->val; save_desktop(); break;
    case H_WALL: S.wall = h->val; save_desktop(); break;
    case H_DOCK: S.dock = h->val; save_desktop(); break;
    case H_MAG: S.magnify = h->val; save_desktop(); break;
    case H_TTHEME: S.ttheme = h->val; save_terminal(); break;
    case H_TSIZE: S.tsize += h->val; if (S.tsize < 8) S.tsize = 8; if (S.tsize > 24) S.tsize = 24; save_terminal(); break;
    case H_TCURSOR: S.tcursor = h->val; save_terminal(); break;
    case H_TBLINK: S.tblink = h->val; save_terminal(); break;
    case H_TOPAC: S.topacity = h->val; save_terminal(); break;
    case H_ABOUT: spawn("yadw-about"); break;
    case H_TERM: spawn("yadw-term"); break;
    }
}

int main(int argc, char **argv) {
    signal(SIGCHLD, SIG_DFL);
    load();
    for (int i = 0; i < 16; i++) anim_val[i] = -1;
    if (argc > 1)
        for (int i = 0; i < NSEC; i++) if (!strcasecmp(argv[1], SECTIONS[i].key)) section = i;
    if (!(dpy = XOpenDisplay(NULL))) { fprintf(stderr, "yadw-settings: no X display\n"); return 1; }
    scr = DefaultScreen(dpy);
    XSetWindowAttributes wa = { 0 };
    wa.background_pixel = BG;
    wa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask;
    win = XCreateWindow(dpy, RootWindow(dpy, scr), 0, 0, W, H, 0, CopyFromParent, InputOutput, CopyFromParent,
                        CWBackPixel | CWEventMask, &wa);
    XClassHint ch = { (char *)"yadw-settings", (char *)"Settings" };
    XSetClassHint(dpy, win, &ch);
    XSizeHints *sh = XAllocSizeHints();
    sh->flags = PMinSize | PMaxSize;
    sh->min_width = sh->max_width = W;
    sh->min_height = sh->max_height = H;
    XSetWMNormalHints(dpy, win, sh);
    XFree(sh);
    XStoreName(dpy, win, "System Settings");
    Atom netname = XInternAtom(dpy, "_NET_WM_NAME", False), utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    XChangeProperty(dpy, win, netname, utf8, 8, PropModeReplace, (const unsigned char *)"System Settings", 15);
    a_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &a_delete, 1);
    back = XCreatePixmap(dpy, win, W, H, DefaultDepth(dpy, scr));
    backs = cairo_xlib_surface_create(dpy, back, DefaultVisual(dpy, scr), W, H);
    XMapWindow(dpy, win);
    int fd = ConnectionNumber(dpy), dirty = 1;
    double last = now_ms();
    for (;;) {
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            switch (e.type) {
            case Expose: dirty = 1; break;
            case MotionNotify:
                mx = e.xmotion.x;
                my = e.xmotion.y;
                if ((e.xmotion.state & Button1Mask) && drag_out >= 0) { drag_px = mx; drag_py = my; }
                if ((e.xmotion.state & Button1Mask) && pressed_hit >= 0 && hits[pressed_hit].kind == H_VOLUME) {
                    double v = (mx - vol_x) / vol_w;
                    set_volume(v < 0 ? 0 : v > 1 ? 1 : v);
                }
                dirty = 1;
                break;
            case LeaveNotify: mx = my = -1; dirty = 1; break;
            case ButtonPress:
                if (e.xbutton.button == Button1) {
                    pressed_hit = hit_at(e.xbutton.x, e.xbutton.y);
                    if (pressed_hit >= 0 && hits[pressed_hit].kind == H_MON) {
                        Hit *hh = &hits[pressed_hit];
                        dsel = hh->val;
                        anim_val[6] = -1;
                        if (!mirror) {
                            drag_out = hh->val;
                            drag_dx = e.xbutton.x - hh->x;
                            drag_dy = e.xbutton.y - hh->y;
                            drag_px = e.xbutton.x;
                            drag_py = e.xbutton.y;
                        }
                    }
                    if (pressed_hit >= 0 && hits[pressed_hit].kind == H_VOLUME) {
                        double v = (e.xbutton.x - vol_x) / vol_w;
                        set_volume(v < 0 ? 0 : v > 1 ? 1 : v);
                    }
                }
                else if (e.xbutton.button == Button4 || e.xbutton.button == Button5) {
                    /* the wheel over the sidebar moves between sections */
                    if (e.xbutton.x < SIDE) set_section(section + (e.xbutton.button == Button5 ? 1 : -1));
                }
                dirty = 1;
                break;
            case ButtonRelease:
                if (e.xbutton.button == Button1 && drag_out >= 0) {
                    int i = drag_out;
                    double moved = fabs(e.xbutton.x - drag_dx - (arr_x0 + (outs[i].x - arr_minx) * arr_scale)) +
                                   fabs(e.xbutton.y - drag_dy - (arr_y0 + (outs[i].y - arr_miny) * arr_scale));
                    drag_out = -1;
                    if (moved > 4)
                        drop_screen(i, (e.xbutton.x - drag_dx - arr_x0) / arr_scale + arr_minx,
                                    (e.xbutton.y - drag_dy - arr_y0) / arr_scale + arr_miny);
                }
                if (e.xbutton.button == Button1) {
                    int h = hit_at(e.xbutton.x, e.xbutton.y);
                    if (h >= 0 && h == pressed_hit && hits[h].kind != H_VOLUME) activate(&hits[h]);
                    pressed_hit = -1;
                }
                dirty = 1;
                break;
            case KeyPress: {
                KeySym k = XLookupKeysym(&e.xkey, 0);
                if (k == XK_Escape || ((e.xkey.state & ControlMask) && (k == XK_w || k == XK_q))) goto out;
                if (k == XK_Up) set_section(section - 1);
                if (k == XK_Down || k == XK_Tab) set_section((section + 1) % NSEC);
                dirty = 1;
                break;
            }
            case ClientMessage:
                if ((Atom)e.xclient.data.l[0] == a_delete) goto out;
                break;
            }
        }
        double now = now_ms();
        if (dirty || animating) {
            frame_dt = now - last;
            if (frame_dt > 50) frame_dt = 50;
            if (frame_dt < 1) frame_dt = 1;
            last = now;
            paint();
            dirty = 0;
        }
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(fd, &fds);
        struct timeval tv = { 0, 15000 };
        if (!XPending(dpy)) select(fd + 1, &fds, NULL, NULL, animating ? &tv : NULL);
        if (!animating) last = now_ms();
    }
out:
    XCloseDisplay(dpy);
    return 0;
}
