/* yadwde: the yadwOS desktop.
 *
 * One program that is the whole desktop: window manager, compositor, top bar, dock, launcher,
 * window switcher, menus and wallpaper. Everything on screen is drawn here with cairo (smooth
 * shapes, real transparency, soft shadows, rounded windows) and every movement is animated here,
 * no external compositor needed:
 *   - windows zoom and fade in when they open and out when they close
 *   - minimize flies the window into its dock icon, and back out of it when restored
 *   - zoom (maximize), snapping to a screen half and back are smooth
 *   - the dock magnifies under the pointer, bounces while an app starts, new icons grow in
 *   - menus, the launcher, the window switcher and dialogs fade and glide; the app name in the
 *     top bar slides when you switch apps; wallpapers cross-fade; the desktop fades in at login
 * Icons come from the icon theme (Papirus), from .desktop files, and from the apps themselves.
 *
 * Keys (Super or Alt; QEMU often keeps Super for the host):
 *   Alt/Super+Space launcher, Alt/Super+Enter terminal, Alt+Tab switch windows (Shift goes back),
 *   Alt+F4 or Super+Q close, Super+F or Super+Up zoom, Super+M minimize, Super+Down unzoom or
 *   minimize, Super+Left/Right snap to a half, Super+E files.
 *   Alt+drag moves a window from anywhere in it, Alt+right-drag resizes it. */
#define _DEFAULT_SOURCE
#include <X11/XKBlib.h>
#include <X11/Xatom.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/shape.h>
#include <X11/keysym.h>
#include <cairo-xlib-xrender.h>
#include <cairo-xlib.h>
#include <cairo.h>
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <librsvg/rsvg.h>
#include <locale.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#ifdef __FreeBSD__
#include <sys/sysctl.h>
#endif

#ifndef SHARE
#define SHARE "/usr/local/share/yadwde"
#endif
#define FONT      "Noto Sans 10"
#define FONT_B    "Noto Sans Bold 10"
#define FONT_BIG  "Noto Sans 17"
#define FONT_H    "Noto Sans Bold 12"
#define BAR_H     28
#define TH        30          /* title bar */
#define BW        1           /* visible window border */
#define MARGIN    6           /* invisible margin around windows that you can grab to resize */
#define RADIUS    10
#define SB        24          /* shadow blur */
#define SY        9           /* shadow drop */
#define ICON      52
#define ICON_PX   84          /* dock icons are rendered at this size, then scaled */
#define DPAD      7
#define DGAP      8
#define DBOT      6
#define SEP_W     14
#define DOCK_BOX  (ICON + 2 * DPAD)
#define DOCK_RES  (DOCK_BOX + DBOT + 4)
#define MAG       0.55
#define GAP       6           /* gap around zoomed and snapped windows */
#define TXT       0xe9edf2
#define TXT2      0x9aa3ad
#define ACCENT    0x1f9ed1
#define LW        600         /* launcher */
#define LROW      46
#define DW        390         /* dialog */
#define DH        200

/* ---------------------------------------------------------------- types */
typedef struct Win {          /* a top-level window, as the compositor sees it */
    Window id;
    int x, y, w, h, bw, mapped, io, ovr;
    XRenderPictFormat *fmt;
    Pixmap pix;
    cairo_surface_t *surf;
    struct Win *next;
} Win;

enum { A_NONE, A_OPEN, A_CLOSE, A_MIN, A_RESTORE, A_ZOOM };

typedef struct Client {
    Window win, frame;
    int x, y, w, h;           /* client area in root coordinates */
    int th, bw, m;            /* title height, border, grab margin for this window */
    int deco, min, max, full, fixed, closing, argb;
    int ox, oy, ow, oh;       /* geometry before zoom / snap */
    int sx, sy, sw_, sh_;     /* geometry before fullscreen */
    int minw, minh, maxw, maxh;
    int hover_group, edge;
    int take_focus, no_input, can_delete;
    unsigned long serial;
    char title[256], cls[64], inst[64];
    Window transient;
    Visual *visual;
    Colormap cmap;
    int anim, anim_done;
    double a0, adur, fr[4], to[4];
    cairo_surface_t *snap;
    int snap_w, snap_h;
    struct Client *next;
} Client;

typedef struct {
    char name[48], cmd[300], cls[64], icon[96];
    int pinned, launching;
    double scale, appear, bx, cx, size, bounce0;
} Item;

typedef struct { char name[96], exec[400], icon[128], wmclass[64]; int terminal; } App;
typedef struct { char title[128], sub[64], cmd[600], icon[128]; int score, kind; } Result;
typedef struct { const char *label, *icon; int act; } MItem;
typedef struct Icon { char key[200]; cairo_surface_t *s; struct Icon *next; } Icon;

enum { ACT_NONE, ACT_ABOUT, ACT_TERMINAL, ACT_FILES, ACT_LAUNCHER, ACT_WALLPAPER, ACT_RESTART, ACT_SHUTDOWN, ACT_LOGOUT };

static const MItem YMENU[] = {
    { "About This yadwOS", "yadwos", ACT_ABOUT }, { 0, 0, 0 },
    { "Terminal", "utilities-terminal", ACT_TERMINAL },
    { "Files", "system-file-manager", ACT_FILES },
    { "Search Apps...", "system-search", ACT_LAUNCHER },
    { "Change Wallpaper", "preferences-desktop-wallpaper", ACT_WALLPAPER }, { 0, 0, 0 },
    { "Restart...", "system-reboot", ACT_RESTART },
    { "Shut Down...", "system-shutdown", ACT_SHUTDOWN }, { 0, 0, 0 },
    { "Log Out...", "system-log-out", ACT_LOGOUT },
};
static const MItem DMENU[] = {
    { "New Terminal", "utilities-terminal", ACT_TERMINAL },
    { "Search Apps...", "system-search", ACT_LAUNCHER },
    { "Change Wallpaper", "preferences-desktop-wallpaper", ACT_WALLPAPER }, { 0, 0, 0 },
    { "About This yadwOS", "yadwos", ACT_ABOUT },
};

/* yadwOS apps (walizka/yadwos-packages): they run in the yadwOS shell, which installs them on first use */
static const struct { const char *pkg, *name, *desc, *icon; } YADW[] = {
    { "cmatrix", "Matrix", "The Matrix digital rain", "yadw-matrix" },
    { "snake", "Snake", "Snake: arrows or WASD to steer", "yadw-snake" },
    { "sl", "Train", "A steam train drives across", "yadw-app" },
    { "cowsay", "Cowsay", "A cow says what you type", "yadw-app" },
    { "weather", "Weather", "The weather right now", "yadw-app" },
    { "calc", "Calculator", "Type things like (2+3)*4", "yadw-app" },
    { "fortune", "Fortune", "A random fortune", "yadw-app" },
    { "guess", "Guess", "Guess the number from 1 to 100", "yadw-app" },
    { "rps", "Rock Paper Scissors", "Play against JNU", "yadw-app" },
    { "countdown", "Countdown", "A countdown timer", "yadw-app" },
    { "hello", "Hello", "Says hello", "yadw-app" },
    { "ip", "My IP", "Your public IP address", "yadw-app" },
    { "moo", "Moo", "A cow says something", "yadw-app" },
};
#define NYADW (int)(sizeof YADW / sizeof *YADW)

enum { WM_PROTOCOLS, WM_DELETE_WINDOW, WM_STATE, WM_TAKE_FOCUS, WM_CHANGE_STATE,
       NET_SUPPORTED, NET_WM_NAME, NET_ACTIVE_WINDOW, NET_CLIENT_LIST, NET_WM_WINDOW_TYPE,
       T_DOCK, T_DESKTOP, T_SPLASH, T_NOTIFICATION, T_TOOLTIP, T_POPUP_MENU, T_DROPDOWN_MENU, T_COMBO, T_DND,
       NET_WM_STATE, NET_WM_STATE_FULLSCREEN, NET_CLOSE_WINDOW, NET_FRAME_EXTENTS,
       NET_SUPPORTING_WM_CHECK, NET_WM_ICON, MOTIF_WM_HINTS, UTF8_STRING, NATOMS };
static char *ATOM_NAMES[NATOMS] = {
    "WM_PROTOCOLS", "WM_DELETE_WINDOW", "WM_STATE", "WM_TAKE_FOCUS", "WM_CHANGE_STATE",
    "_NET_SUPPORTED", "_NET_WM_NAME", "_NET_ACTIVE_WINDOW", "_NET_CLIENT_LIST", "_NET_WM_WINDOW_TYPE",
    "_NET_WM_WINDOW_TYPE_DOCK", "_NET_WM_WINDOW_TYPE_DESKTOP", "_NET_WM_WINDOW_TYPE_SPLASH",
    "_NET_WM_WINDOW_TYPE_NOTIFICATION", "_NET_WM_WINDOW_TYPE_TOOLTIP", "_NET_WM_WINDOW_TYPE_POPUP_MENU",
    "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU", "_NET_WM_WINDOW_TYPE_COMBO", "_NET_WM_WINDOW_TYPE_DND",
    "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN", "_NET_CLOSE_WINDOW", "_NET_FRAME_EXTENTS",
    "_NET_SUPPORTING_WM_CHECK", "_NET_WM_ICON", "_MOTIF_WM_HINTS", "UTF8_STRING",
};

/* ---------------------------------------------------------------- state */
static Display *dpy;
static int scr, sw, sh, depth, damage_ev, damage_err;
static Window root, overlay, checkwin, bar_in, dock_in, catcher;
static Visual *vis;
static Colormap cmap;
static Atom A[NATOMS];
static Pixmap back;
static cairo_surface_t *backsurf, *wall, *wall_old, *shadow_tpl;
static int tpl_n;
static GC copygc;
static Cursor cur_edge[16], cur_move, cur_ptr;

static Win *wins, **stack;
static int nstack, stack_cap, stack_dirty = 1, dirty = 1, animating;
static double last_paint, frame_dt = 16, start_t0, wall_t0;

static Client *clients, *dying, *focused;
static unsigned long serial_next;
static int cascade;

static Item pins[24], items[48];
static int npins, nitems, nshown_pins, pins_sig;
static double dock_x, dock_w, dock_bx, dock_bw, dock_mx = -1, sep_x, tip_t0;
static int dock_hover, tip_item = -1;

static App *apps;
static int napps, apps_cap;
static char **progs;
static int nprogs;
static double progs_time;

static Icon *icons;
static char term_base[160];
static int term_st;
static int wall_style, catcher_mapped, kb_grabbed, numlock;

static char bar_name[96], bar_prev[96];
static double bar_t0, bar_yhl;
static int bar_hover;

static struct { int active, vis, closing, ymenu, hover, n; double t0, hl; int x, y, w, h; const MItem *it; } menu;
static struct { int active, vis, closing, sel, nr; double t0, hl, h; char text[64]; Result r[7]; } L;
static struct { int active, vis, closing, kind, hover; double t0, hl; } D;
static struct { int active, vis, closing, n, idx; double t0, hl; Client *list[12]; } S;
static struct { int on, kind; double x, y, w, h, a; double t[4]; } snapv;

static enum { DRAG_NONE, DRAG_MOVE, DRAG_RESIZE } drag;
static Client *drag_c;
static int drag_px, drag_py, drag_x, drag_y, drag_w, drag_h, drag_edge, drag_snap;
static int light_c_btn = -1;
static Client *light_c;
static Time last_click;
static Client *last_click_c;

/* ---------------------------------------------------------------- prototypes */
static void focus(Client *c);
static void rebuild_dock(void);
static void overlays_sync(void);
static void close_menu(void);
static void open_launcher(void);
static void close_launcher(void);
static void draw_frame(Client *c);
static void act(int a);

/* ---------------------------------------------------------------- small helpers */
static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}
static double clamp01(double t) { return t < 0 ? 0 : t > 1 ? 1 : t; }
static double ease_out(double t) { t = clamp01(t); return 1 - (1 - t) * (1 - t) * (1 - t); }
static double ease_in_out(double t) { t = clamp01(t); return t < .5 ? 4 * t * t * t : 1 - pow(-2 * t + 2, 3) / 2; }
static double lerp(double a, double b, double t) { return a + (b - a) * t; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void approach(double *v, double target, double tau) {
    *v += (target - *v) * (1 - exp(-frame_dt / tau));
    double eps = 0.002 * (fabs(target) > 1 ? fabs(target) : 1);
    if (fabs(target - *v) < eps) *v = target;
    else animating = 1;
}

static int xerror(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }  /* windows come and go */
static int other_wm;
static int wm_check(Display *d, XErrorEvent *e) { (void)d; (void)e; other_wm = 1; return 0; }

static void spawn(const char *cmd) {
    if (!cmd || !cmd[0]) return;
    if (fork() == 0) {
        setsid();
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
}

static int in_path(const char *cmd) {
    char prog[128], buf[512];
    while (*cmd == ' ') cmd++;
    size_t n = strcspn(cmd, " ");
    if (!n || n >= sizeof prog) return 0;
    memcpy(prog, cmd, n);
    prog[n] = 0;
    if (strchr(prog, '/')) return access(prog, X_OK) == 0;
    const char *path = getenv("PATH");
    char *p = strdup(path ? path : "/bin:/usr/bin:/usr/local/bin"), *save = NULL;
    int found = 0;
    for (char *d = strtok_r(p, ":", &save); d && !found; d = strtok_r(NULL, ":", &save)) {
        snprintf(buf, sizeof buf, "%s/%s", d, prog);
        found = access(buf, X_OK) == 0;
    }
    free(p);
    return found;
}

/* 'single quotes' for sh */
static void shquote(const char *s, char *out, size_t n) {
    size_t o = 0;
    if (n < 3) { if (n) out[0] = 0; return; }
    out[o++] = '\'';
    for (; *s && o + 5 < n; s++) {
        if (*s == '\'') { memcpy(out + o, "'\\''", 4); o += 4; }
        else out[o++] = *s;
    }
    out[o++] = '\'';
    out[o] = 0;
}

/* a terminal command: optional window class, optional shell command to run inside */
static void term_cmd(char *out, size_t n, const char *cls, const char *inner) {
    char q[700] = "";
    if (inner) shquote(inner, q, sizeof q);
    if (term_st)
        snprintf(out, n, "%s%s%s%s%s", term_base, cls ? " -c " : "", cls ? cls : "", inner ? " -e sh -c " : "", q);
    else
        snprintf(out, n, "%s%s%s%s%s", term_base, cls ? " -class " : "", cls ? cls : "", inner ? " -e sh -c " : "", q);
}

static int safe_word(const char *s) {
    if (!*s) return 0;
    for (; *s; s++)
        if (!(isalnum((unsigned char)*s) || *s == '-' || *s == '_' || *s == '.' || *s == '+')) return 0;
    return 1;
}

static int ci_has(const char *hay, const char *needle) {   /* 3 prefix, 2 word start, 1 inside, 0 no */
    size_t n = strlen(needle);
    if (!n) return 0;
    if (!strncasecmp(hay, needle, n)) return 3;
    for (const char *p = hay + 1; *p; p++)
        if (!strncasecmp(p, needle, n)) return (p[-1] == ' ' || p[-1] == '-' || p[-1] == '_') ? 2 : 1;
    return 0;
}

static void lower(const char *s, char *out, size_t n) {
    size_t i = 0;
    for (; s[i] && i + 1 < n; i++) out[i] = tolower((unsigned char)s[i]);
    out[i] = 0;
}

/* ---------------------------------------------------------------- drawing helpers */
static void col(cairo_t *cr, unsigned c, double a) {
    cairo_set_source_rgba(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0, a);
}

static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    if (r < 0) r = 0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

static PangoLayout *layout(cairo_t *cr, const char *font, const char *s, int maxw) {
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string(font);
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(l, s, -1);
    if (maxw > 0) {
        pango_layout_set_width(l, maxw * PANGO_SCALE);
        pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    }
    return l;
}

/* draws text vertically centered on cy; align 0 left of x, 1 centered on x, 2 right of x. Returns its width. */
static int text(cairo_t *cr, const char *font, const char *s, double x, double cy, int maxw, int align, unsigned c, double a) {
    if (!s || !s[0] || a <= 0.003) return 0;
    PangoLayout *l = layout(cr, font, s, maxw);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    double tx = align == 1 ? x - w / 2.0 : align == 2 ? x - w : x;
    col(cr, c, a);
    cairo_move_to(cr, round(tx), round(cy - h / 2.0));
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
    return w;
}

static int text_w(const char *font, const char *s) {
    static cairo_surface_t *ms;
    static cairo_t *mc;
    if (!mc) { ms = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4); mc = cairo_create(ms); }
    PangoLayout *l = layout(mc, font, s, 0);
    int w, h;
    pango_layout_get_pixel_size(l, &w, &h);
    g_object_unref(l);
    return w;
}

/* copy an image surface to the X server, so painting it every frame is cheap */
static cairo_surface_t *to_server(cairo_surface_t *img, int w, int h, cairo_content_t content) {
    cairo_surface_t *s = cairo_surface_create_similar(backsurf, content, w, h);
    cairo_t *cr = cairo_create(s);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(cr, img, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    return s;
}

/* soft shadow: a blurred rounded square, cut into nine pieces and stretched around any rectangle */
static void make_shadow(void) {
    int core = 2 * RADIUS + 2 * SB + 2;
    tpl_n = core + 2 * SB;
    cairo_surface_t *a8 = cairo_image_surface_create(CAIRO_FORMAT_A8, tpl_n, tpl_n);
    cairo_t *cr = cairo_create(a8);
    rrect(cr, SB, SB, core, core, RADIUS);
    cairo_set_source_rgba(cr, 0, 0, 0, 1);
    cairo_fill(cr);
    cairo_destroy(cr);
    cairo_surface_flush(a8);
    unsigned char *d = cairo_image_surface_get_data(a8);
    int stride = cairo_image_surface_get_stride(a8), r = SB / 3, n = tpl_n;
    unsigned char *tmp = malloc(n);
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < n; y++) {
            unsigned char *row = d + y * stride;
            int sum = 0;
            for (int x = -r; x <= r; x++) sum += row[clampi(x, 0, n - 1)];
            for (int x = 0; x < n; x++) {
                tmp[x] = sum / (2 * r + 1);
                sum += row[clampi(x + r + 1, 0, n - 1)] - row[clampi(x - r, 0, n - 1)];
            }
            memcpy(row, tmp, n);
        }
        for (int x = 0; x < n; x++) {
            int sum = 0;
            for (int y = -r; y <= r; y++) sum += d[clampi(y, 0, n - 1) * stride + x];
            for (int y = 0; y < n; y++) {
                tmp[y] = sum / (2 * r + 1);
                sum += d[clampi(y + r + 1, 0, n - 1) * stride + x] - d[clampi(y - r, 0, n - 1) * stride + x];
            }
            for (int y = 0; y < n; y++) d[y * stride + x] = tmp[y];
        }
    }
    free(tmp);
    cairo_surface_mark_dirty(a8);
    shadow_tpl = cairo_surface_create_similar(backsurf, CAIRO_CONTENT_COLOR_ALPHA, n, n);
    cr = cairo_create(shadow_tpl);
    cairo_set_source_rgba(cr, 0, 0, 0, 1);
    cairo_mask_surface(cr, a8, 0, 0);
    cairo_destroy(cr);
    cairo_surface_destroy(a8);
}

