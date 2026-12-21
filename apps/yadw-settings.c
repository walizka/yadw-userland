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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../common/wallpaper.h"

#define W        800
#define H        540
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
} S = { 0, 1, 1, 0, 0, 0, 12, 0, 1, 0, "Noto Sans Mono" };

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

static void signal_apps(const char *name) {
    pid_t p = fork();
    if (p == 0) {
        int nul = open("/dev/null", 1);
        if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); }
        execlp("pkill", "pkill", "-USR1", "-x", name, (char *)NULL);
        _exit(1);
    }
    if (p > 0) waitpid(p, NULL, 0);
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
enum { H_SECTION, H_ACCENT, H_ANIM, H_WALL, H_DOCK, H_MAG, H_TTHEME, H_TSIZE, H_TCURSOR, H_TBLINK, H_TOPAC, H_ABOUT, H_TERM };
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
    { "Dock", "preferences-desktop-dock", "dock" },
    { "Terminal", "utilities-terminal", "terminal" },
    { "Network", "preferences-system-network", "network" },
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
    double sy0 = 58, rowh = 40;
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
    case 2: sec_dock(cr, cx, by, cwid); break;
    case 3: sec_terminal(cr, cx, by, cwid); break;
    case 4: sec_network(cr, cx, by, cwid); break;
    case 5: sec_about(cr, cx, by, cwid); break;
    }
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, content_t);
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
    section = s;
    content_t = 0;
    for (int i = 0; i < 16; i++) anim_val[i] = -1;
}

static void activate(Hit *h) {
    switch (h->kind) {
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
            case MotionNotify: mx = e.xmotion.x; my = e.xmotion.y; dirty = 1; break;
            case LeaveNotify: mx = my = -1; dirty = 1; break;
            case ButtonPress:
                if (e.xbutton.button == Button1) pressed_hit = hit_at(e.xbutton.x, e.xbutton.y);
                else if (e.xbutton.button == Button4 || e.xbutton.button == Button5) {
                    /* the wheel over the sidebar moves between sections */
                    if (e.xbutton.x < SIDE) set_section(section + (e.xbutton.button == Button5 ? 1 : -1));
                }
                dirty = 1;
                break;
            case ButtonRelease:
                if (e.xbutton.button == Button1) {
                    int h = hit_at(e.xbutton.x, e.xbutton.y);
                    if (h >= 0 && h == pressed_hit) activate(&hits[h]);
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