static void slice(cairo_t *cr, double sx, double sy, double sw_, double sh_, double dx, double dy, double dw, double dh, double a) {
    if (dw <= 0 || dh <= 0) return;
    cairo_save(cr);
    cairo_rectangle(cr, dx, dy, dw, dh);
    cairo_clip(cr);
    cairo_translate(cr, dx, dy);
    cairo_scale(cr, dw / sw_, dh / sh_);
    cairo_set_source_surface(cr, shadow_tpl, -sx, -sy);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_paint_with_alpha(cr, a);
    cairo_restore(cr);
}

static void draw_shadow(cairo_t *cr, double x, double y, double w, double h, double a) {
    if (a <= 0.01 || w < 2 || h < 2) return;
    double X = x - SB, Y = y - SB + SY, W = w + 2 * SB, H = h + 2 * SB;
    int n = tpl_n, cs = n / 2;
    if (W < 2 * cs || H < 2 * cs) { slice(cr, 0, 0, n, n, X, Y, W, H, a); return; }
    slice(cr, 0, 0, cs, cs, X, Y, cs, cs, a);
    slice(cr, n - cs, 0, cs, cs, X + W - cs, Y, cs, cs, a);
    slice(cr, 0, n - cs, cs, cs, X, Y + H - cs, cs, cs, a);
    slice(cr, n - cs, n - cs, cs, cs, X + W - cs, Y + H - cs, cs, cs, a);
    slice(cr, cs - 1, 0, 2, cs, X + cs, Y, W - 2 * cs, cs, a);
    slice(cr, cs - 1, n - cs, 2, cs, X + cs, Y + H - cs, W - 2 * cs, cs, a);
    slice(cr, 0, cs - 1, cs, 2, X, Y + cs, cs, H - 2 * cs, a);
    slice(cr, n - cs, cs - 1, cs, 2, X + W - cs, Y + cs, cs, H - 2 * cs, a);
}

/* paint part (sx,sy,sw,sh) of a surface into the rounded rectangle (dx,dy,dw,dh) */
static void blit_part(cairo_t *cr, cairo_surface_t *s, double sx, double sy, double sw_, double sh_,
                      double dx, double dy, double dw, double dh, double r, double a,
                      double cx, double cy, double cw, double ch, int round) {
    cairo_save(cr);
    cairo_rectangle(cr, cx, cy, cw, ch);
    cairo_clip(cr);
    if (round) { rrect(cr, dx, dy, dw, dh, r); cairo_clip(cr); }
    cairo_translate(cr, dx, dy);
    cairo_scale(cr, dw / sw_, dh / sh_);
    cairo_set_source_surface(cr, s, -sx, -sy);
    int exact = fabs(dw - sw_) < 0.5 && fabs(dh - sh_) < 0.5;
    cairo_pattern_set_filter(cairo_get_source(cr), exact ? CAIRO_FILTER_FAST : CAIRO_FILTER_GOOD);
    if (a >= 0.999) cairo_paint(cr);
    else cairo_paint_with_alpha(cr, a);
    cairo_restore(cr);
}

static void blit(cairo_t *cr, cairo_surface_t *s, double sx, double sy, double sw_, double sh_,
                 double dx, double dy, double dw, double dh, double r, double a) {
    if (!s || sw_ <= 0 || sh_ <= 0 || dw < 1 || dh < 1 || a <= 0.003) return;
    if (r > 0 && dh > 2 * r + 2) {      /* only the corners need the (slower) rounded clip */
        blit_part(cr, s, sx, sy, sw_, sh_, dx, dy, dw, dh, r, a, dx, dy + r, dw, dh - 2 * r, 0);
        blit_part(cr, s, sx, sy, sw_, sh_, dx, dy, dw, dh, r, a, dx, dy, dw, r, 1);
        blit_part(cr, s, sx, sy, sw_, sh_, dx, dy, dw, dh, r, a, dx, dy + dh - r, dw, r, 1);
    } else {
        blit_part(cr, s, sx, sy, sw_, sh_, dx, dy, dw, dh, r, a, dx, dy, dw, dh, r > 0);
    }
}

static void panel(cairo_t *cr, double x, double y, double w, double h, double r, double a) {
    draw_shadow(cr, x, y, w, h, 0.5 * a);
    rrect(cr, x, y, w, h, r);
    col(cr, 0x22262d, 0.95 * a);
    cairo_fill(cr);
    rrect(cr, x + 0.5, y + 0.5, w - 1, h - 1, r);
    col(cr, 0xffffff, 0.11 * a);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

static void y_logo(cairo_t *cr, double cx, double cy, double s, unsigned c, double a) {
    cairo_save(cr);
    col(cr, c, a);
    cairo_set_line_width(cr, s * 0.36);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to(cr, cx - s, cy - s);
    cairo_line_to(cr, cx, cy + 0.05 * s);
    cairo_line_to(cr, cx + s, cy - s);
    cairo_move_to(cr, cx, cy);
    cairo_line_to(cr, cx, cy + s * 1.05);
    cairo_stroke(cr);
    cairo_restore(cr);
}

/* ---------------------------------------------------------------- icons */
static Icon *icache_find(const char *key) {
    for (Icon *i = icons; i; i = i->next) if (!strcmp(i->key, key)) return i;
    return NULL;
}

static cairo_surface_t *icache_put(const char *key, cairo_surface_t *s) {
    Icon *i = calloc(1, sizeof *i);
    snprintf(i->key, sizeof i->key, "%s", key);
    i->s = s;
    i->next = icons;
    icons = i;
    return s;
}

static void icache_forget(const char *prefix) {
    size_t n = strlen(prefix);
    for (Icon **p = &icons; *p;) {
        if (!strncmp((*p)->key, prefix, n)) {
            Icon *d = *p;
            *p = d->next;
            if (d->s) cairo_surface_destroy(d->s);
            free(d);
        } else {
            p = &(*p)->next;
        }
    }
}

static int find_icon_path(const char *name, char *out, size_t n) {
    if (!name || !name[0]) return 0;
    if (name[0] == '/') { snprintf(out, n, "%s", name); return access(out, R_OK) == 0; }
    const char *share = getenv("YADWDE_SHARE") ? getenv("YADWDE_SHARE") : SHARE;
    const char *exts[] = { "svg", "png" };
    for (int e = 0; e < 2; e++) {
        snprintf(out, n, "%s/icons/%s.%s", share, name, exts[e]);
        if (!access(out, R_OK)) return 1;
    }
    const char *bases[] = { "/usr/local/share/icons", "/usr/share/icons" };
    const char *themes[] = { "yadw", "Papirus-Dark", "Papirus", "Adwaita", "hicolor" };
    const char *sizes[] = { "64x64", "scalable", "128x128", "96x96", "256x256", "48x48", "32x32", "24x24", "22x22", "16x16" };
    const char *cats[] = { "apps", "places", "devices", "categories", "mimetypes", "actions", "status" };
    for (int b = 0; b < 2; b++)
        for (int t = 0; t < 5; t++) {
            snprintf(out, n, "%s/%s", bases[b], themes[t]);
            if (access(out, R_OK)) continue;
            for (int s = 0; s < 10; s++)
                for (int c = 0; c < 7; c++)
                    for (int e = 0; e < 2; e++) {
                        snprintf(out, n, "%s/%s/%s/%s/%s.%s", bases[b], themes[t], sizes[s], cats[c], name, exts[e]);
                        if (!access(out, R_OK)) return 1;
                    }
        }
    const char *pix[] = { "/usr/local/share/pixmaps", "/usr/share/pixmaps" };
    for (int b = 0; b < 2; b++) {
        snprintf(out, n, "%s/%s", pix[b], name);
        if (strchr(name, '.') && !access(out, R_OK)) return 1;
        for (int e = 0; e < 2; e++) {
            snprintf(out, n, "%s/%s.%s", pix[b], name, exts[e]);
            if (!access(out, R_OK)) return 1;
        }
    }
    return 0;
}

static cairo_surface_t *load_icon_file(const char *path, int size) {
    cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
    cairo_t *cr = cairo_create(img);
    int ok = 0;
    size_t l = strlen(path);
    if (l > 4 && !strcasecmp(path + l - 4, ".svg")) {
        GError *err = NULL;
        RsvgHandle *h = rsvg_handle_new_from_file(path, &err);
        if (h) {
            RsvgRectangle vp = { 0, 0, size, size };
            ok = rsvg_handle_render_document(h, cr, &vp, &err);
            g_object_unref(h);
        }
        if (err) g_error_free(err);
    } else if (l > 4 && !strcasecmp(path + l - 4, ".png")) {
        cairo_surface_t *png = cairo_image_surface_create_from_png(path);
        if (cairo_surface_status(png) == CAIRO_STATUS_SUCCESS) {
            int pw = cairo_image_surface_get_width(png), ph = cairo_image_surface_get_height(png);
            if (pw > 0 && ph > 0) {
                double s = (double)size / (pw > ph ? pw : ph);
                cairo_translate(cr, (size - pw * s) / 2, (size - ph * s) / 2);
                cairo_scale(cr, s, s);
                cairo_set_source_surface(cr, png, 0, 0);
                cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
                cairo_paint(cr);
                ok = 1;
            }
        }
        cairo_surface_destroy(png);
    }
    cairo_destroy(cr);
    cairo_surface_t *s = ok ? to_server(img, size, size, CAIRO_CONTENT_COLOR_ALPHA) : NULL;
    cairo_surface_destroy(img);
    return s;
}

static cairo_surface_t *generic_icon(int size) {
    cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
    cairo_t *cr = cairo_create(img);
    double u = size / 64.0;
    cairo_pattern_t *g = cairo_pattern_create_linear(0, 4 * u, 0, 60 * u);
    cairo_pattern_add_color_stop_rgb(g, 0, 0.42, 0.47, 0.54);
    cairo_pattern_add_color_stop_rgb(g, 1, 0.25, 0.28, 0.33);
    rrect(cr, 4 * u, 4 * u, 56 * u, 56 * u, 13 * u);
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
    rrect(cr, 16 * u, 19 * u, 32 * u, 26 * u, 4 * u);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.9);
    cairo_set_line_width(cr, 3 * u);
    cairo_stroke(cr);
    cairo_rectangle(cr, 16 * u, 19 * u, 32 * u, 6 * u);
    cairo_fill(cr);
    cairo_destroy(cr);
    cairo_surface_t *s = to_server(img, size, size, CAIRO_CONTENT_COLOR_ALPHA);
    cairo_surface_destroy(img);
    return s;
}

static cairo_surface_t *icon_try(const char *name, int size) {
    if (!name || !name[0]) return NULL;
    char key[200], path[512];
    snprintf(key, sizeof key, "%s@%d", name, size);
    Icon *i = icache_find(key);
    if (i) return i->s;
    cairo_surface_t *s = find_icon_path(name, path, sizeof path) ? load_icon_file(path, size) : NULL;
    return icache_put(key, s);
}

static cairo_surface_t *icon_get(const char *name, int size) {
    cairo_surface_t *s = icon_try(name, size);
    if (!s) s = icon_try("application-x-executable", size);
    if (!s) {
        char key[64];
        snprintf(key, sizeof key, "@generic@%d", size);
        Icon *i = icache_find(key);
        s = i ? i->s : icache_put(key, generic_icon(size));
    }
    return s;
}

static void draw_icon(cairo_t *cr, cairo_surface_t *s, double x, double y, double size, double a) {
    if (!s || size < 1 || a <= 0.003) return;
    int iw = cairo_xlib_surface_get_width(s);
    if (iw <= 0) return;
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, size / iw, size / iw);
    cairo_set_source_surface(cr, s, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), fabs(size - iw) < 0.5 ? CAIRO_FILTER_FAST : CAIRO_FILTER_GOOD);
    cairo_paint_with_alpha(cr, a);
    cairo_restore(cr);
}

/* ---------------------------------------------------------------- .desktop apps */
static void parse_desktop(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    App a;
    memset(&a, 0, sizeof a);
    int in = 0, ok = 1, isapp = 0;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '[') { in = !strcmp(line, "[Desktop Entry]"); continue; }
        if (!in) continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        while (*k == ' ') k++;
        for (char *e = k + strlen(k); e > k && e[-1] == ' '; ) *--e = 0;
        while (*v == ' ') v++;
        if (!strcmp(k, "Name")) snprintf(a.name, sizeof a.name, "%s", v);
        else if (!strcmp(k, "Exec")) snprintf(a.exec, sizeof a.exec, "%s", v);
        else if (!strcmp(k, "Icon")) snprintf(a.icon, sizeof a.icon, "%s", v);
        else if (!strcmp(k, "StartupWMClass")) snprintf(a.wmclass, sizeof a.wmclass, "%s", v);
        else if (!strcmp(k, "Type")) isapp = !strcmp(v, "Application");
        else if ((!strcmp(k, "NoDisplay") || !strcmp(k, "Hidden")) && !strcmp(v, "true")) ok = 0;
        else if (!strcmp(k, "Terminal")) a.terminal = !strcmp(v, "true");
        else if (!strcmp(k, "OnlyShowIn")) ok = 0;
        else if (!strcmp(k, "TryExec") && !in_path(v)) ok = 0;
    }
    fclose(f);
    if (!ok || !isapp || !a.name[0] || !a.exec[0]) return;
    char clean[400];                        /* drop the %f %U ... field codes */
    size_t o = 0;
    for (const char *p = a.exec; *p && o + 1 < sizeof clean; p++) {
        if (*p == '%') {
            if (p[1] == '%') clean[o++] = '%';
            if (p[1]) p++;
            continue;
        }
        clean[o++] = *p;
    }
    while (o && clean[o - 1] == ' ') o--;
    clean[o] = 0;
    snprintf(a.exec, sizeof a.exec, "%s", clean);
    if (!in_path(a.exec)) return;
    for (int i = 0; i < napps; i++) if (!strcmp(apps[i].name, a.name)) return;
    if (napps == apps_cap) {
        apps_cap = apps_cap ? apps_cap * 2 : 64;
        apps = realloc(apps, apps_cap * sizeof *apps);
    }
    apps[napps++] = a;
}

static void load_apps(void) {
    napps = 0;
    char hdir[512];
    snprintf(hdir, sizeof hdir, "%s/.local/share/applications", getenv("HOME") ? getenv("HOME") : "/");
    const char *dirs[] = { hdir, "/usr/local/share/applications", "/usr/share/applications" };
    for (int i = 0; i < 3; i++) {
        DIR *d = opendir(dirs[i]);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            size_t l = strlen(e->d_name);
            if (l < 9 || strcmp(e->d_name + l - 8, ".desktop")) continue;
            char path[1024];
            snprintf(path, sizeof path, "%s/%s", dirs[i], e->d_name);
            parse_desktop(path);
        }
        if (d) closedir(d);
    }
}

static App *app_by_class(const char *cls) {
    if (!cls || !cls[0]) return NULL;
    char lc[64];
    lower(cls, lc, sizeof lc);
    for (int i = 0; i < napps; i++) if (apps[i].wmclass[0] && !strcasecmp(apps[i].wmclass, cls)) return &apps[i];
    for (int i = 0; i < napps; i++) {
        char prog[128];
        size_t n = strcspn(apps[i].exec, " ");
        if (n >= sizeof prog) continue;
        memcpy(prog, apps[i].exec, n);
        prog[n] = 0;
        const char *base = strrchr(prog, '/') ? strrchr(prog, '/') + 1 : prog;
        if (!strcasecmp(base, lc) || !strcasecmp(apps[i].icon, lc)) return &apps[i];
    }
    return NULL;
}

static int prog_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void load_progs(void) {
    double now = now_ms();
    if (progs && now - progs_time < 30000) return;
    for (int i = 0; i < nprogs; i++) free(progs[i]);
    free(progs);
    progs = NULL;
    nprogs = 0;
    progs_time = now;
    const char *dirs[] = { "/usr/local/bin", "/usr/bin", "/bin", "/usr/local/sbin", "/usr/sbin", "/sbin" };
    int cap = 1024;
    progs = malloc(cap * sizeof *progs);
    for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
        DIR *d = opendir(dirs[i]);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (e->d_name[0] == '.' || !safe_word(e->d_name)) continue;
            if (nprogs == cap) { cap *= 2; progs = realloc(progs, cap * sizeof *progs); }
            progs[nprogs++] = strdup(e->d_name);
        }
        if (d) closedir(d);
    }
    qsort(progs, nprogs, sizeof *progs, prog_cmp);
    int o = 0;                               /* drop duplicates */
    for (int i = 0; i < nprogs; i++) {
        if (o && !strcmp(progs[o - 1], progs[i])) { free(progs[i]); continue; }
        progs[o++] = progs[i];
    }
    nprogs = o;
}

/* ---------------------------------------------------------------- compositor: windows */
static Win *win_find(Window id) {
    for (Win *w = wins; w; w = w->next) if (w->id == id) return w;
    return NULL;
}

static void win_release(Win *w) {
    if (w->surf) { cairo_surface_destroy(w->surf); w->surf = NULL; }
    if (w->pix) { XFreePixmap(dpy, w->pix); w->pix = 0; }
}

static Win *win_add(Window id) {
    if (id == overlay || id == root) return NULL;
    Win *w = win_find(id);
    if (w) return w;
    XWindowAttributes a;
    if (!XGetWindowAttributes(dpy, id, &a)) return NULL;
    w = calloc(1, sizeof *w);
    w->id = id;
    w->x = a.x; w->y = a.y; w->w = a.width; w->h = a.height; w->bw = a.border_width;
    w->mapped = a.map_state == IsViewable;
    w->ovr = a.override_redirect;
    w->io = a.class == InputOutput;
    if (w->io) {
        w->fmt = XRenderFindVisualFormat(dpy, a.visual);
        if (w->fmt) XDamageCreate(dpy, id, XDamageReportNonEmpty);
        else w->io = 0;
    }
    w->next = wins;
    wins = w;
    stack_dirty = dirty = 1;
    return w;
}

static void win_remove(Window id) {
    for (Win **p = &wins; *p; p = &(*p)->next)
        if ((*p)->id == id) {
            Win *w = *p;
            *p = w->next;
            win_release(w);
            free(w);
            stack_dirty = dirty = 1;
            return;
        }
}

static cairo_surface_t *win_surface(Win *w) {
    if (!w || !w->mapped || !w->io) return NULL;
    if (!w->surf) {
        w->pix = XCompositeNameWindowPixmap(dpy, w->id);
        w->surf = cairo_xlib_surface_create_with_xrender_format(dpy, w->pix, DefaultScreenOfDisplay(dpy), w->fmt,
                                                                w->w + 2 * w->bw, w->h + 2 * w->bw);
    }
    return w->surf;
}

static void restack(void) {
    Window r, p, *kids = NULL;
    unsigned int n = 0;
    if (!XQueryTree(dpy, root, &r, &p, &kids, &n)) return;
    if ((int)n > stack_cap) {
        stack_cap = n + 64;
        stack = realloc(stack, stack_cap * sizeof *stack);
    }
    nstack = 0;
    for (unsigned int i = 0; i < n; i++) {
        Win *w = win_find(kids[i]);
        if (w) stack[nstack++] = w;
    }
    if (kids) XFree(kids);
    stack_dirty = 0;
}

/* ---------------------------------------------------------------- clients: basics */
static void frame_rect(Client *c, int *x, int *y, int *w, int *h) {
    *x = c->x - c->bw - c->m;
    *y = c->y - c->th - c->m;
    *w = c->w + 2 * (c->bw + c->m);
    *h = c->h + c->th + c->bw + 2 * c->m;
}

static void vis_rect(Client *c, double r[4]) {
    r[0] = c->x - c->bw;
    r[1] = c->y - c->th;
    r[2] = c->w + 2 * c->bw;
    r[3] = c->h + c->th + c->bw;
}

static Client *find_client(Window w) {
    for (Client *c = clients; c; c = c->next) if (c->win == w || c->frame == w) return c;
    return NULL;
}

static Client *client_by_frame(Window f) {
    for (Client *c = clients; c; c = c->next) if (c->frame == f) return c;
    for (Client *c = dying; c; c = c->next) if (c->frame == f) return c;
    return NULL;
}

static void work_area(int *x, int *y, int *w, int *h) {
    *x = 0;
    *y = BAR_H;
    *w = sw;
    *h = sh - BAR_H - DOCK_RES;
}

static void max_rect(double r[4]) {
    int x, y, w, h;
    work_area(&x, &y, &w, &h);
    r[0] = x + GAP; r[1] = y + GAP; r[2] = w - 2 * GAP; r[3] = h - 2 * GAP;
}

static void set_deco(Client *c) {
    if (c->full) { c->th = c->bw = c->m = 0; return; }
    c->th = c->deco ? TH : 0;
    c->bw = c->deco ? BW : 0;
    c->m = MARGIN;
}

static void send_configure(Client *c) {
    XConfigureEvent ce;
    memset(&ce, 0, sizeof ce);
    ce.type = ConfigureNotify;
    ce.display = dpy;
    ce.event = c->win;
    ce.window = c->win;
    ce.x = c->x;
    ce.y = c->y;
    ce.width = c->w;
    ce.height = c->h;
    ce.above = None;
    XSendEvent(dpy, c->win, False, StructureNotifyMask, (XEvent *)&ce);
}

static void place(Client *c) {
    int fx, fy, fw, fh;
    frame_rect(c, &fx, &fy, &fw, &fh);
    XMoveResizeWindow(dpy, c->frame, fx, fy, fw > 0 ? fw : 1, fh > 0 ? fh : 1);
    XMoveResizeWindow(dpy, c->win, c->m + c->bw, c->m + c->th, c->w > 0 ? c->w : 1, c->h > 0 ? c->h : 1);
    send_configure(c);
    dirty = 1;
}

static void apply_limits(Client *c, int *w, int *h) {
    int mw = c->minw > 80 ? c->minw : 80, mh = c->minh > 40 ? c->minh : 40;
    if (*w < mw) *w = mw;
    if (*h < mh) *h = mh;
    if (c->maxw && *w > c->maxw) *w = c->maxw;
    if (c->maxh && *h > c->maxh) *h = c->maxh;
}

static void set_wm_state(Client *c, long state) {
    long data[2] = { state, None };
    XChangeProperty(dpy, c->win, A[WM_STATE], A[WM_STATE], 32, PropModeReplace, (unsigned char *)data, 2);
}

static void set_frame_extents(Client *c) {
    long e[4] = { c->bw, c->bw, c->th ? c->th : c->bw, c->bw };
    XChangeProperty(dpy, c->win, A[NET_FRAME_EXTENTS], XA_CARDINAL, 32, PropModeReplace, (unsigned char *)e, 4);
}

static void client_list(void) {
    Window ws[256];
    int n = 0;
    for (Client *c = clients; c && n < 256; c = c->next) ws[n++] = c->win;
    XChangeProperty(dpy, root, A[NET_CLIENT_LIST], XA_WINDOW, 32, PropModeReplace, (unsigned char *)ws, n);
}

static Atom first_atom(Window w, Atom prop) {
    Atom type, res = None;
    int fmt;
    unsigned long n = 0, after;
    unsigned char *p = NULL;
    if (XGetWindowProperty(dpy, w, prop, 0, 1, False, XA_ATOM, &type, &fmt, &n, &after, &p) == Success && p && n)
        res = *(Atom *)p;
    if (p) XFree(p);
    return res;
}

static int has_atom(Window w, Atom prop, Atom want) {
    Atom type;
    int fmt, found = 0;
    unsigned long n = 0, after;
    unsigned char *p = NULL;
    if (XGetWindowProperty(dpy, w, prop, 0, 64, False, XA_ATOM, &type, &fmt, &n, &after, &p) == Success && p)
        for (unsigned long i = 0; i < n; i++) if (((Atom *)p)[i] == want) found = 1;
    if (p) XFree(p);
    return found;
}

static void update_title(Client *c) {
    XTextProperty tp;
    c->title[0] = 0;
    if (!XGetTextProperty(dpy, c->win, &tp, A[NET_WM_NAME]) || !tp.nitems) {
        if (!XGetTextProperty(dpy, c->win, &tp, XA_WM_NAME)) return;
    }
    if (!tp.value) return;
    if (tp.encoding == A[UTF8_STRING] || tp.encoding == XA_STRING) {
        snprintf(c->title, sizeof c->title, "%s", (char *)tp.value);
    } else {
        char **list = NULL;
        int n = 0;
        if (Xutf8TextPropertyToTextList(dpy, &tp, &list, &n) >= Success && n > 0 && list && list[0])
            snprintf(c->title, sizeof c->title, "%s", list[0]);
        if (list) XFreeStringList(list);
    }
    XFree(tp.value);
}

static void update_class(Client *c) {
    XClassHint ch = { 0, 0 };
    if (XGetClassHint(dpy, c->win, &ch)) {
        snprintf(c->cls, sizeof c->cls, "%s", ch.res_class ? ch.res_class : "");
        snprintf(c->inst, sizeof c->inst, "%s", ch.res_name ? ch.res_name : "");
        if (ch.res_name) XFree(ch.res_name);
        if (ch.res_class) XFree(ch.res_class);
    }
}

static void update_hints(Client *c) {
    XSizeHints h;
    long supplied;
    c->minw = c->minh = c->maxw = c->maxh = 0;
    if (XGetWMNormalHints(dpy, c->win, &h, &supplied)) {
        if (h.flags & PMinSize) { c->minw = h.min_width; c->minh = h.min_height; }
        else if (h.flags & PBaseSize) { c->minw = h.base_width; c->minh = h.base_height; }
        if (h.flags & PMaxSize) { c->maxw = h.max_width; c->maxh = h.max_height; }
    }
    c->fixed = c->maxw && c->maxh && c->maxw == c->minw && c->maxh == c->minh;
    XWMHints *wh = XGetWMHints(dpy, c->win);
    c->no_input = 0;
    if (wh) {
        if (wh->flags & InputHint) c->no_input = !wh->input;
        XFree(wh);
    }
}

static void update_protocols(Client *c) {
    Atom *p;
    int n;
    c->take_focus = c->can_delete = 0;
    if (XGetWMProtocols(dpy, c->win, &p, &n)) {
        for (int i = 0; i < n; i++) {
            if (p[i] == A[WM_TAKE_FOCUS]) c->take_focus = 1;
            if (p[i] == A[WM_DELETE_WINDOW]) c->can_delete = 1;
        }
        XFree(p);
    }
}

static void read_motif(Client *c) {
    Atom type;
    int fmt;
    unsigned long n = 0, after;
    unsigned char *p = NULL;
    if (XGetWindowProperty(dpy, c->win, A[MOTIF_WM_HINTS], 0, 5, False, AnyPropertyType, &type, &fmt, &n, &after, &p) == Success
        && p && fmt == 32 && n >= 3) {
        long *h = (long *)p;
        if ((h[0] & 2) && h[2] == 0) c->deco = 0;
    }
    if (p) XFree(p);
}

static void send_protocol(Client *c, Atom proto) {
    XEvent e;
    memset(&e, 0, sizeof e);
    e.xclient.type = ClientMessage;
    e.xclient.window = c->win;
    e.xclient.message_type = A[WM_PROTOCOLS];
    e.xclient.format = 32;
    e.xclient.data.l[0] = (long)proto;
    e.xclient.data.l[1] = CurrentTime;
    XSendEvent(dpy, c->win, False, NoEventMask, &e);
}

static void close_client(Client *c) {
    if (!c) return;
    if (c->can_delete) send_protocol(c, A[WM_DELETE_WINDOW]);
    else XKillClient(dpy, c->win);
}

static void app_name(Client *c, char *out, size_t n) {
    if (!c) { snprintf(out, n, "Desktop"); return; }
    for (int i = 0; i < npins; i++)
        if (pins[i].cls[0] && !strcasecmp(pins[i].cls, c->cls)) { snprintf(out, n, "%s", pins[i].name); return; }
    App *a = app_by_class(c->cls);
    if (a) { snprintf(out, n, "%s", a->name); return; }
    if (!strncasecmp(c->cls, "st", 2) || !strcasecmp(c->cls, "xterm") || !strcasecmp(c->cls, "yadw-term")) { snprintf(out, n, "Terminal"); return; }
    snprintf(out, n, "%s", c->cls[0] ? c->cls : c->title[0] ? c->title : "App");
    out[0] = toupper((unsigned char)out[0]);
}

static cairo_surface_t *wm_icon(Client *c, int size) {
    char key[64];
    snprintf(key, sizeof key, "#%lx@%d", c->win, size);
    Icon *ic = icache_find(key);
    if (ic) return ic->s;
    cairo_surface_t *res = NULL;
    Atom type;
    int fmt;
    unsigned long n = 0, after;
    unsigned char *p = NULL;
    if (XGetWindowProperty(dpy, c->win, A[NET_WM_ICON], 0, 1L << 20, False, XA_CARDINAL, &type, &fmt, &n, &after, &p) == Success
        && p && fmt == 32 && n > 2) {
        unsigned long *d = (unsigned long *)p, bw = 0, bh = 0, *best = NULL;
        for (unsigned long i = 0; i + 2 <= n;) {
            unsigned long w = d[i], h = d[i + 1];
            if (!w || !h || w > 1024 || h > 1024 || i + 2 + w * h > n) break;
            int better = !best || (bw < (unsigned long)size ? w > bw : (w >= (unsigned long)size && w < bw));
            if (better) { best = d + i + 2; bw = w; bh = h; }
            i += 2 + w * h;
        }
        if (best) {
            cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bw, bh);
            cairo_surface_flush(img);
            unsigned char *data = cairo_image_surface_get_data(img);
            int stride = cairo_image_surface_get_stride(img);
            for (unsigned long y = 0; y < bh; y++)
                for (unsigned long x = 0; x < bw; x++) {
                    unsigned long v = best[y * bw + x];
                    unsigned a = (v >> 24) & 255, r = (v >> 16) & 255, g = (v >> 8) & 255, b = v & 255;
                    r = r * a / 255; g = g * a / 255; b = b * a / 255;
                    ((unsigned int *)(data + y * stride))[x] = (a << 24) | (r << 16) | (g << 8) | b;
                }
            cairo_surface_mark_dirty(img);
            cairo_surface_t *sc = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
            cairo_t *cr = cairo_create(sc);
            double s = (double)size / (bw > bh ? bw : bh);
            cairo_translate(cr, (size - bw * s) / 2, (size - bh * s) / 2);
            cairo_scale(cr, s, s);
            cairo_set_source_surface(cr, img, 0, 0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
            cairo_paint(cr);
            cairo_destroy(cr);
            res = to_server(sc, size, size, CAIRO_CONTENT_COLOR_ALPHA);
            cairo_surface_destroy(sc);
            cairo_surface_destroy(img);
        }
    }
    if (p) XFree(p);
    return icache_put(key, res);
}

static cairo_surface_t *client_icon(Client *c, int size) {
    cairo_surface_t *s;
    for (int i = 0; i < npins; i++)
        if (pins[i].cls[0] && !strcasecmp(pins[i].cls, c->cls) && (s = icon_try(pins[i].icon, size))) return s;
    App *a = app_by_class(c->cls);
    if (a && (s = icon_try(a->icon, size))) return s;
    char lc[64];
    lower(c->cls, lc, sizeof lc);
    if ((s = icon_try(lc, size))) return s;
    lower(c->inst, lc, sizeof lc);
    if ((s = icon_try(lc, size))) return s;
    if ((s = wm_icon(c, size))) return s;
    return icon_get("application-x-executable", size);
}

/* ---------------------------------------------------------------- frames */
static void draw_frame(Client *c) {
    if (c->closing) return;
    int fx, fy, fw, fh;
    frame_rect(c, &fx, &fy, &fw, &fh);
    if (fw <= 0 || fh <= 0 || (!c->th && !c->bw)) return;
    cairo_surface_t *s = cairo_xlib_surface_create(dpy, c->frame, c->visual, fw, fh);
    cairo_t *cr = cairo_create(s);
    int m = c->m, bw = c->bw, th = c->th, vw = c->w + 2 * bw, vh = c->h + th + bw, on = c == focused;
    unsigned top = on ? 0x3b3f47 : 0x2c2e33, bot = on ? 0x30333a : 0x27292d;
    if (th) {
        cairo_pattern_t *g = cairo_pattern_create_linear(0, m, 0, m + th);
        cairo_pattern_add_color_stop_rgb(g, 0, ((top >> 16) & 255) / 255.0, ((top >> 8) & 255) / 255.0, (top & 255) / 255.0);
        cairo_pattern_add_color_stop_rgb(g, 1, ((bot >> 16) & 255) / 255.0, ((bot >> 8) & 255) / 255.0, (bot & 255) / 255.0);
        cairo_rectangle(cr, m, m, vw, th);
        cairo_set_source(cr, g);
        cairo_fill(cr);
        cairo_pattern_destroy(g);
        cairo_rectangle(cr, m + RADIUS, m, vw - 2 * RADIUS, 1);
        col(cr, 0xffffff, 0.08);
        cairo_fill(cr);
        cairo_rectangle(cr, m, m + th - 1, vw, 1);
        col(cr, 0x000000, 0.45);
        cairo_fill(cr);
        static const unsigned LC[3] = { 0xff5f57, 0xfebc2e, 0x28c840 };
        for (int i = 0; i < 3; i++) {
            double cx = m + 18 + i * 20, cy = m + th / 2.0;
            int enabled = !(i == 2 && c->fixed);
            cairo_arc(cr, cx, cy, 6, 0, 2 * M_PI);
            col(cr, (on || c->hover_group) && enabled ? LC[i] : 0x4d5057, 1);
            cairo_fill(cr);
            cairo_arc(cr, cx, cy, 5.5, 0, 2 * M_PI);
            col(cr, 0x000000, 0.2);
            cairo_set_line_width(cr, 1);
            cairo_stroke(cr);
            if (c->hover_group && enabled) {
                col(cr, 0x000000, 0.6);
                cairo_set_line_width(cr, 1.4);
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                if (i == 0) {
                    cairo_move_to(cr, cx - 2.5, cy - 2.5); cairo_line_to(cr, cx + 2.5, cy + 2.5);
                    cairo_move_to(cr, cx + 2.5, cy - 2.5); cairo_line_to(cr, cx - 2.5, cy + 2.5);
                } else if (i == 1) {
                    cairo_move_to(cr, cx - 3, cy); cairo_line_to(cr, cx + 3, cy);
                } else {
                    cairo_move_to(cr, cx - 3, cy); cairo_line_to(cr, cx + 3, cy);
                    cairo_move_to(cr, cx, cy - 3); cairo_line_to(cr, cx, cy + 3);
                }
                cairo_stroke(cr);
            }
        }
        int maxw = vw - 170;
        if (maxw > 20)
            text(cr, FONT_B, c->title[0] ? c->title : c->cls, m + vw / 2.0, m + th / 2.0, maxw, 1, on ? 0xe6e9ee : 0x8b9199, 1);
    }
    if (bw) {
        col(cr, bot, 1);
        cairo_rectangle(cr, m, m + th, bw, vh - th);
        cairo_rectangle(cr, m + vw - bw, m + th, bw, vh - th);
        cairo_rectangle(cr, m, m + vh - bw, vw, bw);
        cairo_fill(cr);
    }
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    dirty = 1;
}

static int light_hit(Client *c, int lx, int ly) {
    if (!c->th) return -1;
    for (int i = 0; i < 3; i++) {
        double dx = lx - (18 + i * 20), dy = ly - c->th / 2.0;
        if (dx * dx + dy * dy <= 81) return (i == 2 && c->fixed) ? -1 : i;
    }
    return -1;
}

enum { E_L = 1, E_R = 2, E_T = 4, E_B = 8 };

static int edge_at(Client *c, int x, int y) {    /* x, y in frame coordinates */
    if (c->full || c->fixed) return 0;
    int vw = c->w + 2 * c->bw, vh = c->h + c->th + c->bw, m = c->m, e = 0, k = 14;
    int lx = x - m, ly = y - m;
    if (lx < 0) e |= E_L;
    else if (lx >= vw) e |= E_R;
    if (ly < 0) e |= E_T;
    else if (ly >= vh) e |= E_B;
    if (!e) return 0;
    if ((e & (E_L | E_R)) && !(e & (E_T | E_B))) { if (ly < k) e |= E_T; else if (ly >= vh - k) e |= E_B; }
    if ((e & (E_T | E_B)) && !(e & (E_L | E_R))) { if (lx < k) e |= E_L; else if (lx >= vw - k) e |= E_R; }
    return e;
}

/* ---------------------------------------------------------------- animations */
static cairo_surface_t *snapshot(Client *c, int *w, int *h) {
    Win *fw = win_find(c->frame);
    cairo_surface_t *src = win_surface(fw);
    int vw = c->w + 2 * c->bw, vh = c->h + c->th + c->bw;
    if (!src || vw <= 0 || vh <= 0) return NULL;
    cairo_surface_t *s = cairo_surface_create_similar(backsurf, CAIRO_CONTENT_COLOR_ALPHA, vw, vh);
    cairo_t *cr = cairo_create(s);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(cr, src, -c->m, -c->m);
    cairo_paint(cr);
    cairo_destroy(cr);
    *w = vw;
    *h = vh;
    return s;
}

static void start_anim(Client *c, int kind, double dur) {
    c->anim = kind;
    c->anim_done = 0;
    c->a0 = now_ms();
    c->adur = dur;
    dirty = 1;
}

static void drop_snap(Client *c) {
    if (c->snap) cairo_surface_destroy(c->snap);
    c->snap = NULL;
}

static int item_of_class(const char *cls) {
    for (int i = 0; i < nitems; i++) if (items[i].cls[0] && !strcasecmp(items[i].cls, cls)) return i;
    return -1;
}

static void dock_target(Client *c, double r[4]) {
    int i = item_of_class(c->cls);
    double cx = i >= 0 ? items[i].cx : sw / 2.0, s = ICON * 0.8;
    r[0] = cx - s / 2;
    r[1] = sh - DBOT - DPAD - s;
    r[2] = s;
    r[3] = s;
}

/* resize or move with the zoom animation: the old picture stretches into the new place and fades into the live window */
static void set_geom_animated(Client *c, double vx, double vy, double vw, double vh) {
    drop_snap(c);
    c->snap = snapshot(c, &c->snap_w, &c->snap_h);
    vis_rect(c, c->fr);
    c->x = (int)vx + c->bw;
    c->y = (int)vy + c->th;
    int w = (int)vw - 2 * c->bw, h = (int)vh - c->th - c->bw;
    apply_limits(c, &w, &h);
    c->w = w;
    c->h = h;
    place(c);
    draw_frame(c);
    if (c->snap) start_anim(c, A_ZOOM, 260);
}

static void zoom(Client *c) {
    if (!c || c->fixed || c->full || c->min) return;
    if (c->max) {
        c->max = 0;
        set_geom_animated(c, c->ox - c->bw, c->oy - c->th, c->ow + 2 * c->bw, c->oh + c->th + c->bw);
    } else {
        double r[4];
        max_rect(r);
        c->ox = c->x; c->oy = c->y; c->ow = c->w; c->oh = c->h;
        c->max = 1;
        set_geom_animated(c, r[0], r[1], r[2], r[3]);
    }
}

static void tile(Client *c, int right) {
    if (!c || c->fixed || c->full || c->min) return;
    double r[4];
    max_rect(r);
    if (!c->max) { c->ox = c->x; c->oy = c->y; c->ow = c->w; c->oh = c->h; }
    c->max = 1;
    double hw = (r[2] - GAP) / 2;
    set_geom_animated(c, right ? r[0] + hw + GAP : r[0], r[1], hw, r[3]);
}

static void focus_next(void) {
    for (Client *c = clients; c; c = c->next)
        if (!c->min && !c->closing) { focus(c); return; }
    focus(NULL);
}

static void minimize(Client *c) {
    if (!c || c->min) return;
    if (c->full) return;
    c->min = 1;
    drop_snap(c);
    c->snap = snapshot(c, &c->snap_w, &c->snap_h);
    vis_rect(c, c->fr);
    dock_target(c, c->to);
    set_wm_state(c, IconicState);
    if (c->snap) start_anim(c, A_MIN, 330);
    else XUnmapWindow(dpy, c->frame);
    if (focused == c) { focused = NULL; focus_next(); }
    rebuild_dock();
}

static void restore(Client *c) {
    if (!c) return;
    if (!c->min) { focus(c); return; }
    c->min = 0;
    double now = now_ms();
    if (c->anim == A_MIN && c->snap) {          /* coming back while still flying down: turn around */
        double k = ease_in_out((now - c->a0) / c->adur);
        double cur[4];
        for (int i = 0; i < 4; i++) cur[i] = lerp(c->fr[i], c->to[i], k);
        memcpy(c->fr, cur, sizeof cur);
    } else {
        dock_target(c, c->fr);
        XMapWindow(dpy, c->frame);
    }
    set_wm_state(c, NormalState);
    if (c->snap) start_anim(c, A_RESTORE, 300);
    else c->anim = A_NONE;
    focus(c);
    rebuild_dock();
}

static void set_fullscreen(Client *c, int on) {
    if (!c || on == c->full) return;
    if (on) {
        c->sx = c->x; c->sy = c->y; c->sw_ = c->w; c->sh_ = c->h;
        c->full = 1;
        set_deco(c);
        c->x = 0; c->y = 0; c->w = sw; c->h = sh;
        XChangeProperty(dpy, c->win, A[NET_WM_STATE], XA_ATOM, 32, PropModeReplace,
                        (unsigned char *)&A[NET_WM_STATE_FULLSCREEN], 1);
    } else {
        c->full = 0;
        set_deco(c);
        c->x = c->sx; c->y = c->sy; c->w = c->sw_; c->h = c->sh_;
        XDeleteProperty(dpy, c->win, A[NET_WM_STATE]);
    }
    set_frame_extents(c);
    place(c);
    draw_frame(c);
    if (on) focus(c);
    else focus(focused);
}

/* ---------------------------------------------------------------- focus and stacking */
static void raise_ui(void) {
    XRaiseWindow(dpy, bar_in);
    XRaiseWindow(dpy, dock_in);
    if (catcher_mapped) XRaiseWindow(dpy, catcher);
}

static void update_inputs(void) {
    static int hidden = -1;
    int hide = focused && focused->full;
    if (hide == hidden) return;
    hidden = hide;
    if (hide) { XUnmapWindow(dpy, bar_in); XUnmapWindow(dpy, dock_in); }
    else { XMapWindow(dpy, bar_in); XMapWindow(dpy, dock_in); }
}

static void set_bar_name(void) {
    char name[96];
    app_name(focused, name, sizeof name);
    if (strcmp(name, bar_name)) {
        snprintf(bar_prev, sizeof bar_prev, "%s", bar_name);
        snprintf(bar_name, sizeof bar_name, "%s", name);
        bar_t0 = now_ms();
        dirty = 1;
    }
}

static void focus(Client *c) {
    if (c && (c->min || c->closing)) c = NULL;
    Client *old = focused;
    focused = c;
    if (c) {
        Client **p = &clients;                     /* most recently used first */
        while (*p && *p != c) p = &(*p)->next;
        if (*p) { *p = c->next; c->next = clients; clients = c; }
        XRaiseWindow(dpy, c->frame);
        for (Client *t = clients; t; t = t->next)  /* dialogs stay above their window */
            if (t->transient == c->win && !t->min) XRaiseWindow(dpy, t->frame);
        if (!c->no_input) XSetInputFocus(dpy, c->win, RevertToPointerRoot, CurrentTime);
        if (c->take_focus) send_protocol(c, A[WM_TAKE_FOCUS]);
        XChangeProperty(dpy, root, A[NET_ACTIVE_WINDOW], XA_WINDOW, 32, PropModeReplace, (unsigned char *)&c->win, 1);
    } else {
        XSetInputFocus(dpy, PointerRoot, RevertToPointerRoot, CurrentTime);
        XDeleteProperty(dpy, root, A[NET_ACTIVE_WINDOW]);
    }
    if (old && old != c && !old->closing) draw_frame(old);
    if (c) draw_frame(c);
    raise_ui();
    update_inputs();
    set_bar_name();
    stack_dirty = dirty = 1;
}

/* ---------------------------------------------------------------- manage / unmanage */
static void manage(Window w, int animate) {
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, w, &wa) || wa.override_redirect || find_client(w)) return;
    if (w == bar_in || w == dock_in || w == catcher || w == checkwin) return;
    Atom type = first_atom(w, A[NET_WM_WINDOW_TYPE]);
    if (type == A[T_DOCK] || type == A[T_DESKTOP] || type == A[T_SPLASH] || type == A[T_NOTIFICATION] ||
        type == A[T_TOOLTIP] || type == A[T_POPUP_MENU] || type == A[T_DROPDOWN_MENU] || type == A[T_COMBO] || type == A[T_DND]) {
        XMapWindow(dpy, w);
        return;
    }
    Client *c = calloc(1, sizeof *c);
    c->win = w;
    c->deco = 1;
    c->serial = ++serial_next;
    update_title(c);
    update_class(c);
    update_hints(c);
    update_protocols(c);
    read_motif(c);
    if (!XGetTransientForHint(dpy, w, &c->transient)) c->transient = None;
    set_deco(c);

    int ax, ay, aw, ah;
    work_area(&ax, &ay, &aw, &ah);
    int cw = wa.width, chh = wa.height;
    apply_limits(c, &cw, &chh);
    if (cw > aw - 2 * GAP - 2 * c->bw) cw = aw - 2 * GAP - 2 * c->bw;
    if (chh > ah - 2 * GAP - c->th - c->bw) chh = ah - 2 * GAP - c->th - c->bw;
    c->w = cw;
    c->h = chh;
    Client *p = c->transient ? find_client(c->transient) : NULL;
    XSizeHints sh_;
    long supplied;
    int has_pos = XGetWMNormalHints(dpy, w, &sh_, &supplied) && (sh_.flags & (USPosition | PPosition)) && (wa.x > 0 || wa.y > 0);
    if (p) {
        c->x = p->x + (p->w - c->w) / 2;
        c->y = p->y + (p->h - c->h) / 3;
    } else if (has_pos) {
        c->x = wa.x;
        c->y = wa.y;
    } else {
        c->x = ax + (aw - c->w) / 2 + cascade;
        c->y = ay + c->th + (ah - c->h - c->th) / 3 + cascade;
        cascade = (cascade + 26) % 130;
    }
    if (c->x + c->w > sw) c->x = sw - c->w;
    if (c->x < c->bw) c->x = c->bw;
    if (c->y < ay + c->th) c->y = ay + c->th;

    XSetWindowAttributes fa;
    memset(&fa, 0, sizeof fa);
    fa.background_pixmap = None;
    fa.border_pixel = 0;
    fa.event_mask = ButtonPressMask | ButtonReleaseMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask |
                    ExposureMask | SubstructureRedirectMask | SubstructureNotifyMask;
    int fd = depth;
    c->visual = vis;
    fa.colormap = cmap;
    if (wa.depth == 32) {                       /* see-through apps get a see-through frame */
        c->visual = wa.visual;
        fd = 32;
        c->cmap = fa.colormap = XCreateColormap(dpy, root, wa.visual, AllocNone);
        c->argb = 1;
    }
    c->frame = XCreateWindow(dpy, root, 0, 0, 1, 1, 0, fd, InputOutput, c->visual,
                             CWBackPixmap | CWBorderPixel | CWEventMask | CWColormap, &fa);
    XAddToSaveSet(dpy, w);
    XSetWindowBorderWidth(dpy, w, 0);
    XReparentWindow(dpy, w, c->frame, c->m + c->bw, c->m + c->th);
    XSelectInput(dpy, w, PropertyChangeMask);
    XGrabButton(dpy, AnyButton, AnyModifier, w, False, ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
    place(c);
    set_wm_state(c, NormalState);
    set_frame_extents(c);
    c->next = clients;
    clients = c;
    XMapWindow(dpy, w);
    XMapRaised(dpy, c->frame);
    if (animate) start_anim(c, A_OPEN, 210);
    for (int i = 0; i < nitems; i++)
        if (items[i].launching && !strcasecmp(items[i].cls, c->cls)) items[i].launching = 0;
    client_list();
    focus(c);
    draw_frame(c);
    if (has_atom(w, A[NET_WM_STATE], A[NET_WM_STATE_FULLSCREEN])) set_fullscreen(c, 1);
    rebuild_dock();
}

static void free_client(Client *c) {
    char key[32];
    snprintf(key, sizeof key, "#%lx@", c->win);
    icache_forget(key);
    drop_snap(c);
    if (c->cmap) XFreeColormap(dpy, c->cmap);
    free(c);
}

static void unmanage(Client *c, int destroyed) {
    Client **p = &clients;
    while (*p && *p != c) p = &(*p)->next;
    if (*p) *p = c->next;
    for (int i = 0; i < S.n; i++)                /* the window switcher may hold it */
        if (S.list[i] == c) {
            memmove(S.list + i, S.list + i + 1, (S.n - i - 1) * sizeof *S.list);
            S.n--;
            if (S.idx >= S.n) S.idx = S.n ? S.n - 1 : 0;
            i--;
        }
    if (drag_c == c) { drag = DRAG_NONE; drag_c = NULL; snapv.on = 0; }
    if (light_c == c) light_c = NULL;
    if (last_click_c == c) last_click_c = NULL;
    if (!destroyed) {
        XUngrabButton(dpy, AnyButton, AnyModifier, c->win);
        XReparentWindow(dpy, c->win, root, c->x, c->y);
        XRemoveFromSaveSet(dpy, c->win);
        set_wm_state(c, WithdrawnState);
    }
    int visible = !c->min || c->anim == A_MIN || c->anim == A_RESTORE;
    if (visible) {                               /* the frame keeps the last picture: fade it out */
        c->closing = 1;
        if (c->anim == A_MIN || c->anim == A_RESTORE) { drop_snap(c); }
        start_anim(c, A_CLOSE, 180);
        c->next = dying;
        dying = c;
    } else {
        XDestroyWindow(dpy, c->frame);
        free_client(c);
    }
    if (focused == c) { focused = NULL; focus_next(); }
    client_list();
    rebuild_dock();
    set_bar_name();
    dirty = 1;
}

static void finish_anims(void) {
    for (Client *c = clients; c; c = c->next) {
        if (!c->anim_done) continue;
        int a = c->anim;
        c->anim = A_NONE;
        c->anim_done = 0;
        drop_snap(c);
        if (a == A_MIN && c->min) XUnmapWindow(dpy, c->frame);
        dirty = 1;
    }
    for (Client **p = &dying; *p;) {
        Client *c = *p;
        if (c->anim_done) {
            *p = c->next;
            XDestroyWindow(dpy, c->frame);
            free_client(c);
            dirty = 1;
        } else {
            p = &c->next;
        }
    }
}

/* ---------------------------------------------------------------- dock */
static void resolve_cmd(const Item *it, char *out, size_t n) {
    if (!strcmp(it->cmd, "terminal")) term_cmd(out, n, NULL, NULL);
    else if (!strncmp(it->cmd, "terminal:", 9)) term_cmd(out, n, it->cls[0] ? it->cls : NULL, it->cmd + 9);
    else if (!strncmp(it->cmd, "yadw:", 5)) {
        char inner[200];
        snprintf(inner, sizeof inner, "yadwsh -c %s; exec yadwsh", it->cmd + 5);
        term_cmd(out, n, it->cls[0] ? it->cls : NULL, inner);
    } else snprintf(out, n, "%s", it->cmd);
}

static int pin_available(const Item *it) {
    if (!strncmp(it->cmd, "terminal", 8) || !strncmp(it->cmd, "yadw:", 5)) return 1;
    return in_path(it->cmd);
}

static void add_pin(const char *name, const char *cmd, const char *cls, const char *icon) {
    if (npins >= 24) return;
    Item *it = &pins[npins++];
    memset(it, 0, sizeof *it);
    snprintf(it->name, sizeof it->name, "%s", name);
    snprintf(it->cmd, sizeof it->cmd, "%s", cmd);
    snprintf(it->cls, sizeof it->cls, "%s", cls);
    snprintf(it->icon, sizeof it->icon, "%s", icon);
    it->pinned = 1;
}

/* ~/.config/yadwde/dock: one app per line:  Name | command | window class | icon */
static void load_pins(void) {
    char path[512], line[1024];
    snprintf(path, sizeof path, "%s/.config/yadwde/dock", getenv("HOME") ? getenv("HOME") : ".");
    FILE *f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            if (line[0] == '#' || line[0] == '\n') continue;
            char *field[4] = { 0 }, *save = NULL;
            char *p = strtok_r(line, "|\n", &save);
            for (int i = 0; i < 4 && p; i++, p = strtok_r(NULL, "|\n", &save)) {
                while (*p == ' ' || *p == '\t') p++;
                char *e = p + strlen(p);
                while (e > p && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
                field[i] = p;
            }
            if (field[3]) add_pin(field[0], field[1], field[2], field[3]);
        }
        fclose(f);
    }
    if (npins) return;
    add_pin("Files", "thunar", "Thunar", "org.xfce.thunar");
    add_pin("Terminal", "terminal", in_path("yadw-term") ? "Yadw-term" : "st-256color", "utilities-terminal");
    add_pin("Firefox", "firefox", "firefox", "firefox");
    add_pin("Matrix", "yadw:cmatrix", "Matrix", "yadw-matrix");
    add_pin("Snake", "yadw:snake", "Snake", "yadw-snake");
    add_pin("Monitor", "terminal:top", "Monitor", "utilities-system-monitor");
    add_pin("About", "yadw-about", "About", "yadwos");
}

static int client_running(const char *cls) {
    for (Client *c = clients; c; c = c->next) if (!strcasecmp(c->cls, cls)) return 1;
    return 0;
}

static void dock_set_input(void) {
    double by = sh - DBOT - DOCK_BOX;
    int x, y, w, h;
    if (dock_hover) {
        x = (int)(dock_bx - ICON * 1.3);
        y = (int)(by - ICON * MAG - 40);
        w = (int)(dock_bw + ICON * 2.6);
        h = sh - y;
    } else {
        x = (int)dock_bx;
        y = (int)by;
        w = (int)dock_bw;
        h = DOCK_BOX + DBOT;
    }
    if (x < 0) { w += x; x = 0; }
    if (x + w > sw) w = sw - x;
    XMoveResizeWindow(dpy, dock_in, x, y, w > 1 ? w : 1, h > 1 ? h : 1);
}

static void rebuild_dock(void) {
    Item old[48];
    int nold = nitems;
    memcpy(old, items, sizeof old);
    nitems = 0;
    for (int i = 0; i < npins && nitems < 40; i++)
        if (pin_available(&pins[i])) items[nitems++] = pins[i];
    nshown_pins = nitems;
    /* running apps without a pin, in the order they were opened */
    unsigned long last = 0;
    for (;;) {
        Client *next = NULL;
        for (Client *c = clients; c; c = c->next)
            if (c->serial > last && (!next || c->serial < next->serial)) next = c;
        if (!next || nitems >= 47) break;
        last = next->serial;
        if (!next->cls[0] || item_of_class(next->cls) >= 0) continue;
        Item *it = &items[nitems++];
        memset(it, 0, sizeof *it);
        app_name(next, it->name, sizeof it->name);
        snprintf(it->cls, sizeof it->cls, "%s", next->cls);
    }
    for (int i = 0; i < nitems; i++) {
        items[i].scale = 1;
        items[i].appear = 0;
        items[i].launching = 0;
        for (int j = 0; j < nold; j++)
            if (!strcmp(old[j].name, items[i].name) && !strcasecmp(old[j].cls, items[i].cls)) {
                items[i].scale = old[j].scale;
                items[i].appear = old[j].appear;
                items[i].launching = old[j].launching;
                items[i].bounce0 = old[j].bounce0;
                items[i].cx = old[j].cx;
                items[i].bx = old[j].bx;
                break;
            }
    }
    /* the dock's resting size, for its click area */
    int sep = nshown_pins > 0 && nitems > nshown_pins;
    dock_bw = 2 * DPAD + (sep ? SEP_W : 0) + nitems * (ICON + DGAP) - (nitems ? DGAP : 0);
    dock_bx = (sw - dock_bw) / 2;
    dock_set_input();
    dirty = 1;
}

static void dock_layout(void) {
    int sep = nshown_pins > 0 && nitems > nshown_pins;
    double base = 2 * DPAD + (sep ? SEP_W : 0) - (nitems ? DGAP : 0);
    for (int i = 0; i < nitems; i++) base += (ICON + DGAP) * items[i].appear;
    double x = (sw - base) / 2 + DPAD;
    for (int i = 0; i < nitems; i++) {
        if (sep && i == nshown_pins) x += SEP_W;
        items[i].bx = x + ICON * items[i].appear / 2;
        x += (ICON + DGAP) * items[i].appear;
    }
    double tot = 2 * DPAD + (sep ? SEP_W : 0) - (nitems ? DGAP : 0);
    for (int i = 0; i < nitems; i++) tot += (ICON * items[i].scale + DGAP) * items[i].appear;
    dock_w = tot;
    dock_x = (sw - tot) / 2;
    x = dock_x + DPAD;
    for (int i = 0; i < nitems; i++) {
        if (sep && i == nshown_pins) { sep_x = x + SEP_W / 2.0 - DGAP / 2.0; x += SEP_W; }
        double s = ICON * items[i].scale * items[i].appear;
        items[i].cx = x + s / 2;
        items[i].size = s;
        x += s + DGAP * items[i].appear;
    }
}

static int dock_hit(double x) {
    for (int i = 0; i < nitems; i++)
        if (fabs(x - items[i].cx) <= items[i].size / 2 + DGAP / 2.0) return i;
    return -1;
}

static cairo_surface_t *item_icon(Item *it, int size) {
    cairo_surface_t *s;
    if (it->icon[0] && (s = icon_try(it->icon, size))) return s;
    for (Client *c = clients; c; c = c->next)
        if (!strcasecmp(c->cls, it->cls)) return client_icon(c, size);
    return icon_get(it->icon, size);
}

static void dock_click(double x) {
    int i = dock_hit(x);
    if (i < 0) return;
    Item *it = &items[i];
    Client *first = NULL, *other = NULL;
    for (Client *c = clients; c; c = c->next)
        if (!c->closing && !strcasecmp(c->cls, it->cls)) {
            if (!first) first = c;
            else if (!other) other = c;
        }
    if (first) {
        if (first == focused && !first->min && other) restore(other);   /* cycle through the app's windows */
        else restore(first);
        return;
    }
    if (!it->pinned) return;
    char cmd[700];
    resolve_cmd(it, cmd, sizeof cmd);
    spawn(cmd);
    it->launching = 1;
    it->bounce0 = now_ms();
    for (int j = 0; j < npins; j++)
        if (!strcmp(pins[j].name, it->name)) { pins[j].launching = 1; pins[j].bounce0 = it->bounce0; }
    dirty = 1;
}

/* ---------------------------------------------------------------- wallpaper */
/* Layered hills: a sky (top → horizon), a soft sun glow, then ridges from far to near. Far ridges take the
 * haze color (atmosphere), near ones the deep color; each ridge gets a light rim along its crest. */
typedef struct {
    const char *name;
    unsigned sky_top, sky_mid, horizon, glow, haze, deep, rim;
    double sun_x, sun_y, stars;
} Wall;
static const Wall WALL[] = {
    { "Dusk",     0x0b1d33, 0x1d4f73, 0x7fd6e0, 0xb7f4ff, 0x3d86a6, 0x0a1830, 0xbff6ff, .68, .52, 0.0 },
    { "Sunrise",  0x2a2a6e, 0x9a4f8f, 0xffb38a, 0xffe2b0, 0xd9768f, 0x2b1640, 0xffe6cf, .30, .56, 0.0 },
    { "Night",    0x02040c, 0x0b1636, 0x2d4f86, 0x9fc4ff, 0x23406e, 0x03060f, 0x9fc4ff, .74, .40, 1.0 },
    { "Meadow",   0x0f3b3f, 0x2a8a83, 0xc8f2c9, 0xf3ffd8, 0x4fa88a, 0x0c2a26, 0xe9ffe6, .24, .48, 0.0 },
    { "Graphite", 0x14171c, 0x2b3038, 0x6b7480, 0xd9e2ee, 0x47505c, 0x0d0f12, 0xdfe6ee, .60, .50, 0.25 },
};
#define NWALL (int)(sizeof WALL / sizeof *WALL)

static void rgb_of(unsigned c, double *r, double *g, double *b) {
    *r = ((c >> 16) & 255) / 255.0;
    *g = ((c >> 8) & 255) / 255.0;
    *b = (c & 255) / 255.0;
}

static void mix_rgb(unsigned a, unsigned b, double t, double *r, double *g, double *bl) {
    double r1, g1, b1, r2, g2, b2;
    rgb_of(a, &r1, &g1, &b1);
    rgb_of(b, &r2, &g2, &b2);
    *r = r1 + (r2 - r1) * t;
    *g = g1 + (g2 - g1) * t;
    *bl = b1 + (b2 - b1) * t;
}

static double ridge_y(int layer, double u) {      /* u in 0..1 across the screen; result in screen fractions */
    static const double base[] = { .56, .63, .71, .80, .90 };
    static const double amp[] = { .055, .065, .07, .06, .05 };
    double ph = layer * 1.7 + 0.4;
    double y = base[layer] - amp[layer] * (0.55 * sin(u * 2 * M_PI * (0.9 + layer * 0.17) + ph) +
                                          0.30 * sin(u * 2 * M_PI * (2.1 + layer * 0.31) + ph * 2.3) +
                                          0.15 * sin(u * 2 * M_PI * (4.7 + layer * 0.53) + ph * 0.7));
    return y;
}

static cairo_surface_t *make_wallpaper(int style) {
    style = ((style % NWALL) + NWALL) % NWALL;
    const Wall *w = &WALL[style];
    cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_RGB24, sw, sh);
    cairo_t *cr = cairo_create(img);
    double r, g, b;
    /* sky */
    cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, 0, sh * 0.72);
    rgb_of(w->sky_top, &r, &g, &b);
    cairo_pattern_add_color_stop_rgb(p, 0, r, g, b);
    rgb_of(w->sky_mid, &r, &g, &b);
    cairo_pattern_add_color_stop_rgb(p, 0.55, r, g, b);
    rgb_of(w->horizon, &r, &g, &b);
    cairo_pattern_add_color_stop_rgb(p, 1, r, g, b);
    cairo_set_source(cr, p);
    cairo_paint(cr);
    cairo_pattern_destroy(p);
    double big = sw > sh ? sw : sh;
    /* stars */
    if (w->stars > 0) {
        unsigned seed = 777;
        int n = (int)(sw * sh / 2600 * w->stars);
        for (int i = 0; i < n; i++) {
            seed = seed * 1103515245u + 12345u;
            double x = (seed >> 8) % (unsigned)sw;
            seed = seed * 1103515245u + 12345u;
            double y = (seed >> 8) % (unsigned)(sh * 0.62);
            seed = seed * 1103515245u + 12345u;
            double m = ((seed >> 8) % 1000) / 1000.0;
            double a = (0.15 + 0.75 * m * m) * (1 - y / (sh * 0.62)) * w->stars;
            cairo_arc(cr, x, y, 0.5 + m * 1.1, 0, 2 * M_PI);
            cairo_set_source_rgba(cr, 0.85, 0.92, 1, a);
            cairo_fill(cr);
        }
    }
    /* sun / moon glow */
    double sx = w->sun_x * sw, sy = w->sun_y * sh;
    rgb_of(w->glow, &r, &g, &b);
    cairo_set_operator(cr, CAIRO_OPERATOR_SCREEN);
    p = cairo_pattern_create_radial(sx, sy, 0, sx, sy, big * 0.55);
    cairo_pattern_add_color_stop_rgba(p, 0, r, g, b, 0.75);
    cairo_pattern_add_color_stop_rgba(p, 0.08, r, g, b, 0.45);
    cairo_pattern_add_color_stop_rgba(p, 0.35, r, g, b, 0.12);
    cairo_pattern_add_color_stop_rgba(p, 1, r, g, b, 0);
    cairo_set_source(cr, p);
    cairo_paint(cr);
    cairo_pattern_destroy(p);
    cairo_arc(cr, sx, sy, big * 0.028, 0, 2 * M_PI);
    p = cairo_pattern_create_radial(sx, sy, 0, sx, sy, big * 0.028);
    cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, 0.95);
    cairo_pattern_add_color_stop_rgba(p, 0.8, r, g, b, 0.75);
    cairo_pattern_add_color_stop_rgba(p, 1, r, g, b, 0.0);
    cairo_set_source(cr, p);
    cairo_fill(cr);
    cairo_pattern_destroy(p);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    /* ridges, far to near */
    int layers = 5;
    for (int L = 0; L < layers; L++) {
        double t = (double)L / (layers - 1);           /* 0 far .. 1 near */
        double ytop = 1;
        cairo_new_path(cr);
        cairo_move_to(cr, 0, sh);
        for (int x = 0; x <= sw + 4; x += 4) {
            double y = ridge_y(L, (double)x / sw);
            if (y < ytop) ytop = y;
            cairo_line_to(cr, x, y * sh);
        }
        cairo_line_to(cr, sw + 4, sh);
        cairo_close_path(cr);
        double r1, g1, b1, r2, g2, b2;
        mix_rgb(w->haze, w->deep, pow(t, 0.8), &r1, &g1, &b1);
        mix_rgb(w->haze, w->deep, pow(t, 0.8) * 0.6 + 0.4, &r2, &g2, &b2);
        p = cairo_pattern_create_linear(0, ytop * sh, 0, sh);
        cairo_pattern_add_color_stop_rgb(p, 0, r1, g1, b1);
        cairo_pattern_add_color_stop_rgb(p, 1, r2, g2, b2);
        cairo_set_source(cr, p);
        cairo_fill_preserve(cr);
        cairo_pattern_destroy(p);
        /* light from the sun side washing over the crest */
        p = cairo_pattern_create_radial(sx, sy, 0, sx, sy, big * 0.7);
        rgb_of(w->glow, &r, &g, &b);
        cairo_pattern_add_color_stop_rgba(p, 0, r, g, b, 0.22 * (1 - t * 0.7));
        cairo_pattern_add_color_stop_rgba(p, 1, r, g, b, 0);
        cairo_set_source(cr, p);
        cairo_fill(cr);
        cairo_pattern_destroy(p);
        /* rim along the crest */
        cairo_new_path(cr);
        for (int x = 0; x <= sw + 4; x += 4) {
            double y = ridge_y(L, (double)x / sw) * sh + 0.8;
            if (x == 0) cairo_move_to(cr, x, y);
            else cairo_line_to(cr, x, y);
        }
        rgb_of(w->rim, &r, &g, &b);
        p = cairo_pattern_create_linear(0, 0, sw, 0);
        double rimA = 0.30 * (1 - t * 0.6);
        cairo_pattern_add_color_stop_rgba(p, 0, r, g, b, rimA * (w->sun_x < .5 ? 1 : 0.25));
        cairo_pattern_add_color_stop_rgba(p, w->sun_x, r, g, b, rimA);
        cairo_pattern_add_color_stop_rgba(p, 1, r, g, b, rimA * (w->sun_x < .5 ? 0.25 : 1));
        cairo_set_source(cr, p);
        cairo_set_line_width(cr, 1.6);
        cairo_stroke(cr);
        cairo_pattern_destroy(p);
        /* haze between layers */
        if (L < layers - 1) {
            double hy = ridge_y(L + 1, 0.5) * sh;
            p = cairo_pattern_create_linear(0, hy - sh * 0.12, 0, hy + sh * 0.02);
            rgb_of(w->haze, &r, &g, &b);
            cairo_pattern_add_color_stop_rgba(p, 0, r, g, b, 0);
            cairo_pattern_add_color_stop_rgba(p, 1, r, g, b, 0.22);
            cairo_rectangle(cr, 0, hy - sh * 0.12, sw, sh * 0.14);
            cairo_set_source(cr, p);
            cairo_fill(cr);
            cairo_pattern_destroy(p);
        }
    }
    /* soft vignette */
    p = cairo_pattern_create_radial(sw / 2.0, sh * 0.45, big * 0.35, sw / 2.0, sh * 0.45, big * 0.85);
    cairo_pattern_add_color_stop_rgba(p, 0, 0, 0, 0, 0);
    cairo_pattern_add_color_stop_rgba(p, 1, 0, 0, 0, 0.35);
    cairo_set_source(cr, p);
    cairo_paint(cr);
    cairo_pattern_destroy(p);
    cairo_destroy(cr);
    cairo_surface_flush(img);
    unsigned char *d = cairo_image_surface_get_data(img);   /* a little noise: no banding */
    int stride = cairo_image_surface_get_stride(img);
    unsigned int seed = 12345;
    for (int y = 0; y < sh; y++) {
        unsigned int *row = (unsigned int *)(d + y * stride);
        for (int x = 0; x < sw; x++) {
            seed = seed * 1103515245u + 12345u;
            int n = (int)((seed >> 16) % 5) - 2;
            unsigned int p = row[x];
            int r = clampi((int)((p >> 16) & 255) + n, 0, 255), gg = clampi((int)((p >> 8) & 255) + n, 0, 255),
                bb = clampi((int)(p & 255) + n, 0, 255);
            row[x] = (unsigned int)((r << 16) | (gg << 8) | bb);
        }
    }
    cairo_surface_mark_dirty(img);
    cairo_surface_t *s = to_server(img, sw, sh, CAIRO_CONTENT_COLOR);
    cairo_surface_destroy(img);
    return s;
}

static void settings_path(char *out, size_t n, const char *file) {
    snprintf(out, n, "%s/.config/yadwde/%s", getenv("HOME") ? getenv("HOME") : ".", file);
}

static void load_settings(void) {
    char path[512], line[128];
    settings_path(path, sizeof path, "settings");
    FILE *f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, "wallpaper=", 10)) wall_style = atoi(line + 10);
    fclose(f);
}

static void save_settings(void) {
    char path[512];
    settings_path(path, sizeof path, "");
    mkdir(path, 0755);
    settings_path(path, sizeof path, "settings");
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "wallpaper=%d\n", wall_style);
    fclose(f);
}

static void next_wallpaper(void) {
    if (wall_old) cairo_surface_destroy(wall_old);
    wall_old = wall;
    wall_style = (wall_style + 1) % NWALL;
    wall = make_wallpaper(wall_style);
    wall_t0 = now_ms();
    save_settings();
    dirty = 1;
}

/* ---------------------------------------------------------------- launcher */
static void add_result(Result *all, int *n, int max, int score, int kind, const char *title, const char *sub,
                       const char *cmd, const char *icon) {
    if (*n >= max || score <= 0) return;
    Result *r = &all[(*n)++];
    r->score = score;
    r->kind = kind;
    snprintf(r->title, sizeof r->title, "%s", title);
    snprintf(r->sub, sizeof r->sub, "%s", sub);
    snprintf(r->cmd, sizeof r->cmd, "%s", cmd);
    snprintf(r->icon, sizeof r->icon, "%s", icon);
}

static int result_cmp(const void *a, const void *b) {
    const Result *x = a, *y = b;
    if (x->score != y->score) return y->score - x->score;
    if (x->kind != y->kind) return x->kind - y->kind;
    return strcasecmp(x->title, y->title);
}

static int same_prog(const char *a, const char *b) {
    size_t na = strcspn(a, " "), nb = strcspn(b, " ");
    const char *ba = a, *bb = b;
    for (const char *p = a; p < a + na; p++) if (*p == '/') ba = p + 1;
    for (const char *p = b; p < b + nb; p++) if (*p == '/') bb = p + 1;
    na -= ba - a;
    nb -= bb - b;
    return na == nb && na && !strncmp(ba, bb, na);
}

static void launcher_update(void) {
    static Result all[256];
    int n = 0;
    const char *q = L.text;
    L.nr = 0;
    if (!q[0]) return;
    char cmd[700], inner[300];
    for (int i = 0; i < napps; i++) {
        int s = ci_has(apps[i].name, q);
        if (!s) continue;
        int pinned = 0;                          /* already offered as its dock app */
        for (int j = 0; j < npins && !pinned; j++)
            pinned = pin_available(&pins[j]) && same_prog(pins[j].cmd, apps[i].exec);
        if (pinned) continue;
        if (apps[i].terminal) term_cmd(cmd, sizeof cmd, NULL, apps[i].exec);
        else snprintf(cmd, sizeof cmd, "%s", apps[i].exec);
        add_result(all, &n, 256, s, 0, apps[i].name, "Application", cmd, apps[i].icon);
    }
    for (int i = 0; i < npins; i++) {
        if (!pin_available(&pins[i])) continue;
        int s = ci_has(pins[i].name, q);
        if (!s) continue;
        resolve_cmd(&pins[i], cmd, sizeof cmd);
        add_result(all, &n, 256, s + 1, 0, pins[i].name, "In the Dock", cmd, pins[i].icon);
    }
    for (int i = 0; i < NYADW; i++) {
        int s = ci_has(YADW[i].name, q), s2 = ci_has(YADW[i].pkg, q);
        if (s2 > s) s = s2;
        if (!s) continue;
        snprintf(inner, sizeof inner, "yadwsh -c %s; exec yadwsh", YADW[i].pkg);
        char cls[48];
        snprintf(cls, sizeof cls, "%s", YADW[i].name);
        for (char *p = cls; *p; p++) if (*p == ' ') *p = '-';
        term_cmd(cmd, sizeof cmd, cls, inner);
        add_result(all, &n, 256, s, 1, YADW[i].name, YADW[i].desc, cmd, YADW[i].icon);
    }
    if (strlen(q) >= 2) {
        load_progs();
        for (int i = 0; i < nprogs && n < 256; i++) {
            int s = ci_has(progs[i], q);
            if (s < 2) continue;
            snprintf(inner, sizeof inner, "%s; printf '\\n[%s finished. Press Enter to close]'; read x", progs[i], progs[i]);
            term_cmd(cmd, sizeof cmd, NULL, inner);
            add_result(all, &n, 256, s - 1, 2, progs[i], "Command", cmd, "utilities-terminal");
        }
    }
    qsort(all, n, sizeof *all, result_cmp);
    for (int i = 0; i < n && L.nr < 7; i++) {   /* no doubles: an app and its command */
        int dup = 0;
        for (int j = 0; j < L.nr && !dup; j++) dup = !strcasecmp(L.r[j].title, all[i].title);
        if (!dup) L.r[L.nr++] = all[i];
    }
    if (!L.nr && safe_word(q)) {
        char lq[64];
        lower(q, lq, sizeof lq);
        snprintf(inner, sizeof inner, "yadwsh -c 'pkg install %s'; printf '\\nPress Enter to close'; read x", lq);
        term_cmd(cmd, sizeof cmd, "Install", inner);
        char title[128];
        snprintf(title, sizeof title, "Install \"%s\"", lq);
        Result *r = &L.r[L.nr++];
        memset(r, 0, sizeof *r);
        snprintf(r->title, sizeof r->title, "%s", title);
        snprintf(r->sub, sizeof r->sub, "Not installed. Get it with pkg");
        snprintf(r->cmd, sizeof r->cmd, "%s", cmd);
        snprintf(r->icon, sizeof r->icon, "system-software-install");
    }
    if (L.sel >= L.nr) L.sel = L.nr ? L.nr - 1 : 0;
}

static double L_x(void) { return (sw - LW) / 2.0; }
static double L_y(void) { return sh * 0.2; }
static double L_target_h(void) { return 58 + (L.nr ? 8 + L.nr * LROW + 6 : 0); }

static void open_launcher(void) {
    if (L.active) return;
    if (menu.active) close_menu();
    load_apps();
    L.active = L.vis = 1;
    L.closing = 0;
    L.t0 = now_ms();
    L.text[0] = 0;
    L.sel = 0;
    L.nr = 0;
    L.hl = -1;
    L.h = L_target_h();
    overlays_sync();
}

static void close_launcher(void) {
    if (!L.active) return;
    L.active = 0;
    L.closing = 1;
    L.t0 = now_ms();
    overlays_sync();
}

static void launcher_run(int i) {
    if (i < 0 || i >= L.nr) return;
    char cmd[600];
    snprintf(cmd, sizeof cmd, "%s", L.r[i].cmd);
    close_launcher();
    spawn(cmd);
}

/* ---------------------------------------------------------------- menus, dialog, switcher */
static int menu_item_h(const MItem *m) { return m->label ? 28 : 9; }

static double menu_item_y(int idx) {
    double y = menu.y + 5;
    for (int i = 0; i < idx; i++) y += menu_item_h(&menu.it[i]);
    return y;
}

static int menu_hit(int x, int y) {
    if (x < menu.x || x >= menu.x + menu.w) return -1;
    double top = menu.y + 5;
    for (int i = 0; i < menu.n; i++) {
        int h = menu_item_h(&menu.it[i]);
        if (y >= top && y < top + h) return menu.it[i].label ? i : -1;
        top += h;
    }
    return -1;
}

static void open_menu(const MItem *it, int n, int x, int y, int ymenu) {
    if (L.active) close_launcher();
    menu.it = it;
    menu.n = n;
    menu.ymenu = ymenu;
    menu.w = 250;
    menu.h = 10;
    for (int i = 0; i < n; i++) menu.h += menu_item_h(&it[i]);
    menu.x = clampi(x, 4, sw - menu.w - 4);
    menu.y = clampi(y, BAR_H + 2, sh - menu.h - 4);
    menu.hover = -1;
    menu.hl = -1;
    menu.active = menu.vis = 1;
    menu.closing = 0;
    menu.t0 = now_ms();
    overlays_sync();
}

static void close_menu(void) {
    if (!menu.active) return;
    menu.active = 0;
    menu.closing = 1;
    menu.t0 = now_ms();
    overlays_sync();
}

static double D_x(void) { return (sw - DW) / 2.0; }
static double D_y(void) { return (sh - DH) / 2.5; }

static int dialog_hit(int x, int y) {
    double bx = D_x(), by = D_y() + DH - 54;
    if (y < by || y >= by + 34) return -1;
    if (x >= bx + 20 && x < bx + 20 + 165) return 0;
    if (x >= bx + DW - 185 && x < bx + DW - 20) return 1;
    return -1;
}

static void open_dialog(int kind) {
    D.kind = kind;
    D.hover = 1;
    D.hl = -1;
    D.active = D.vis = 1;
    D.closing = 0;
    D.t0 = now_ms();
    overlays_sync();
}

static void close_dialog(int confirm) {
    if (!D.active) return;
    D.active = 0;
    D.closing = 1;
    D.t0 = now_ms();
    overlays_sync();
    if (!confirm) return;
    if (D.kind == ACT_LOGOUT) exit(0);
    if (D.kind == ACT_RESTART) spawn("shutdown -r now || reboot");
    if (D.kind == ACT_SHUTDOWN) spawn("shutdown -p now || poweroff");
}

static void open_switcher(int back_) {
    if (S.active) return;
    S.n = 0;
    for (Client *c = clients; c && S.n < 12; c = c->next)
        if (!c->closing) S.list[S.n++] = c;
    if (!S.n) return;
    S.idx = S.n > 1 ? (back_ ? S.n - 1 : 1) : 0;
    S.hl = -1;
    S.active = S.vis = 1;
    S.closing = 0;
    S.t0 = now_ms();
    overlays_sync();
    Window r, ch;
    int rx, ry, wx, wy;
    unsigned int mask = 0;
    XQueryPointer(dpy, root, &r, &ch, &rx, &ry, &wx, &wy, &mask);
    if (!(mask & Mod1Mask)) {                   /* Alt already let go: just switch */
        Client *c = S.list[S.idx];
        S.active = 0;
        S.closing = 1;
        overlays_sync();
        restore(c);
    }
}

static void close_switcher(int commit) {
    if (!S.active) return;
    Client *c = S.n ? S.list[S.idx] : NULL;
    S.active = 0;
    S.closing = 1;
    S.t0 = now_ms();
    overlays_sync();
    if (commit && c) restore(c);
}

static void overlays_sync(void) {
    int need = menu.active || L.active || D.active;
    if (need && !catcher_mapped) { XMapRaised(dpy, catcher); catcher_mapped = 1; }
    else if (!need && catcher_mapped) { XUnmapWindow(dpy, catcher); catcher_mapped = 0; }
    if (catcher_mapped) XRaiseWindow(dpy, catcher);
    int kb = need || S.active;
    if (kb && !kb_grabbed)
        kb_grabbed = XGrabKeyboard(dpy, root, False, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
    else if (!kb && kb_grabbed) {
        XUngrabKeyboard(dpy, CurrentTime);
        kb_grabbed = 0;
        if (focused) XSetInputFocus(dpy, focused->win, RevertToPointerRoot, CurrentTime);
    }
    dirty = 1;
}

static void act(int a) {
    char cmd[700];
    switch (a) {
    case ACT_ABOUT:
        if (in_path("yadw-about")) spawn("yadw-about");
        else { term_cmd(cmd, sizeof cmd, "About", "fastfetch; read x"); spawn(cmd); }
        break;
    case ACT_TERMINAL: term_cmd(cmd, sizeof cmd, NULL, NULL); spawn(cmd); break;
    case ACT_FILES:
        if (in_path("thunar")) spawn("thunar");
        else if (in_path("pcmanfm")) spawn("pcmanfm");
        else { term_cmd(cmd, sizeof cmd, NULL, NULL); spawn(cmd); }
        break;
    case ACT_LAUNCHER: open_launcher(); break;
    case ACT_WALLPAPER: next_wallpaper(); break;
    case ACT_RESTART: case ACT_SHUTDOWN: case ACT_LOGOUT: open_dialog(a); break;
    }
}

/* ---------------------------------------------------------------- painting */
static void paint_client(cairo_t *cr, Client *c, Win *w, double now) {
    if (!w->mapped && !c->anim) return;
    double e = 1;
    if (c->anim) {
        e = (now - c->a0) / c->adur;
        if (e >= 1) { e = 1; c->anim_done = 1; }
        animating = 1;
    }
    double v[4];
    vis_rect(c, v);
    double r = c->full ? 0 : RADIUS, sa = c == focused ? 0.55 : 0.32, m = c->m;
    cairo_surface_t *live = win_surface(w);
    switch (c->anim) {
    case A_OPEN:
    case A_CLOSE: {
        double k = ease_out(e), s, a;
        if (c->anim == A_OPEN) { s = lerp(0.86, 1, k); a = k; }
        else { s = lerp(1, 0.9, k); a = 1 - k; }
        double rw = v[2] * s, rh = v[3] * s, rx = v[0] + (v[2] - rw) / 2, ry = v[1] + (v[3] - rh) / 2;
        if (!c->full) draw_shadow(cr, rx, ry, rw, rh, sa * a);
        blit(cr, live, m, m, v[2], v[3], rx, ry, rw, rh, r * s, a);
        break;
    }
    case A_MIN:
    case A_RESTORE: {
        double k = ease_in_out(e);
        double *to = c->to, cur[4];
        if (c->anim == A_RESTORE) to = v;
        double kx = k, ky = c->anim == A_MIN ? k * k : 1 - (1 - k) * (1 - k);   /* falls into the dock, rises out */
        cur[0] = lerp(c->fr[0], to[0], kx);
        cur[1] = lerp(c->fr[1], to[1], ky);
        cur[2] = lerp(c->fr[2], to[2], kx);
        cur[3] = lerp(c->fr[3], to[3], ky);
        double a = c->anim == A_MIN ? lerp(1, 0.1, k * k) : lerp(0.1, 1, 1 - (1 - k) * (1 - k));
        double rr = r * cur[2] / (v[2] > 1 ? v[2] : 1);
        draw_shadow(cr, cur[0], cur[1], cur[2], cur[3], sa * a);
        if (c->snap) blit(cr, c->snap, 0, 0, c->snap_w, c->snap_h, cur[0], cur[1], cur[2], cur[3], rr, a);
        else blit(cr, live, m, m, v[2], v[3], cur[0], cur[1], cur[2], cur[3], rr, a);
        break;
    }
    case A_ZOOM: {
        double k = ease_out(e), cur[4];
        for (int i = 0; i < 4; i++) cur[i] = lerp(c->fr[i], v[i], k);
        draw_shadow(cr, cur[0], cur[1], cur[2], cur[3], sa);
        if (c->snap) blit(cr, c->snap, 0, 0, c->snap_w, c->snap_h, cur[0], cur[1], cur[2], cur[3], r, 1);
        blit(cr, live, m, m, v[2], v[3], cur[0], cur[1], cur[2], cur[3], r, c->snap ? k : 1);
        break;
    }
    default:
        if (!c->full) draw_shadow(cr, v[0], v[1], v[2], v[3], sa);
        blit(cr, live, m, m, v[2], v[3], v[0], v[1], v[2], v[3], r, 1);
    }
}

static void paint_plain(cairo_t *cr, Win *w) {
    cairo_surface_t *s = win_surface(w);
    int W = w->w + 2 * w->bw, H = w->h + 2 * w->bw;
    if (!s || W < 2 || H < 2) return;
    if (w->ovr && W > 16 && H > 16) draw_shadow(cr, w->x, w->y, W, H, 0.28);
    blit(cr, s, 0, 0, W, H, w->x, w->y, W, H, 0, 1);
}

static void clock_text(char *out, size_t n) {
    static const char *days[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *mons[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(out, n, "%s %d %s   %02d:%02d", days[tm.tm_wday], tm.tm_mday, mons[tm.tm_mon], tm.tm_hour, tm.tm_min);
}

static int battery(int *charging) {
    static double at = -1e9;
    static int life = -1, ac = 0;
    double now = now_ms();
    if (now - at > 30000) {
        at = now;
        life = -1;
#ifdef __FreeBSD__
        size_t l = sizeof life;
        if (sysctlbyname("hw.acpi.battery.life", &life, &l, NULL, 0)) life = -1;
        l = sizeof ac;
        if (sysctlbyname("hw.acpi.acline", &ac, &l, NULL, 0)) ac = 0;
#else
        FILE *f = fopen("/sys/class/power_supply/BAT0/capacity", "r");
        if (f) { if (fscanf(f, "%d", &life) != 1) life = -1; fclose(f); }
        f = fopen("/sys/class/power_supply/AC/online", "r");
        if (f) { if (fscanf(f, "%d", &ac) != 1) ac = 0; fclose(f); }
#endif
    }
    *charging = ac;
    return life;
}

static void paint_bar(cairo_t *cr, double now) {
    cairo_save(cr);
    cairo_rectangle(cr, 0, 0, sw, BAR_H);
    cairo_clip(cr);
    cairo_rectangle(cr, 0, 0, sw, BAR_H);
    col(cr, 0x0a0d12, 0.52);
    cairo_fill(cr);
    cairo_rectangle(cr, 0, BAR_H - 1, sw, 1);
    col(cr, 0xffffff, 0.07);
    cairo_fill(cr);
    approach(&bar_yhl, (bar_hover || (menu.active && menu.ymenu)) ? 1 : 0, 45);
    if (bar_yhl > 0.01) {
        rrect(cr, 7, 4, 33, BAR_H - 8, 6);
        col(cr, 0xffffff, 0.17 * bar_yhl);
        cairo_fill(cr);
    }
    y_logo(cr, 23.5, BAR_H / 2.0 - 0.5, 5.6, 0xffffff, 1);
    double e = ease_out((now - bar_t0) / 240.0);
    if (e < 1) animating = 1;
    if (e < 1 && bar_prev[0]) text(cr, FONT_B, bar_prev, 52, BAR_H / 2.0 - 10 * e, 0, 0, TXT, 1 - e);
    text(cr, FONT_B, bar_name, 52, BAR_H / 2.0 + 10 * (1 - e), 0, 0, TXT, e);
    char clk[64];
    clock_text(clk, sizeof clk);
    double x = sw - 14;
    x -= text(cr, FONT, clk, x, BAR_H / 2.0, 0, 2, TXT, 1) + 18;
    int charging, life = battery(&charging);
    if (life >= 0) {
        double bx = x - 24, by = BAR_H / 2.0 - 6;
        rrect(cr, bx + 0.5, by + 0.5, 21, 11, 3);
        col(cr, TXT, 0.8);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
        cairo_rectangle(cr, bx + 22, by + 3.5, 2, 5);
        cairo_fill(cr);
        rrect(cr, bx + 2.5, by + 2.5, 17 * clamp01(life / 100.0), 7, 1.5);
        col(cr, life <= 15 && !charging ? 0xff5f57 : charging ? 0x28c840 : TXT, 1);
        cairo_fill(cr);
        char pct[16];
        snprintf(pct, sizeof pct, "%d%%", life);
        text(cr, FONT, pct, bx - 6, BAR_H / 2.0, 0, 2, TXT, 0.9);
    }
    cairo_restore(cr);
}

static void paint_dock(cairo_t *cr, double now) {
    if (!nitems) return;
    for (int i = 0; i < nitems; i++) {
        double target = 1;
        if (dock_mx >= 0) {
            double d = (items[i].bx - dock_mx) / (ICON + DGAP);
            target = 1 + MAG * exp(-d * d / 1.8);
        }
        approach(&items[i].scale, target, 60);
        approach(&items[i].appear, 1, 110);
    }
    dock_layout();
    double by = sh - DBOT - DOCK_BOX;
    draw_shadow(cr, dock_x, by, dock_w, DOCK_BOX, 0.35);
    rrect(cr, dock_x, by, dock_w, DOCK_BOX, 18);
    col(cr, 0x1b1f26, 0.58);
    cairo_fill(cr);
    rrect(cr, dock_x + 0.5, by + 0.5, dock_w - 1, DOCK_BOX - 1, 18);
    col(cr, 0xffffff, 0.15);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    if (nshown_pins > 0 && nitems > nshown_pins) {
        cairo_rectangle(cr, round(sep_x) + 0.5, by + 12, 1, DOCK_BOX - 24);
        col(cr, 0xffffff, 0.22);
        cairo_fill(cr);
    }
    for (int i = 0; i < nitems; i++) {
        Item *it = &items[i];
        double bounce = 0;
        if (it->launching) {
            double t = now - it->bounce0;
            if (t > 6000) it->launching = 0;
            else { bounce = fabs(sin(t / 1000.0 * M_PI * 2.2)) * 16; animating = 1; }
        }
        double s = it->size, x = it->cx - s / 2, y = sh - DBOT - DPAD - s - bounce;
        draw_icon(cr, item_icon(it, ICON_PX), x, y, s, it->appear);
        if (client_running(it->cls)) {
            cairo_arc(cr, it->cx, sh - DBOT - 3, 2.2, 0, 2 * M_PI);
            col(cr, 0xffffff, 0.85 * it->appear);
            cairo_fill(cr);
        }
    }
    int h = dock_mx >= 0 ? dock_hit(dock_mx) : -1;
    if (h != tip_item) { tip_item = h; tip_t0 = now; }
    if (h >= 0 && !menu.active) {
        double a = ease_out((now - tip_t0) / 140.0);
        if (a < 1) animating = 1;
        Item *it = &items[h];
        int tw = text_w(FONT, it->name);
        double ty = sh - DBOT - DPAD - it->size - 14 - 26 + (1 - a) * 6;
        double tx = clampi((int)(it->cx - tw / 2.0 - 11), 4, sw - tw - 26);
        rrect(cr, tx, ty, tw + 22, 26, 8);
        col(cr, 0x22262d, 0.94 * a);
        cairo_fill(cr);
        rrect(cr, tx + 0.5, ty + 0.5, tw + 21, 25, 8);
        col(cr, 0xffffff, 0.12 * a);
        cairo_stroke(cr);
        text(cr, FONT, it->name, tx + 11, ty + 13, 0, 0, TXT, a);
    }
}

static double overlay_alpha(int *vis_, int closing, double t0, double dur, double now) {
    double e = ease_out((now - t0) / dur);
    if (e < 1) animating = 1;
    if (closing && e >= 1) { *vis_ = 0; return 0; }
    return closing ? 1 - e : e;
}

static void paint_menu(cairo_t *cr, double now) {
    if (!menu.vis) return;
    double a = overlay_alpha(&menu.vis, menu.closing, menu.t0, 150, now);
    if (!menu.vis) return;
    double oy = -8 * (1 - a);
    panel(cr, menu.x, menu.y + oy, menu.w, menu.h, 10, a);
    if (menu.hover >= 0 && menu.active) {
        double ty = menu_item_y(menu.hover);
        if (menu.hl < 0) menu.hl = ty;
        approach(&menu.hl, ty, 35);
        rrect(cr, menu.x + 5, menu.hl + oy, menu.w - 10, 28, 6);
        col(cr, ACCENT, 0.95 * a);
        cairo_fill(cr);
    } else {
        menu.hl = -1;
    }
    double y = menu.y + 5 + oy;
    for (int i = 0; i < menu.n; i++) {
        const MItem *m = &menu.it[i];
        if (!m->label) {
            cairo_rectangle(cr, menu.x + 12, y + 4, menu.w - 24, 1);
            col(cr, 0xffffff, 0.12 * a);
            cairo_fill(cr);
            y += 9;
            continue;
        }
        draw_icon(cr, icon_get(m->icon, 18), menu.x + 14, y + 5, 18, a);
        text(cr, FONT, m->label, menu.x + 42, y + 14, 0, 0, TXT, a);
        y += 28;
    }
}

static void paint_launcher(cairo_t *cr, double now) {
    if (!L.vis) return;
    double a = overlay_alpha(&L.vis, L.closing, L.t0, 160, now);
    if (!L.vis) return;
    approach(&L.h, L_target_h(), 50);
    double s = lerp(0.96, 1, a), x = L_x(), y = L_y(), h = L.h;
    cairo_save(cr);
    cairo_translate(cr, x + LW / 2.0, y + 29);
    cairo_scale(cr, s, s);
    cairo_translate(cr, -(x + LW / 2.0), -(y + 29));
    panel(cr, x, y, LW, h, 14, a);
    cairo_arc(cr, x + 30, y + 27, 7.5, 0, 2 * M_PI);       /* magnifier */
    col(cr, TXT2, a);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
    cairo_move_to(cr, x + 35.5, y + 32.5);
    cairo_line_to(cr, x + 41, y + 38);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_stroke(cr);
    if (L.text[0]) {
        int tw = text(cr, FONT_BIG, L.text, x + 54, y + 29, LW - 80, 0, TXT, a);
        cairo_rectangle(cr, x + 56 + tw, y + 17, 2, 24);
        col(cr, ACCENT, a);
        cairo_fill(cr);
    } else {
        cairo_rectangle(cr, x + 54, y + 17, 2, 24);
        col(cr, ACCENT, a);
        cairo_fill(cr);
        text(cr, FONT_BIG, "Search apps", x + 62, y + 29, 0, 0, TXT2, 0.7 * a);
    }
    if (h > 62) {
        cairo_save(cr);
        cairo_rectangle(cr, x, y + 57, LW, h - 57);
        cairo_clip(cr);
        cairo_rectangle(cr, x + 14, y + 57, LW - 28, 1);
        col(cr, 0xffffff, 0.1 * a);
        cairo_fill(cr);
        double ry0 = y + 66;
        if (L.nr) {
            double ty = ry0 + L.sel * LROW;
            if (L.hl < 0) L.hl = ty;
            approach(&L.hl, ty, 35);
            rrect(cr, x + 8, L.hl, LW - 16, LROW - 2, 8);
            col(cr, ACCENT, 0.9 * a);
            cairo_fill(cr);
        }
        for (int i = 0; i < L.nr; i++) {
            double ry = ry0 + i * LROW;
            draw_icon(cr, icon_get(L.r[i].icon, 32), x + 20, ry + 6, 32, a);
            text(cr, FONT_B, L.r[i].title, x + 64, ry + 15, LW - 100, 0, TXT, a);
            text(cr, FONT, L.r[i].sub, x + 64, ry + 31, LW - 100, 0, i == L.sel ? 0xdbeaf5 : TXT2, a);
        }
        cairo_restore(cr);
    }
    cairo_restore(cr);
}

static void paint_switcher(cairo_t *cr, double now) {
    if (!S.vis) return;
    double a = overlay_alpha(&S.vis, S.closing, S.t0, 120, now);
    if (!S.vis || !S.n) { if (!S.n) S.vis = 0; return; }
    int cell = 96, isz = 72;
    double w = S.n * cell + 32, h = cell + 58, x = (sw - w) / 2, y = (sh - h) / 2.3;
    panel(cr, x, y, w, h, 18, a);
    double tx = x + 16 + S.idx * cell;
    if (S.hl < 0) S.hl = tx;
    approach(&S.hl, tx, 30);
    rrect(cr, S.hl + 2, y + 14, cell - 4, cell - 4, 14);
    col(cr, 0xffffff, 0.16 * a);
    cairo_fill(cr);
    for (int i = 0; i < S.n; i++) {
        Client *c = S.list[i];
        double ix = x + 16 + i * cell + (cell - isz) / 2.0, iy = y + 14 + (cell - 4 - isz) / 2.0;
        draw_icon(cr, client_icon(c, isz), ix, iy, isz, a * (c->min ? 0.55 : 1));
    }
    Client *c = S.list[S.idx];
    text(cr, FONT, c->title[0] ? c->title : c->cls, x + w / 2, y + h - 22, (int)w - 30, 1, TXT, a);
}

static void paint_dialog(cairo_t *cr, double now) {
    if (!D.vis) return;
    double a = overlay_alpha(&D.vis, D.closing, D.t0, 170, now);
    if (!D.vis) return;
    cairo_rectangle(cr, 0, 0, sw, sh);
    col(cr, 0x000000, 0.35 * a);
    cairo_fill(cr);
    double x = D_x(), y = D_y(), s = lerp(0.92, 1, a);
    cairo_save(cr);
    cairo_translate(cr, x + DW / 2.0, y + DH / 2.0);
    cairo_scale(cr, s, s);
    cairo_translate(cr, -(x + DW / 2.0), -(y + DH / 2.0));
    panel(cr, x, y, DW, DH, 14, a);
    const char *icon = D.kind == ACT_RESTART ? "system-reboot" : D.kind == ACT_SHUTDOWN ? "system-shutdown" : "system-log-out";
    const char *title = D.kind == ACT_RESTART ? "Restart now?" : D.kind == ACT_SHUTDOWN ? "Shut down now?" : "Log out now?";
    const char *msg = D.kind == ACT_RESTART ? "yadwOS will close your apps and restart."
                    : D.kind == ACT_SHUTDOWN ? "yadwOS will close your apps and turn off."
                    : "Your apps will close and the desktop will start again.";
    const char *ok = D.kind == ACT_RESTART ? "Restart" : D.kind == ACT_SHUTDOWN ? "Shut Down" : "Log Out";
    draw_icon(cr, icon_get(icon, 56), x + DW / 2.0 - 28, y + 20, 56, a);
    text(cr, FONT_H, title, x + DW / 2.0, y + 96, 0, 1, TXT, a);
    text(cr, FONT, msg, x + DW / 2.0, y + 120, DW - 40, 1, TXT2, a);
    double by = y + DH - 54;
    double bxs[2] = { x + 20, x + DW - 185 };
    double target = bxs[D.hover == 0 ? 0 : 1];
    if (D.hl < 0) D.hl = target;
    approach(&D.hl, target, 35);
    for (int i = 0; i < 2; i++) {
        rrect(cr, bxs[i], by, 165, 34, 8);
        col(cr, 0xffffff, 0.09 * a);
        cairo_fill(cr);
    }
    rrect(cr, D.hl, by, 165, 34, 8);
    col(cr, ACCENT, a);
    cairo_fill(cr);
    text(cr, FONT_B, "Cancel", bxs[0] + 82.5, by + 17, 0, 1, TXT, a);
    text(cr, FONT_B, ok, bxs[1] + 82.5, by + 17, 0, 1, TXT, a);
    cairo_restore(cr);
}

static void paint_snap(cairo_t *cr) {
    double target = snapv.on ? 1 : 0;
    approach(&snapv.a, target, 60);
    if (snapv.a < 0.01) return;
    if (snapv.on) {
        approach(&snapv.x, snapv.t[0], 45);
        approach(&snapv.y, snapv.t[1], 45);
        approach(&snapv.w, snapv.t[2], 45);
        approach(&snapv.h, snapv.t[3], 45);
    }
    rrect(cr, snapv.x, snapv.y, snapv.w, snapv.h, RADIUS + 2);
    col(cr, 0xffffff, 0.12 * snapv.a);
    cairo_fill(cr);
    rrect(cr, snapv.x + 0.5, snapv.y + 0.5, snapv.w - 1, snapv.h - 1, RADIUS + 2);
    col(cr, 0xffffff, 0.4 * snapv.a);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
}

static void paint(double now) {
    frame_dt = last_paint > 0 ? now - last_paint : 16;
    if (frame_dt > 50) frame_dt = 50;
    if (frame_dt < 1) frame_dt = 1;
    animating = 0;
    if (stack_dirty) restack();
    cairo_t *cr = cairo_create(backsurf);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(cr, wall, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    if (wall_old) {
        double e = (now - wall_t0) / 700;
        if (e >= 1) { cairo_surface_destroy(wall_old); wall_old = NULL; }
        else {
            animating = 1;
            cairo_set_source_surface(cr, wall_old, 0, 0);
            cairo_paint_with_alpha(cr, 1 - ease_in_out(e));
        }
    }
    for (int pass = 0; pass < 2; pass++)          /* windows flying into the dock go over the others */
        for (int i = 0; i < nstack; i++) {
            Win *w = stack[i];
            if (!w->io) continue;
            Client *c = client_by_frame(w->id);
            int flying = c && c->anim == A_MIN;
            if (flying != pass) continue;
            if (c) paint_client(cr, c, w, now);
            else if (w->mapped) paint_plain(cr, w);
        }
    paint_snap(cr);
    if (!(focused && focused->full && !focused->anim)) {
        paint_bar(cr, now);
        paint_dock(cr, now);
    }
    paint_switcher(cr, now);
    paint_menu(cr, now);
    paint_launcher(cr, now);
    paint_dialog(cr, now);
    double e = (now - start_t0) / 700;                 /* the desktop fades in at login */
    if (e < 1) {
        animating = 1;
        cairo_rectangle(cr, 0, 0, sw, sh);
        col(cr, 0x000000, 1 - ease_in_out(e));
        cairo_fill(cr);
    }
    cairo_destroy(cr);
    cairo_surface_flush(backsurf);
    XCopyArea(dpy, back, overlay, copygc, 0, 0, sw, sh, 0, 0);
    XSync(dpy, False);
}

/* ---------------------------------------------------------------- input */
static void start_drag(Client *c, int mode, int edge, int px, int py) {
    drag = mode;
    drag_c = c;
    drag_edge = edge;
    drag_px = px;
    drag_py = py;
    drag_x = c->x; drag_y = c->y; drag_w = c->w; drag_h = c->h;
    drag_snap = 0;
    snapv.on = 0;
}

static int snap_target(int px, int py, double r[4]) {
    double m[4];
    max_rect(m);
    double hw = (m[2] - GAP) / 2;
    if (py <= BAR_H / 2) { memcpy(r, m, sizeof m); return 1; }
    if (px <= 4) { r[0] = m[0]; r[1] = m[1]; r[2] = hw; r[3] = m[3]; return 2; }
    if (px >= sw - 5) { r[0] = m[0] + hw + GAP; r[1] = m[1]; r[2] = hw; r[3] = m[3]; return 3; }
    return 0;
}

static void drag_motion(int xr, int yr) {
    Client *c = drag_c;
    if (!c) return;
    int dx = xr - drag_px, dy = yr - drag_py;
    if (drag == DRAG_MOVE) {
        if (c->max && (abs(dx) > 8 || abs(dy) > 8)) {       /* pulling a zoomed window out: back to its size */
            c->max = 0;
            double rel = (double)(drag_px - (c->x - c->bw)) / (c->w + 2 * c->bw);
            c->w = c->ow; c->h = c->oh;
            drag_x = (int)(drag_px - rel * (c->w + 2 * c->bw)) + c->bw;
            drag_w = c->w; drag_h = c->h;
            place(c);
            draw_frame(c);
        }
        c->x = drag_x + dx;
        c->y = drag_y + dy;
        if (c->y - c->th < BAR_H) c->y = BAR_H + c->th;
        int fx, fy, fw, fh;
        frame_rect(c, &fx, &fy, &fw, &fh);
        XMoveWindow(dpy, c->frame, fx, fy);
        send_configure(c);
        double r[4];
        int k = c->fixed ? 0 : snap_target(xr, yr, r);
        if (k && !snapv.on) {
            double v[4];
            vis_rect(c, v);
            snapv.x = v[0]; snapv.y = v[1]; snapv.w = v[2]; snapv.h = v[3];
        }
        snapv.on = k != 0;
        drag_snap = k;
        if (k) memcpy(snapv.t, r, sizeof r);
    } else {
        int nw = drag_w, nh = drag_h;
        if (drag_edge & E_R) nw = drag_w + dx;
        if (drag_edge & E_B) nh = drag_h + dy;
        if (drag_edge & E_L) nw = drag_w - dx;
        if (drag_edge & E_T) nh = drag_h - dy;
        apply_limits(c, &nw, &nh);
        int nx = (drag_edge & E_L) ? drag_x + drag_w - nw : drag_x;
        int ny = (drag_edge & E_T) ? drag_y + drag_h - nh : drag_y;
        if ((drag_edge & E_T) && ny - c->th < BAR_H) { ny = BAR_H + c->th; nh = drag_y + drag_h - ny; }
        c->x = nx; c->y = ny; c->w = nw; c->h = nh;
        c->max = 0;
        place(c);
        draw_frame(c);
    }
    dirty = 1;
}

static void end_drag(void) {
    Client *c = drag_c;
    if (c && drag == DRAG_MOVE && drag_snap) {
        double r[4];
        memcpy(r, snapv.t, sizeof r);
        if (!c->max) { c->ox = drag_x; c->oy = drag_y; c->ow = drag_w; c->oh = drag_h; }
        c->max = 1;
        set_geom_animated(c, r[0], r[1], r[2], r[3]);
    }
    drag = DRAG_NONE;
    drag_c = NULL;
    drag_snap = 0;
    snapv.on = 0;
    dirty = 1;
}

static void overlay_click(XButtonEvent *e) {
    if (e->type != ButtonPress) return;
    if (D.active) {
        int h = dialog_hit(e->x_root, e->y_root);
        if (h >= 0) close_dialog(h == 1);
        return;
    }
    if (L.active) {
        double x = L_x(), y = L_y();
        if (e->x_root >= x && e->x_root < x + LW && e->y_root >= y && e->y_root < y + L.h) {
            int i = (int)((e->y_root - (y + 66)) / LROW);
            if (e->y_root >= y + 66 && i >= 0 && i < L.nr) launcher_run(i);
        } else {
            close_launcher();
        }
        return;
    }
    if (menu.active) {
        int i = menu_hit(e->x_root, e->y_root);
        if (i >= 0) { int a = menu.it[i].act; close_menu(); act(a); return; }
        int on_y = e->y_root < BAR_H && e->x_root < 42;
        close_menu();
        (void)on_y;                                  /* clicking the Y again just closes it */
    }
}

static void overlay_motion(int x, int y) {
    if (D.active) {
        int h = dialog_hit(x, y);
        if (h >= 0 && h != D.hover) { D.hover = h; dirty = 1; }
    } else if (L.active) {
        double lx = L_x(), ly = L_y() + 66;
        int i = (int)floor((y - ly) / LROW);
        if (x >= lx && x < lx + LW && y >= ly && i >= 0 && i < L.nr && i != L.sel) { L.sel = i; dirty = 1; }
    } else if (menu.active) {
        int i = menu_hit(x, y);
        if (i != menu.hover) { menu.hover = i; dirty = 1; }
        if (menu.ymenu && y < BAR_H && x >= 42 && x < 250) { }   /* nothing on the rest of the bar */
    }
}

static void on_button(XButtonEvent *e) {
    int ours = e->window == root || e->window == catcher || e->window == bar_in || e->window == dock_in;
    Client *c = ours ? NULL : find_client(e->window);
    if (e->type == ButtonPress && !ours && (!c || e->window == c->win))
        XAllowEvents(dpy, ReplayPointer, CurrentTime);   /* clicks inside apps go on to the app */

    if (e->type == ButtonRelease && drag) { end_drag(); return; }
    if (e->window == catcher) { overlay_click(e); return; }
    if (e->window == bar_in) {
        if (e->type == ButtonPress && e->button == Button1 && e->x < 42) {
            if (menu.active && menu.ymenu) close_menu();
            else open_menu(YMENU, sizeof YMENU / sizeof *YMENU, 6, BAR_H + 3, 1);
        }
        return;
    }
    if (e->window == dock_in) {
        if (e->type == ButtonPress && e->button == Button1) dock_click(e->x_root);
        return;
    }
    if (e->window == root) {
        if (e->type != ButtonPress) return;
        if (e->subwindow && (e->state & Mod1Mask)) {           /* Alt+drag */
            Client *t = find_client(e->subwindow);
            if (!t || t->min || t->full) return;
            focus(t);
            if (e->button == Button1) start_drag(t, DRAG_MOVE, 0, e->x_root, e->y_root);
            else if (e->button == Button3 && !t->fixed) start_drag(t, DRAG_RESIZE, E_R | E_B, e->x_root, e->y_root);
            return;
        }
        if (!e->subwindow && e->button == Button3)
            open_menu(DMENU, sizeof DMENU / sizeof *DMENU, e->x_root, e->y_root, 0);
        return;
    }
    if (!c || c->min) return;
    if (e->window == c->win) { if (c != focused) focus(c); return; }
    /* the frame */
    int lx = e->x - c->m, ly = e->y - c->m;
    if (e->type == ButtonRelease) {
        if (light_c == c && light_c_btn >= 0 && light_hit(c, lx, ly) == light_c_btn) {
            int b = light_c_btn;
            light_c = NULL;
            light_c_btn = -1;
            if (b == 0) close_client(c);
            else if (b == 1) minimize(c);
            else zoom(c);
        }
        light_c = NULL;
        light_c_btn = -1;
        return;
    }
    if (c != focused) focus(c);
    if (e->button != Button1) return;
    int edge = edge_at(c, e->x, e->y);
    if (edge) { start_drag(c, DRAG_RESIZE, edge, e->x_root, e->y_root); return; }
    if (ly >= 0 && ly < c->th) {
        int b = light_hit(c, lx, ly);
        if (b >= 0) { light_c = c; light_c_btn = b; return; }
        if (last_click_c == c && e->time - last_click < 400) {   /* double-click the title: zoom */
            last_click_c = NULL;
            zoom(c);
            return;
        }
        last_click_c = c;
        last_click = e->time;
        if (!c->full) start_drag(c, DRAG_MOVE, 0, e->x_root, e->y_root);
    }
}

static void on_motion(XMotionEvent *e) {
    if (drag) {
        XEvent next;
        while (XCheckTypedEvent(dpy, MotionNotify, &next)) e = &next.xmotion;   /* only the newest position */
        drag_motion(e->x_root, e->y_root);
        return;
    }
    if (e->window == catcher) { overlay_motion(e->x_root, e->y_root); return; }
    if (e->window == bar_in) {
        int h = e->x < 42;
        if (h != bar_hover) { bar_hover = h; dirty = 1; }
        return;
    }
    if (e->window == dock_in) { dock_mx = e->x_root; dirty = 1; return; }
    Client *c = find_client(e->window);
    if (!c || e->window != c->frame) return;
    int edge = edge_at(c, e->x, e->y);
    if (edge != c->edge) { c->edge = edge; XDefineCursor(dpy, c->frame, cur_edge[edge]); }
    int lx = e->x - c->m, ly = e->y - c->m;
    int hg = c->th && ly >= 0 && ly < c->th && lx >= 0 && lx < 72;
    if (hg != c->hover_group) { c->hover_group = hg; draw_frame(c); }
}

static void on_crossing(XCrossingEvent *e) {
    if (e->window == dock_in) {
        if (e->type == EnterNotify) {
            if (!dock_hover) { dock_hover = 1; dock_set_input(); }
            dock_mx = e->x_root;
        } else if (e->mode == NotifyNormal && e->detail != NotifyInferior) {
            dock_hover = 0;
            dock_mx = -1;
            dock_set_input();
        }
        dirty = 1;
        return;
    }
    if (e->window == bar_in && e->type == LeaveNotify) { bar_hover = 0; dirty = 1; return; }
    if (e->type == LeaveNotify) {
        Client *c = find_client(e->window);
        if (c && e->window == c->frame && c->hover_group && e->detail != NotifyInferior) {
            c->hover_group = 0;
            draw_frame(c);
        }
    }
}

static void grab_key(KeySym sym, unsigned int mod) {
    KeyCode k = XKeysymToKeycode(dpy, sym);
    if (!k) return;
    unsigned int extra[] = { 0, LockMask, (unsigned)numlock, (unsigned)numlock | LockMask };
    for (int i = 0; i < 4; i++) XGrabKey(dpy, k, mod | extra[i], root, True, GrabModeAsync, GrabModeAsync);
}

static void setup_keys(void) {
    XModifierKeymap *mm = XGetModifierMapping(dpy);
    KeyCode nl = XKeysymToKeycode(dpy, XK_Num_Lock);
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < mm->max_keypermod; j++)
            if (nl && mm->modifiermap[i * mm->max_keypermod + j] == nl) numlock = 1 << i;
    XFreeModifiermap(mm);
    XUngrabKey(dpy, AnyKey, AnyModifier, root);
    unsigned int both[] = { Mod4Mask, Mod1Mask };
    for (int i = 0; i < 2; i++) { grab_key(XK_Return, both[i]); grab_key(XK_space, both[i]); }
    grab_key(XK_Tab, Mod1Mask);
    grab_key(XK_Tab, Mod1Mask | ShiftMask);
    grab_key(XK_F4, Mod1Mask);
    KeySym super_keys[] = { XK_q, XK_f, XK_m, XK_e, XK_Up, XK_Down, XK_Left, XK_Right };
    for (size_t i = 0; i < sizeof super_keys / sizeof *super_keys; i++) grab_key(super_keys[i], Mod4Mask);
}

static void on_key(XKeyEvent *e) {
    char buf[32];
    KeySym sym = NoSymbol;
    int n = XLookupString(e, buf, sizeof buf, &sym, NULL);
    KeySym base = XkbKeycodeToKeysym(dpy, e->keycode, 0, 0);
    unsigned int st = e->state & (ShiftMask | ControlMask | Mod1Mask | Mod4Mask);
    if (e->type == KeyRelease) {
        if (S.active && (base == XK_Alt_L || base == XK_Alt_R || base == XK_Meta_L || base == XK_Meta_R)) close_switcher(1);
        return;
    }
    if (S.active) {
        if (base == XK_Tab || base == XK_Right) S.idx = (S.idx + ((st & ShiftMask) && base == XK_Tab ? S.n - 1 : 1)) % S.n;
        else if (base == XK_Left) S.idx = (S.idx + S.n - 1) % S.n;
        else if (base == XK_Escape) close_switcher(0);
        else if (base == XK_Return) close_switcher(1);
        dirty = 1;
        return;
    }
    if (D.active) {
        if (sym == XK_Escape) close_dialog(0);
        else if (sym == XK_Return || sym == XK_KP_Enter) close_dialog(D.hover == 1);
        else if (sym == XK_Left || sym == XK_Right || sym == XK_Tab) D.hover = !D.hover;
        dirty = 1;
        return;
    }
    if (L.active) {
        if (sym == XK_Escape) close_launcher();
        else if (sym == XK_Return || sym == XK_KP_Enter) launcher_run(L.sel);
        else if (sym == XK_Down) { if (L.sel < L.nr - 1) L.sel++; }
        else if (sym == XK_Up) { if (L.sel > 0) L.sel--; }
        else if (sym == XK_BackSpace) {
            size_t l = strlen(L.text);
            if (l) { L.text[l - 1] = 0; L.sel = 0; launcher_update(); }
        } else if (base == XK_space && (st & (Mod1Mask | Mod4Mask))) close_launcher();
        else if ((st & ControlMask) && base == XK_u) { L.text[0] = 0; launcher_update(); }
        else if (n == 1 && isprint((unsigned char)buf[0]) && !(st & (ControlMask | Mod1Mask | Mod4Mask))) {
            size_t l = strlen(L.text);
            if (l + 1 < sizeof L.text) { L.text[l] = buf[0]; L.text[l + 1] = 0; L.sel = 0; launcher_update(); }
        }
        dirty = 1;
        return;
    }
    if (menu.active) {
        if (sym == XK_Escape) close_menu();
        else if (sym == XK_Down || sym == XK_Up) {
            int d = sym == XK_Down ? 1 : -1, i = menu.hover;
            for (int k = 0; k < menu.n; k++) {
                i = i < 0 ? (d > 0 ? 0 : menu.n - 1) : (i + d + menu.n) % menu.n;
                if (menu.it[i].label) break;
            }
            menu.hover = i;
        } else if ((sym == XK_Return || sym == XK_KP_Enter) && menu.hover >= 0) {
            int a = menu.it[menu.hover].act;
            close_menu();
            act(a);
        }
        dirty = 1;
        return;
    }
    int super = st & Mod4Mask, alt = st & Mod1Mask;
    if (base == XK_Return && (super || alt)) act(ACT_TERMINAL);
    else if (base == XK_space && (super || alt)) open_launcher();
    else if (base == XK_Tab && alt) open_switcher(st & ShiftMask);
    else if ((base == XK_F4 && alt) || (base == XK_q && super)) close_client(focused);
    else if (super && (base == XK_f || base == XK_Up)) zoom(focused);
    else if (super && base == XK_m) minimize(focused);
    else if (super && base == XK_Down) { if (focused && focused->max) zoom(focused); else minimize(focused); }
    else if (super && base == XK_Left) tile(focused, 0);
    else if (super && base == XK_Right) tile(focused, 1);
    else if (super && base == XK_e) act(ACT_FILES);
}

/* ---------------------------------------------------------------- events */
static void handle(XEvent *ev) {
    Client *c;
    Win *w;
    switch (ev->type) {
    case MapRequest:
        if ((c = find_client(ev->xmaprequest.window))) restore(c);
        else manage(ev->xmaprequest.window, 1);
        break;
    case ConfigureRequest: {
        XConfigureRequestEvent *e = &ev->xconfigurerequest;
        if ((c = find_client(e->window)) && e->window == c->win) {
            if (!c->full && !c->max && !(drag && drag_c == c)) {
                int nw = (e->value_mask & CWWidth) ? e->width : c->w, nh = (e->value_mask & CWHeight) ? e->height : c->h;
                apply_limits(c, &nw, &nh);
                c->w = nw;
                c->h = nh;
                if (e->value_mask & CWX) c->x = e->x;
                if (e->value_mask & CWY) c->y = e->y < BAR_H + c->th ? BAR_H + c->th : e->y;
                place(c);
                draw_frame(c);
            } else {
                send_configure(c);
            }
        } else {
            XWindowChanges wc = { e->x, e->y, e->width, e->height, e->border_width, e->above, e->detail };
            XConfigureWindow(dpy, e->window, e->value_mask, &wc);
        }
        break;
    }
    case CreateNotify:
        if (ev->xcreatewindow.parent == root) win_add(ev->xcreatewindow.window);
        break;
    case DestroyNotify:
        if (ev->xdestroywindow.event == root) win_remove(ev->xdestroywindow.window);
        else if ((c = find_client(ev->xdestroywindow.window)) && c->win == ev->xdestroywindow.window) unmanage(c, 1);
        break;
    case UnmapNotify:
        if (ev->xunmap.event == root) {
            if ((w = win_find(ev->xunmap.window))) { w->mapped = 0; win_release(w); stack_dirty = dirty = 1; }
        } else if ((c = find_client(ev->xunmap.window)) && c->win == ev->xunmap.window && ev->xunmap.event == c->frame) {
            unmanage(c, 0);
        }
        break;
    case MapNotify:
        if (ev->xmap.event == root && (w = win_add(ev->xmap.window))) {
            w->mapped = 1;
            win_release(w);
            stack_dirty = dirty = 1;
        }
        break;
    case ConfigureNotify:
        if (ev->xconfigure.event == root && (w = win_find(ev->xconfigure.window))) {
            XConfigureEvent *e = &ev->xconfigure;
            if (e->width != w->w || e->height != w->h || e->border_width != w->bw) win_release(w);
            w->x = e->x; w->y = e->y; w->w = e->width; w->h = e->height; w->bw = e->border_width;
            stack_dirty = dirty = 1;
        }
        break;
    case ReparentNotify:
        if (ev->xreparent.event == root) {
            if (ev->xreparent.parent == root) win_add(ev->xreparent.window);
            else win_remove(ev->xreparent.window);
        }
        break;
    case CirculateNotify:
        stack_dirty = dirty = 1;
        break;
    case Expose:
        if (ev->xexpose.window == overlay) dirty = 1;
        else if (ev->xexpose.count == 0 && (c = find_client(ev->xexpose.window)) && ev->xexpose.window == c->frame) draw_frame(c);
        break;
    case PropertyNotify:
        if ((c = find_client(ev->xproperty.window)) && ev->xproperty.window == c->win) {
            Atom a = ev->xproperty.atom;
            if (a == XA_WM_NAME || a == A[NET_WM_NAME]) {
                update_title(c);
                draw_frame(c);
                if (S.vis) dirty = 1;
            } else if (a == XA_WM_NORMAL_HINTS || a == XA_WM_HINTS) {
                update_hints(c);
            } else if (a == A[NET_WM_ICON]) {
                char key[32];
                snprintf(key, sizeof key, "#%lx@", c->win);
                icache_forget(key);
                dirty = 1;
            } else if (a == A[WM_PROTOCOLS]) {
                update_protocols(c);
            }
        }
        break;
    case ClientMessage: {
        XClientMessageEvent *e = &ev->xclient;
        if (!(c = find_client(e->window))) break;
        if (e->message_type == A[NET_ACTIVE_WINDOW]) restore(c);
        else if (e->message_type == A[NET_CLOSE_WINDOW]) close_client(c);
        else if (e->message_type == A[WM_CHANGE_STATE] && e->data.l[0] == IconicState) minimize(c);
        else if (e->message_type == A[NET_WM_STATE] &&
                 ((Atom)e->data.l[1] == A[NET_WM_STATE_FULLSCREEN] || (Atom)e->data.l[2] == A[NET_WM_STATE_FULLSCREEN]))
            set_fullscreen(c, e->data.l[0] == 1 ? 1 : e->data.l[0] == 0 ? 0 : !c->full);
        break;
    }
    case ButtonPress:
    case ButtonRelease: on_button(&ev->xbutton); break;
    case MotionNotify: on_motion(&ev->xmotion); break;
    case EnterNotify:
    case LeaveNotify: on_crossing(&ev->xcrossing); break;
    case KeyPress:
    case KeyRelease: on_key(&ev->xkey); break;
    case MappingNotify:
        if (ev->xmapping.request == MappingKeyboard || ev->xmapping.request == MappingModifier) {
            XRefreshKeyboardMapping(&ev->xmapping);
            setup_keys();
        }
        break;
    default:
        if (ev->type == damage_ev + XDamageNotify) {
            XDamageSubtract(dpy, ((XDamageNotifyEvent *)ev)->damage, None, None);
            dirty = 1;
        }
    }
}

static void tick(double now) {
    static double last_sec, last_dock;
    static int last_min = -1;
    if (now - last_sec >= 1000) {
        last_sec = now;
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        if (tm.tm_min != last_min) { last_min = tm.tm_min; dirty = 1; }
        int need = menu.active || L.active || D.active || S.active;
        if (need && !kb_grabbed) overlays_sync();
    }
    if (now - last_dock >= 10000) {                   /* apps installed meanwhile join the dock */
        last_dock = now;
        int sig = 0;
        for (int i = 0; i < npins; i++) sig = sig * 3 + pin_available(&pins[i]);
        if (sig != pins_sig) { pins_sig = sig; rebuild_dock(); }
    }
}

static Window input_window(int x, int y, int w, int h, long mask) {
    XSetWindowAttributes a;
    memset(&a, 0, sizeof a);
    a.override_redirect = True;
    a.event_mask = mask;
    return XCreateWindow(dpy, root, x, y, w, h, 0, 0, InputOnly, CopyFromParent, CWOverrideRedirect | CWEventMask, &a);
}

static Cursor load_cursor(const char *name, unsigned int fallback) {
    Cursor c = XcursorLibraryLoadCursor(dpy, name);
    return c ? c : XCreateFontCursor(dpy, fallback);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    setlocale(LC_ALL, "");
    if (!(dpy = XOpenDisplay(NULL))) { fprintf(stderr, "yadwde: no X display\n"); return 1; }
    fcntl(ConnectionNumber(dpy), F_SETFD, FD_CLOEXEC);
    signal(SIGCHLD, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    scr = DefaultScreen(dpy);
    root = RootWindow(dpy, scr);
    sw = DisplayWidth(dpy, scr);
    sh = DisplayHeight(dpy, scr);
    vis = DefaultVisual(dpy, scr);
    depth = DefaultDepth(dpy, scr);
    cmap = DefaultColormap(dpy, scr);
    XInternAtoms(dpy, ATOM_NAMES, NATOMS, False, A);

    int ev_, err_, maj = 0, min_ = 0;
    if (!XCompositeQueryExtension(dpy, &ev_, &err_) || !XCompositeQueryVersion(dpy, &maj, &min_) || (maj == 0 && min_ < 3)) {
        fprintf(stderr, "yadwde: the X server has no Composite extension\n");
        return 1;
    }
    if (!XDamageQueryExtension(dpy, &damage_ev, &damage_err) || !XFixesQueryExtension(dpy, &ev_, &err_)) {
        fprintf(stderr, "yadwde: the X server has no Damage/XFixes extension\n");
        return 1;
    }
    char cm_name[32];
    snprintf(cm_name, sizeof cm_name, "_NET_WM_CM_S%d", scr);
    Atom cm = XInternAtom(dpy, cm_name, False);
    if (XGetSelectionOwner(dpy, cm) != None) { fprintf(stderr, "yadwde: another compositor is running\n"); return 1; }

    XSetErrorHandler(wm_check);
    XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask | ButtonPressMask | PropertyChangeMask);
    XSync(dpy, False);
    if (other_wm) { fprintf(stderr, "yadwde: another window manager is running\n"); return 1; }
    XCompositeRedirectSubwindows(dpy, root, CompositeRedirectManual);
    XSync(dpy, False);
    if (other_wm) { fprintf(stderr, "yadwde: could not take over drawing the screen\n"); return 1; }
    XSetErrorHandler(xerror);

    overlay = XCompositeGetOverlayWindow(dpy, root);
    XserverRegion empty = XFixesCreateRegion(dpy, NULL, 0);
    XFixesSetWindowShapeRegion(dpy, overlay, ShapeInput, 0, 0, empty);
    XFixesDestroyRegion(dpy, empty);
    XSelectInput(dpy, overlay, ExposureMask);
    back = XCreatePixmap(dpy, root, sw, sh, depth);
    backsurf = cairo_xlib_surface_create(dpy, back, vis, sw, sh);
    copygc = XCreateGC(dpy, overlay, 0, NULL);

    checkwin = input_window(-10, -10, 1, 1, 0);
    XSetSelectionOwner(dpy, cm, checkwin, CurrentTime);
    XChangeProperty(dpy, checkwin, A[NET_SUPPORTING_WM_CHECK], XA_WINDOW, 32, PropModeReplace, (unsigned char *)&checkwin, 1);
    XChangeProperty(dpy, root, A[NET_SUPPORTING_WM_CHECK], XA_WINDOW, 32, PropModeReplace, (unsigned char *)&checkwin, 1);
    XChangeProperty(dpy, checkwin, A[NET_WM_NAME], A[UTF8_STRING], 8, PropModeReplace, (unsigned char *)"yadwde", 6);
    Atom sup[] = { A[NET_SUPPORTED], A[NET_WM_NAME], A[NET_ACTIVE_WINDOW], A[NET_CLIENT_LIST], A[NET_WM_WINDOW_TYPE],
                   A[NET_WM_STATE], A[NET_WM_STATE_FULLSCREEN], A[NET_CLOSE_WINDOW], A[NET_FRAME_EXTENTS],
                   A[NET_SUPPORTING_WM_CHECK], A[NET_WM_ICON] };
    XChangeProperty(dpy, root, A[NET_SUPPORTED], XA_ATOM, 32, PropModeReplace, (unsigned char *)sup, sizeof sup / sizeof *sup);

    cur_ptr = load_cursor("left_ptr", XC_left_ptr);
    cur_move = load_cursor("fleur", XC_fleur);
    cur_edge[0] = cur_ptr;
    cur_edge[E_L] = load_cursor("left_side", XC_left_side);
    cur_edge[E_R] = load_cursor("right_side", XC_right_side);
    cur_edge[E_T] = load_cursor("top_side", XC_top_side);
    cur_edge[E_B] = load_cursor("bottom_side", XC_bottom_side);
    cur_edge[E_L | E_T] = load_cursor("top_left_corner", XC_top_left_corner);
    cur_edge[E_R | E_T] = load_cursor("top_right_corner", XC_top_right_corner);
    cur_edge[E_L | E_B] = load_cursor("bottom_left_corner", XC_bottom_left_corner);
    cur_edge[E_R | E_B] = load_cursor("bottom_right_corner", XC_bottom_right_corner);
    for (int i = 0; i < 16; i++) if (!cur_edge[i]) cur_edge[i] = cur_ptr;
    XDefineCursor(dpy, root, cur_ptr);

    if (in_path("yadw-term")) { snprintf(term_base, sizeof term_base, "yadw-term"); term_st = 1; }
    else if (in_path("st")) { snprintf(term_base, sizeof term_base, "st -f 'Noto Sans Mono:size=12'"); term_st = 1; }
    else snprintf(term_base, sizeof term_base, "xterm -fa 'Noto Sans Mono' -fs 12 -bg '#14181d' -fg '#e9edf2'");

    make_shadow();
    load_settings();
    wall = make_wallpaper(wall_style);
    load_apps();
    load_pins();
    for (int i = 0; i < npins; i++) pins_sig = pins_sig * 3 + pin_available(&pins[i]);

    bar_in = input_window(0, 0, sw, BAR_H, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask);
    dock_in = input_window(0, sh - 1, 1, 1, ButtonPressMask | ButtonReleaseMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask);
    catcher = input_window(0, 0, sw, sh, ButtonPressMask | ButtonReleaseMask | PointerMotionMask);
    setup_keys();
    XGrabButton(dpy, Button1, Mod1Mask, root, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                GrabModeAsync, GrabModeAsync, None, cur_move);
    XGrabButton(dpy, Button3, Mod1Mask, root, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                GrabModeAsync, GrabModeAsync, None, cur_edge[E_R | E_B]);

    /* windows that were already there */
    Window r, p, *kids = NULL;
    unsigned int n = 0;
    if (XQueryTree(dpy, root, &r, &p, &kids, &n)) {
        for (unsigned int i = 0; i < n; i++) win_add(kids[i]);
        for (unsigned int i = 0; i < n; i++) {
            XWindowAttributes wa;
            if (kids[i] == bar_in || kids[i] == dock_in || kids[i] == catcher || kids[i] == checkwin || kids[i] == overlay) continue;
            if (XGetWindowAttributes(dpy, kids[i], &wa) && !wa.override_redirect && wa.map_state == IsViewable)
                manage(kids[i], 0);
        }
        if (kids) XFree(kids);
    }
    XMapWindow(dpy, bar_in);
    XMapWindow(dpy, dock_in);
    rebuild_dock();
    raise_ui();
    set_bar_name();
    bar_prev[0] = 0;
    start_t0 = now_ms();
    dirty = 1;

    int fd = ConnectionNumber(dpy);
    for (;;) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            handle(&ev);
        }
        double now = now_ms();
        tick(now);
        if ((dirty || animating) && now - last_paint >= 15) {
            dirty = 0;
            paint(now);
            last_paint = now;
            finish_anims();
            continue;
        }
        if (XEventsQueued(dpy, QueuedAfterFlush)) continue;
        double wait = (dirty || animating) ? 15 - (now - last_paint) : 1000;
        if (wait < 1) wait = 1;
        struct timeval tv = { (long)(wait / 1000), (long)(fmod(wait, 1000) * 1000) };
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(fd, &fds);
        select(fd + 1, &fds, NULL, NULL, &tv);
    }
}
