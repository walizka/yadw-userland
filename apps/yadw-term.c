/* yadw-term: the yadwOS terminal.
 *
 * An xterm-compatible terminal (256 colors, true color, alternate screen, bracketed paste, mouse
 * reporting, UTF-8 with wide characters) with what st doesn't have:
 *   - real scrollback (10000 lines): the mouse wheel scrolls it smoothly, with a scroll bar that
 *     fades in and out; Shift+PageUp/PageDown and Shift+Home/End too. Typing jumps back down.
 *     In full-screen apps (top, less, vim) the wheel moves through them like arrow keys.
 *   - select with the mouse (double-click a word, triple-click a line); the selection is copied
 *     at once, middle-click pastes it; Ctrl+Shift+C / Ctrl+Shift+V copy and paste (clipboard)
 *   - color themes (yadw, Midnight, Light, Ember, Matrix), a blinking cursor (block, underline or bar),
 *     Ctrl +/-/0 text size, Ctrl+Shift+N a new window, Ctrl+click opens a link in the browser
 *   - settings in ~/.config/yadw/terminal (font, size, theme, opacity, cursor, blink), which System
 *     Settings writes; SIGUSR1 makes open terminals apply them at once. Opacity below 100 makes the
 *     window see-through under yadwde.
 *
 * usage: yadw-term [-c class] [-t title] [-g COLSxROWS] [-f font] [-d dir] [-e command args...] */
#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xft/Xft.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrender.h>
#include <X11/keysym.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#define PAD      6
#define SB_MAX   10000
#define DEF_FONT "Noto Sans Mono"

/* ---------------------------------------------------------------- cells */
enum { AT_BOLD = 1, AT_DIM = 2, AT_ITALIC = 4, AT_UNDER = 8, AT_REV = 16, AT_HIDE = 32, AT_STRIKE = 64,
       AT_WIDE = 128, AT_DUMMY = 256, AT_WRAP = 512 };
#define C_DEF 0xff000000u
#define C_PAL 0x01000000u
#define C_RGB 0x02000000u

typedef struct { uint32_t ch, fg, bg; uint16_t at; } Cell;
typedef struct { Cell **line; int rows, cols; } Grid;
typedef struct { Cell *c; int n; } SLine;

/* color themes: name, foreground, background, cursor, selection, the 16 ANSI colors */
typedef struct { const char *name; uint32_t fg, bg, cur, sel, c[16]; } Theme;
static const Theme THEMES[] = {
    { "yadw", 0xe6eaef, 0x13171c, 0x3fd6f2, 0x2a5f7d,
      { 0x1d2228, 0xf2626b, 0x7ed491, 0xf5c26b, 0x5aa8f2, 0xc592f0, 0x4fd1e0, 0xd7dde3,
        0x5c6570, 0xff7b83, 0x9be8ab, 0xffd68a, 0x7dbcff, 0xd6aaff, 0x78e3ef, 0xf4f7fa } },
    { "Midnight", 0xd8def5, 0x0b0e1a, 0x8aa4ff, 0x2c3566,
      { 0x161a2c, 0xff6b8b, 0x7ee0b0, 0xffd27a, 0x6f9bff, 0xb18cff, 0x5fd7ff, 0xc9cfe6,
        0x4a5170, 0xff8aa3, 0x9ff0c8, 0xffe09c, 0x90b4ff, 0xc8aaff, 0x8ae4ff, 0xf2f4ff } },
    { "Light", 0x24292f, 0xf7f8fa, 0x1f6feb, 0xc6dcff,
      { 0x24292f, 0xcf222e, 0x1a7f37, 0x9a6700, 0x0969da, 0x8250df, 0x1b7c83, 0x6e7781,
        0x57606a, 0xe5534b, 0x2da44e, 0xbf8700, 0x218bff, 0xa475f9, 0x3192aa, 0x8c959f } },
    { "Ember", 0xf0e3d4, 0x1b1411, 0xffa657, 0x5a3626,
      { 0x2a201b, 0xf0705a, 0xa5c96b, 0xf5b85a, 0x7fa9d8, 0xd892b8, 0x7fcbb8, 0xe0d2c2,
        0x6b5a4e, 0xff8a73, 0xbfe08a, 0xffcd7a, 0x9cc2ec, 0xeaaacb, 0x9be0cf, 0xfff4e6 } },
    { "Matrix", 0x8cff9e, 0x020804, 0x3cf07a, 0x1f5a2e,
      { 0x0b1a0f, 0x5fd77a, 0x3cf07a, 0xa8ff9e, 0x2fbf5a, 0x6fe08a, 0x7dffb0, 0xb8ffc4,
        0x2c5a36, 0x7ff09a, 0x6dff9c, 0xd0ffc8, 0x50d878, 0x96f0aa, 0xa6ffc8, 0xe4ffe8 } },
};
#define NTHEMES (int)(sizeof THEMES / sizeof *THEMES)
static uint32_t FG_RGB = 0xe6eaef, BG_RGB = 0x13171c, CUR_RGB = 0x3fd6f2, SEL_RGB = 0x2a5f7d;
static uint32_t PAL16[16];
static double opacity = 1.0;              /* below 1 the window is see-through (needs yadwde) */
static int blink = 1, blink_on = 1;
static double blink_t0;
static volatile sig_atomic_t reload_wanted;

static uint32_t palette[256];

/* ---------------------------------------------------------------- state */
static Display *dpy;
static int scr;
static Window win;
static Visual *visual;
static Colormap cmap;
static int depth, argb;
static Pixmap buf;
static GC wgc;
static XftDraw *xd;
static XftFont *font[4];          /* regular, bold, italic, bold italic */
static XftFont *fallback_fonts[32];
static int nfallback;
static FcPattern *font_pat[4];
static char font_name[128] = DEF_FONT;
static double font_size = 12;
static int cw, ch, ascent, winw, winh, focused = 1;
static XIM xim;
static XIC xic;
static Atom a_targets, a_utf8, a_text, a_clipboard, a_paste, a_delete, a_netname, a_pid;

static Grid G[2];
static int alt, cx, cy, wrapnext, top, bot, rows, cols;
static Cell tmpl;
static uint32_t last_char = ' ';
static struct { int x, y, wrapnext; Cell tmpl; int gl, cs[2], origin; } saved[2];
static int m_appcursor, m_appkeypad, m_autowrap = 1, m_insert, m_origin, m_cursor = 1, m_bpaste, m_mouse, m_sgrmouse, m_focus;
static int cursor_style;          /* 0 block, 1 underline, 2 bar */
static int gl, charset[2];
static char *tabs;

static SLine sb[SB_MAX];
static int sb_len, sb_head;       /* ring: sb_head is where the next line goes */
static long sb_total;             /* lines ever pushed, for selection positions */
static int scroll_off;            /* lines scrolled back */
static double view_px, sbar_t0 = -1e9, last_draw;
static int dirty = 1;

static int pty = -1;
static pid_t child;
static volatile sig_atomic_t child_gone;

static enum { S_GROUND, S_ESC, S_CSI, S_OSC, S_OSC_ESC, S_CHARSET, S_DCS, S_DCS_ESC, S_HASH } state;
static char csibuf[256], oscbuf[2048];
static int csilen, osclen, cs_target;
static uint32_t utf_cp;
static int utf_need;

/* selection, in absolute line numbers (sb_total + row) */
static int sel_on, sel_mode;      /* mode 0 chars, 1 words, 2 lines */
static long sel_a_line, sel_b_line;
static int sel_a_col, sel_b_col, selecting;
static char *sel_primary, *sel_clip;
static Time last_click_time;
static int click_count;

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

/* ---------------------------------------------------------------- settings (~/.config/yadw/terminal) */
static int cfg_cursor;                     /* 0 block, 1 underline, 2 bar */

static void apply_theme(const char *name) {
    const Theme *t = &THEMES[0];
    for (int i = 0; i < NTHEMES; i++)
        if (!strcasecmp(THEMES[i].name, name)) t = &THEMES[i];
    FG_RGB = t->fg;
    BG_RGB = t->bg;
    CUR_RGB = t->cur;
    SEL_RGB = t->sel;
    for (int i = 0; i < 16; i++) PAL16[i] = t->c[i];
}

/* reads the settings; returns 1 when the font changed */
static int load_config(void) {
    char path[512], line[256], theme[64] = "yadw", fname[128];
    double size = 12;
    snprintf(fname, sizeof fname, "%s", "Noto Sans Mono");
    snprintf(path, sizeof path, "%s/.config/yadw/terminal", getenv("HOME") ? getenv("HOME") : ".");
    FILE *f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *v = strchr(line, '=');
        if (!v || line[0] == '#') continue;
        *v++ = 0;
        if (!strcmp(line, "theme")) snprintf(theme, sizeof theme, "%s", v);
        else if (!strcmp(line, "font") && *v) snprintf(fname, sizeof fname, "%s", v);
        else if (!strcmp(line, "size")) size = atof(v);
        else if (!strcmp(line, "opacity")) opacity = atof(v) / (atof(v) > 1 ? 100.0 : 1.0);
        else if (!strcmp(line, "cursor")) cfg_cursor = !strcmp(v, "underline") ? 1 : !strcmp(v, "bar") ? 2 : 0;
        else if (!strcmp(line, "blink")) blink = atoi(v);
    }
    if (f) fclose(f);
    if (opacity < 0.5) opacity = 0.5;
    if (opacity > 1) opacity = 1;
    if (size < 6) size = 6;
    if (size > 40) size = 40;
    apply_theme(theme);
    int changed = strcmp(fname, font_name) || fabs(size - font_size) > 0.01;
    snprintf(font_name, sizeof font_name, "%s", fname);
    font_size = size;
    return changed;
}

/* ---------------------------------------------------------------- pty output */
static void tty_write(const char *s, size_t n) {
    while (n > 0 && pty >= 0) {
        ssize_t w = write(pty, s, n);
        if (w < 0) {
            if (errno == EAGAIN || errno == EINTR) {
                fd_set fds;
                FD_ZERO(&fds);
                FD_SET(pty, &fds);
                struct timeval tv = { 0, 100000 };
                select(pty + 1, NULL, &fds, NULL, &tv);
                continue;
            }
            return;
        }
        s += w;
        n -= w;
    }
}
static void tty_puts(const char *s) { tty_write(s, strlen(s)); }

/* ---------------------------------------------------------------- grid */
static Cell blank(void) {
    Cell c = { ' ', C_DEF, tmpl.bg, 0 };
    return c;
}

static void clear_cells(Cell *l, int from, int to) {
    Cell b = blank();
    for (int i = from; i < to; i++) l[i] = b;
}

static Grid *cur(void) { return &G[alt]; }

static void grid_alloc(Grid *g, int r, int c) {
    Cell **nl = calloc(r, sizeof *nl);
    Cell b = { ' ', C_DEF, C_DEF, 0 };
    for (int i = 0; i < r; i++) {
        nl[i] = malloc(c * sizeof(Cell));
        for (int j = 0; j < c; j++) nl[i][j] = b;
        if (g->line && i < g->rows) {
            int n = g->cols < c ? g->cols : c;
            memcpy(nl[i], g->line[i], n * sizeof(Cell));
            if (n < c) nl[i][n - 1].at &= ~AT_WRAP;
            if (c < g->cols && (nl[i][c - 1].at & AT_WIDE)) { nl[i][c - 1].ch = ' '; nl[i][c - 1].at &= ~AT_WIDE; }
        }
    }
    if (g->line) {
        for (int i = 0; i < g->rows; i++) free(g->line[i]);
        free(g->line);
    }
    g->line = nl;
    g->rows = r;
    g->cols = c;
}

static void sb_push(Cell *l, int n) {
    SLine *s = &sb[sb_head];
    free(s->c);
    s->c = malloc(n * sizeof(Cell));
    memcpy(s->c, l, n * sizeof(Cell));
    s->n = n;
    sb_head = (sb_head + 1) % SB_MAX;
    if (sb_len < SB_MAX) sb_len++;
    sb_total++;
    if (scroll_off > 0) {                      /* reading history: stay where you are */
        scroll_off++;
        if (scroll_off > sb_len) scroll_off = sb_len;
        view_px += ch;
    }
}

static SLine *sb_get(int i) {                  /* 0 = newest */
    if (i < 0 || i >= sb_len) return NULL;
    return &sb[(sb_head - 1 - i + SB_MAX) % SB_MAX];
}

static void scroll_up(int t, int b, int n, int keep) {
    Grid *g = cur();
    if (n > b - t + 1) n = b - t + 1;
    for (int k = 0; k < n; k++) {
        Cell *l = g->line[t];
        if (keep && !alt && t == 0) sb_push(l, g->cols);
        memmove(&g->line[t], &g->line[t + 1], (b - t) * sizeof(Cell *));
        g->line[b] = l;
        clear_cells(l, 0, g->cols);
    }
    dirty = 1;
}

static void scroll_down(int t, int b, int n) {
    Grid *g = cur();
    if (n > b - t + 1) n = b - t + 1;
    for (int k = 0; k < n; k++) {
        Cell *l = g->line[b];
        memmove(&g->line[t + 1], &g->line[t], (b - t) * sizeof(Cell *));
        g->line[t] = l;
        clear_cells(l, 0, g->cols);
    }
    dirty = 1;
}

static void newline(int cr) {
    if (cy == bot) scroll_up(top, bot, 1, 1);
    else if (cy < rows - 1) cy++;
    if (cr) cx = 0;
    wrapnext = 0;
}

static void reset_tabs(void) {
    free(tabs);
    tabs = calloc(cols + 1, 1);
    for (int i = 8; i < cols; i += 8) tabs[i] = 1;
}

static void clamp_cursor(void) {
    if (cx >= cols) cx = cols - 1;
    if (cy >= rows) cy = rows - 1;
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
}

static void term_resize(int c, int r) {
    if (c < 2) c = 2;
    if (r < 1) r = 1;
    if (c == cols && r == rows) return;
    if (!alt && G[0].line && cy >= r) {        /* shrinking: the top lines go into history */
        int shift = cy - r + 1;
        for (int i = 0; i < shift; i++) sb_push(G[0].line[i], G[0].cols);
        memmove(G[0].line, G[0].line + shift, (G[0].rows - shift) * sizeof(Cell *));
        Cell **tmp = G[0].line;
        int oldr = G[0].rows;
        for (int i = oldr - shift; i < oldr; i++) { tmp[i] = malloc(G[0].cols * sizeof(Cell)); clear_cells(tmp[i], 0, G[0].cols); }
        cy -= shift;
    }
    grid_alloc(&G[0], r, c);
    grid_alloc(&G[1], r, c);
    rows = r;
    cols = c;
    top = 0;
    bot = rows - 1;
    clamp_cursor();
    wrapnext = 0;
    reset_tabs();
    if (pty >= 0) {
        struct winsize ws = { (unsigned short)rows, (unsigned short)cols, (unsigned short)(cols * cw), (unsigned short)(rows * ch) };
        ioctl(pty, TIOCSWINSZ, &ws);
    }
    dirty = 1;
}

static void set_cell(int x, int y, uint32_t c, int wide) {
    Cell *l = cur()->line[y];
    if (l[x].at & AT_DUMMY && x > 0) { l[x - 1].ch = ' '; l[x - 1].at &= ~AT_WIDE; }
    if (l[x].at & AT_WIDE && x + 1 < cols) { l[x + 1].ch = ' '; l[x + 1].at &= ~AT_DUMMY; }
    l[x] = tmpl;
    l[x].ch = c;
    l[x].at &= ~(AT_WIDE | AT_DUMMY | AT_WRAP);
    if (wide && x + 1 < cols) {
        l[x].at |= AT_WIDE;
        if (l[x + 1].at & AT_WIDE && x + 2 < cols) { l[x + 2].ch = ' '; l[x + 2].at &= ~AT_DUMMY; }
        l[x + 1] = tmpl;
        l[x + 1].ch = 0;
        l[x + 1].at = (tmpl.at & ~(AT_WIDE | AT_WRAP)) | AT_DUMMY;
    }
}

static const uint16_t DEC_GFX[32] = {           /* ESC ( 0 line drawing, 0x5f..0x7e */
    0x00a0, 0x25c6, 0x2592, 0x2409, 0x240c, 0x240d, 0x240a, 0x00b0, 0x00b1, 0x2424, 0x240b, 0x2518, 0x2510,
    0x250c, 0x2514, 0x253c, 0x23ba, 0x23bb, 0x2500, 0x23bc, 0x23bd, 0x251c, 0x2524, 0x2534, 0x252c, 0x2502,
    0x2264, 0x2265, 0x03c0, 0x2260, 0x00a3, 0x00b7,
};

static void put(uint32_t c) {
    if (charset[gl] && c >= 0x5f && c <= 0x7e) c = DEC_GFX[c - 0x5f];
    int w = wcwidth((wchar_t)c);
    if (w == 0) return;                          /* combining marks: not drawn */
    if (w < 0) w = 1;
    if (wrapnext && m_autowrap) {
        cur()->line[cy][cols - 1].at |= AT_WRAP;
        newline(1);
    }
    if (w == 2 && cx == cols - 1) {
        if (!m_autowrap) return;
        clear_cells(cur()->line[cy], cx, cols);
        cur()->line[cy][cols - 1].at |= AT_WRAP;
        newline(1);
    }
    if (m_insert && cx + w < cols) {
        Cell *l = cur()->line[cy];
        memmove(&l[cx + w], &l[cx], (cols - cx - w) * sizeof(Cell));
    }
    set_cell(cx, cy, c, w == 2);
    last_char = c;
    cx += w;
    if (cx >= cols) {
        cx = cols - 1;
        wrapnext = m_autowrap;
    }
    dirty = 1;
}

/* ---------------------------------------------------------------- escape sequences */
static void save_cursor(void) {
    saved[alt].x = cx; saved[alt].y = cy; saved[alt].wrapnext = wrapnext; saved[alt].tmpl = tmpl;
    saved[alt].gl = gl; saved[alt].cs[0] = charset[0]; saved[alt].cs[1] = charset[1]; saved[alt].origin = m_origin;
}

static void restore_cursor(void) {
    cx = saved[alt].x; cy = saved[alt].y; wrapnext = saved[alt].wrapnext; tmpl = saved[alt].tmpl;
    gl = saved[alt].gl; charset[0] = saved[alt].cs[0]; charset[1] = saved[alt].cs[1]; m_origin = saved[alt].origin;
    if (!tmpl.fg) tmpl.fg = C_DEF;
    if (!tmpl.bg) tmpl.bg = C_DEF;
    clamp_cursor();
}

static void set_alt(int on, int save, int clear) {
    if (on == alt) return;
    if (on && save) save_cursor();
    alt = on;
    if (on && clear)
        for (int i = 0; i < rows; i++) clear_cells(G[1].line[i], 0, cols);
    if (!on && save) restore_cursor();
    top = 0;
    bot = rows - 1;
    scroll_off = 0;
    view_px = 0;
    sel_on = 0;
    dirty = 1;
}

static void reset_term(void) {
    tmpl = (Cell){ ' ', C_DEF, C_DEF, 0 };
    set_alt(0, 0, 0);
    for (int i = 0; i < rows; i++) clear_cells(G[0].line[i], 0, cols);
    cx = cy = wrapnext = 0;
    top = 0;
    bot = rows - 1;
    m_appcursor = m_appkeypad = m_insert = m_origin = m_bpaste = m_mouse = m_sgrmouse = m_focus = 0;
    m_autowrap = m_cursor = 1;
    cursor_style = cfg_cursor;
    gl = charset[0] = charset[1] = 0;
    reset_tabs();
    dirty = 1;
}

static void erase_display(int mode) {
    Grid *g = cur();
    if (mode == 0) {
        clear_cells(g->line[cy], cx, cols);
        for (int i = cy + 1; i < rows; i++) clear_cells(g->line[i], 0, cols);
    } else if (mode == 1) {
        for (int i = 0; i < cy; i++) clear_cells(g->line[i], 0, cols);
        clear_cells(g->line[cy], 0, cx + 1 < cols ? cx + 1 : cols);
    } else {
        for (int i = 0; i < rows; i++) clear_cells(g->line[i], 0, cols);
        if (mode == 3) {
            for (int i = 0; i < SB_MAX; i++) { free(sb[i].c); sb[i].c = NULL; sb[i].n = 0; }
            sb_len = sb_head = 0;
            scroll_off = 0;
            view_px = 0;
        }
    }
    dirty = 1;
}

static void sgr(int *p, char *sub, int n) {
    if (n == 0) { tmpl.at = 0; tmpl.fg = tmpl.bg = C_DEF; return; }
    for (int i = 0; i < n; i++) {
        int v = p[i];
        if (v == 38 || v == 48 || v == 58) {
            uint32_t col = 0;
            int ok = 0, j = i + 1;
            if (j < n && p[j] == 5 && j + 1 < n) { col = C_PAL | (p[j + 1] & 255); ok = 1; i = j + 1; }
            else if (j < n && p[j] == 2) {
                int k = j + 1;
                if (sub[j + 1] && j + 4 < n && sub[j + 4]) k = j + 2;     /* 38:2:colorspace:r:g:b */
                if (k + 2 < n) {
                    col = C_RGB | ((p[k] & 255) << 16) | ((p[k + 1] & 255) << 8) | (p[k + 2] & 255);
                    ok = 1;
                    i = k + 2;
                } else i = n;
            } else i = n;
            if (ok && v == 38) tmpl.fg = col;
            if (ok && v == 48) tmpl.bg = col;
            continue;
        }
        switch (v) {
        case 0: tmpl.at = 0; tmpl.fg = tmpl.bg = C_DEF; break;
        case 1: tmpl.at |= AT_BOLD; break;
        case 2: tmpl.at |= AT_DIM; break;
        case 3: tmpl.at |= AT_ITALIC; break;
        case 4: tmpl.at |= AT_UNDER; break;
        case 7: tmpl.at |= AT_REV; break;
        case 8: tmpl.at |= AT_HIDE; break;
        case 9: tmpl.at |= AT_STRIKE; break;
        case 21: tmpl.at |= AT_UNDER; break;
        case 22: tmpl.at &= ~(AT_BOLD | AT_DIM); break;
        case 23: tmpl.at &= ~AT_ITALIC; break;
        case 24: tmpl.at &= ~AT_UNDER; break;
        case 27: tmpl.at &= ~AT_REV; break;
        case 28: tmpl.at &= ~AT_HIDE; break;
        case 29: tmpl.at &= ~AT_STRIKE; break;
        case 39: tmpl.fg = C_DEF; break;
        case 49: tmpl.bg = C_DEF; break;
        default:
            if (v >= 30 && v <= 37) tmpl.fg = C_PAL | (v - 30);
            else if (v >= 40 && v <= 47) tmpl.bg = C_PAL | (v - 40);
            else if (v >= 90 && v <= 97) tmpl.fg = C_PAL | (v - 90 + 8);
            else if (v >= 100 && v <= 107) tmpl.bg = C_PAL | (v - 100 + 8);
        }
    }
}

static void set_title(const char *t) {
    XStoreName(dpy, win, t);
    XChangeProperty(dpy, win, a_netname, a_utf8, 8, PropModeReplace, (const unsigned char *)t, strlen(t));
}

static void handle_osc(void) {
    oscbuf[osclen] = 0;
    char *semi = strchr(oscbuf, ';');
    if (!semi) return;
    int code = atoi(oscbuf);
    if (code == 0 || code == 2) set_title(semi + 1);
}

static void modes(int *p, int n, char priv, int on) {
    for (int i = 0; i < n; i++) {
        int v = p[i];
        if (priv == '?') {
            switch (v) {
            case 1: m_appcursor = on; break;
            case 6: m_origin = on; cx = 0; cy = on ? top : 0; break;
            case 7: m_autowrap = on; break;
            case 25: m_cursor = on; break;
            case 47: case 1047: set_alt(on, 0, on); break;
            case 1048: if (on) save_cursor(); else restore_cursor(); break;
            case 1049: set_alt(on, 1, 1); break;
            case 1000: case 1002: case 1003: m_mouse = on ? v : 0; break;
            case 1006: m_sgrmouse = on; break;
            case 1004: m_focus = on; break;
            case 2004: m_bpaste = on; break;
            }
        } else if (!priv && v == 4) {
            m_insert = on;
        }
    }
    dirty = 1;
}

static void handle_csi(int final) {
    char priv = 0, inter = 0;
    const char *s = csibuf;
    if (*s == '?' || *s == '>' || *s == '=' || *s == '<') priv = *s++;
    int p[32] = { 0 };
    char sub[33] = { 0 };
    int n = 0, have = 0;
    for (; *s; s++) {
        if (*s >= '0' && *s <= '9') {
            if (n < 32) p[n] = p[n] * 10 + (*s - '0');
            have = 1;
        } else if (*s == ';' || *s == ':') {
            if (n < 31) { n++; sub[n] = *s == ':'; }
            have = 1;
        } else {
            inter = *s;
        }
    }
    if (have) n++;
    if (n > 32) n = 32;
#define P(i, d) ((i) < n && p[i] ? p[i] : (d))
    if (inter == ' ' && final == 'q') {
        int v = P(0, 1);
        cursor_style = v <= 2 ? 0 : v <= 4 ? 1 : 2;
        dirty = 1;
        return;
    }
    if (inter == '!' && final == 'p') { m_insert = m_origin = 0; m_autowrap = m_cursor = 1; top = 0; bot = rows - 1; return; }
    if (inter) return;
    Grid *g = cur();
    Cell *l = g->line[cy];
    int k;
    switch (final) {
    case '@':
        k = P(0, 1);
        if (k > cols - cx) k = cols - cx;
        memmove(&l[cx + k], &l[cx], (cols - cx - k) * sizeof(Cell));
        clear_cells(l, cx, cx + k);
        break;
    case 'A': cy -= P(0, 1); if (cy < (cy + P(0, 1) >= top ? top : 0)) cy = (cy + P(0, 1) >= top ? top : 0); break;
    case 'B': case 'e': { int lim = cy <= bot ? bot : rows - 1; cy += P(0, 1); if (cy > lim) cy = lim; break; }
    case 'C': case 'a': cx += P(0, 1); break;
    case 'D': cx -= P(0, 1); break;
    case 'E': { int lim = cy <= bot ? bot : rows - 1; cy += P(0, 1); if (cy > lim) cy = lim; cx = 0; break; }
    case 'F': { int lim = cy >= top ? top : 0; cy -= P(0, 1); if (cy < lim) cy = lim; cx = 0; break; }
    case 'G': case '`': cx = P(0, 1) - 1; break;
    case 'H': case 'f':
        cy = P(0, 1) - 1 + (m_origin ? top : 0);
        cx = P(1, 1) - 1;
        if (m_origin && cy > bot) cy = bot;
        break;
    case 'I': for (k = P(0, 1); k > 0; k--) { do cx++; while (cx < cols - 1 && !tabs[cx]); } break;
    case 'Z': for (k = P(0, 1); k > 0; k--) { do cx--; while (cx > 0 && !tabs[cx]); } break;
    case 'J': erase_display(n ? p[0] : 0); break;
    case 'K': {
        int m = n ? p[0] : 0;
        if (m == 0) clear_cells(l, cx, cols);
        else if (m == 1) clear_cells(l, 0, cx + 1 < cols ? cx + 1 : cols);
        else clear_cells(l, 0, cols);
        break;
    }
    case 'L': if (cy >= top && cy <= bot) scroll_down(cy, bot, P(0, 1)); cx = 0; break;
    case 'M': if (cy >= top && cy <= bot) scroll_up(cy, bot, P(0, 1), 0); cx = 0; break;
    case 'P':
        k = P(0, 1);
        if (k > cols - cx) k = cols - cx;
        memmove(&l[cx], &l[cx + k], (cols - cx - k) * sizeof(Cell));
        clear_cells(l, cols - k, cols);
        break;
    case 'S': if (!priv) scroll_up(top, bot, P(0, 1), 1); break;
    case 'T': if (!priv && n <= 1) scroll_down(top, bot, P(0, 1)); break;
    case 'X': k = P(0, 1); clear_cells(l, cx, cx + k < cols ? cx + k : cols); break;
    case 'b': for (k = P(0, 1); k > 0 && k < 65536; k--) put(last_char); break;
    case 'c':
        if (priv == '>') tty_puts("\033[>1;10;0c");
        else if (!priv) tty_puts("\033[?62;22c");
        break;
    case 'd': cy = P(0, 1) - 1 + (m_origin ? top : 0); break;
    case 'g': if (P(0, 0) == 0) tabs[cx] = 0; else if (p[0] == 3) memset(tabs, 0, cols); break;
    case 'h': modes(p, n, priv, 1); break;
    case 'l': modes(p, n, priv, 0); break;
    case 'm': if (!priv) sgr(p, sub, n); break;
    case 'n':
        if (P(0, 0) == 5) tty_puts("\033[0n");
        else if (P(0, 0) == 6) {
            char r[32];
            snprintf(r, sizeof r, "\033[%d;%dR", cy + 1 - (m_origin ? top : 0), cx + 1);
            tty_puts(r);
        }
        break;
    case 'r':
        if (!priv) {
            int t = P(0, 1) - 1, b = P(1, rows) - 1;
            if (b >= rows) b = rows - 1;
            if (t < b) { top = t; bot = b; }
            cx = 0;
            cy = m_origin ? top : 0;
        }
        break;
    case 's': if (!priv) save_cursor(); break;
    case 'u': if (!priv) restore_cursor(); break;
    case 't': {
        char r[48];
        if (P(0, 0) == 18) { snprintf(r, sizeof r, "\033[8;%d;%dt", rows, cols); tty_puts(r); }
        else if (P(0, 0) == 14) { snprintf(r, sizeof r, "\033[4;%d;%dt", rows * ch, cols * cw); tty_puts(r); }
        break;
    }
    }
#undef P
    if (final != 'm' && final != 'n' && final != 'c' && final != 't') wrapnext = 0;
    clamp_cursor();
    dirty = 1;
}

static void esc_dispatch(uint32_t c) {
    switch (c) {
    case '7': save_cursor(); break;
    case '8': restore_cursor(); break;
    case 'D': newline(0); break;
    case 'E': newline(1); break;
    case 'M':
        if (cy == top) scroll_down(top, bot, 1);
        else if (cy > 0) cy--;
        wrapnext = 0;
        break;
    case 'H': tabs[cx] = 1; break;
    case 'c': reset_term(); break;
    case '=': m_appkeypad = 1; break;
    case '>': m_appkeypad = 0; break;
    }
    dirty = 1;
}

static void control(uint32_t c) {
    switch (c) {
    case 8: if (cx > 0) cx--; wrapnext = 0; break;
    case 9: do cx++; while (cx < cols - 1 && !tabs[cx]); if (cx >= cols) cx = cols - 1; break;
    case 10: case 11: case 12: newline(0); break;
    case 13: cx = 0; wrapnext = 0; break;
    case 14: gl = 1; break;
    case 15: gl = 0; break;
    case 0x18: case 0x1a: state = S_GROUND; break;
    case 0x1b: state = S_ESC; break;
    }
    dirty = 1;
}

static void feed(uint32_t c) {
    switch (state) {
    case S_GROUND:
        if (c < 0x20 || c == 0x7f) { if (c != 0x7f) control(c); }
        else put(c);
        break;
    case S_ESC:
        if (c == '[') { state = S_CSI; csilen = 0; }
        else if (c == ']') { state = S_OSC; osclen = 0; }
        else if (c == '(' || c == ')') { cs_target = c == ')'; state = S_CHARSET; }
        else if (c == '*' || c == '+' || c == '-' || c == '.' || c == '/') { cs_target = 2; state = S_CHARSET; }
        else if (c == 'P' || c == '_' || c == '^' || c == 'X') state = S_DCS;
        else if (c == '#') state = S_HASH;
        else if (c == 0x1b) state = S_ESC;
        else if (c < 0x20) control(c);
        else { state = S_GROUND; esc_dispatch(c); }
        break;
    case S_CSI:
        if (c >= 0x40 && c <= 0x7e) { csibuf[csilen] = 0; state = S_GROUND; handle_csi((int)c); }
        else if (c < 0x20) control(c);
        else if (csilen < (int)sizeof csibuf - 1) csibuf[csilen++] = (char)c;
        break;
    case S_OSC:
        if (c == 7) { handle_osc(); state = S_GROUND; }
        else if (c == 0x1b) state = S_OSC_ESC;
        else if (osclen < (int)sizeof oscbuf - 5) {
            if (c < 0x80) oscbuf[osclen++] = (char)c;
            else if (c < 0x800) { oscbuf[osclen++] = 0xc0 | (c >> 6); oscbuf[osclen++] = 0x80 | (c & 63); }
            else if (c < 0x10000) { oscbuf[osclen++] = 0xe0 | (c >> 12); oscbuf[osclen++] = 0x80 | ((c >> 6) & 63); oscbuf[osclen++] = 0x80 | (c & 63); }
        }
        break;
    case S_OSC_ESC:
        handle_osc();
        state = S_GROUND;
        if (c != '\\') { state = S_ESC; feed(c); }
        break;
    case S_CHARSET:
        if (cs_target < 2) charset[cs_target] = c == '0';
        state = S_GROUND;
        break;
    case S_DCS:
        if (c == 0x1b) state = S_DCS_ESC;
        else if (c == 7) state = S_GROUND;
        break;
    case S_DCS_ESC:
        state = c == '\\' ? S_GROUND : S_DCS;
        break;
    case S_HASH:
        if (c == '8')
            for (int y = 0; y < rows; y++)
                for (int x = 0; x < cols; x++) { cur()->line[y][x] = blank(); cur()->line[y][x].ch = 'E'; }
        state = S_GROUND;
        break;
    }
}

static void process(const unsigned char *s, ssize_t n) {
    for (ssize_t i = 0; i < n; i++) {
        unsigned char b = s[i];
        if (utf_need) {
            if ((b & 0xc0) == 0x80) {
                utf_cp = (utf_cp << 6) | (b & 0x3f);
                if (--utf_need == 0) feed(utf_cp);
                continue;
            }
            utf_need = 0;
            feed(0xfffd);
        }
        if (b < 0x80) feed(b);
        else if ((b & 0xe0) == 0xc0) { utf_cp = b & 0x1f; utf_need = 1; }
        else if ((b & 0xf0) == 0xe0) { utf_cp = b & 0x0f; utf_need = 2; }
        else if ((b & 0xf8) == 0xf0) { utf_cp = b & 0x07; utf_need = 3; }
        else feed(0xfffd);
    }
}

/* ---------------------------------------------------------------- fonts and colors */
static void open_fonts(void) {
    static const char *styles[4] = { "", ":weight=bold", ":slant=italic", ":weight=bold:slant=italic" };
    for (int i = 0; i < 4; i++) {
        if (font[i]) XftFontClose(dpy, font[i]);
        if (font_pat[i]) FcPatternDestroy(font_pat[i]);
        char name[256];
        snprintf(name, sizeof name, "%s:size=%.1f%s", font_name, font_size, styles[i]);
        font[i] = XftFontOpenName(dpy, scr, name);
        if (!font[i]) font[i] = XftFontOpenName(dpy, scr, "monospace:size=12");
        font_pat[i] = FcNameParse((const FcChar8 *)name);
    }
    for (int i = 0; i < nfallback; i++) XftFontClose(dpy, fallback_fonts[i]);
    nfallback = 0;
    XGlyphInfo gi;
    XftTextExtentsUtf8(dpy, font[0], (const FcChar8 *)"0", 1, &gi);
    cw = gi.xOff > 0 ? gi.xOff : font[0]->max_advance_width;
    ascent = font[0]->ascent;
    ch = font[0]->ascent + font[0]->descent + 2;
}

static XftFont *font_for(uint32_t c, int variant) {
    if (XftCharExists(dpy, font[variant], c)) return font[variant];
    for (int i = 0; i < nfallback; i++)
        if (XftCharExists(dpy, fallback_fonts[i], c)) return fallback_fonts[i];
    if (nfallback == 32) return font[variant];
    static uint32_t missing[64];
    static int nmissing;
    for (int i = 0; i < nmissing; i++) if (missing[i] == c) return font[variant];
    FcPattern *pat = FcPatternDuplicate(font_pat[variant]);
    FcConfigSubstitute(NULL, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);
    FcResult r;
    FcFontSet *set = FcFontSort(NULL, pat, FcFalse, NULL, &r);
    XftFont *f = NULL;
    for (int i = 0; set && i < set->nfont && !f; i++) {
        FcCharSet *cs = NULL;
        if (FcPatternGetCharSet(set->fonts[i], FC_CHARSET, 0, &cs) != FcResultMatch || !FcCharSetHasChar(cs, c)) continue;
        FcPattern *m = FcFontRenderPrepare(NULL, pat, set->fonts[i]);
        if (m && !(f = XftFontOpenPattern(dpy, m))) FcPatternDestroy(m);
    }
    if (set) FcFontSetDestroy(set);
    FcPatternDestroy(pat);
    if (!f) { if (nmissing < 64) missing[nmissing++] = c; return font[variant]; }
    fallback_fonts[nfallback++] = f;
    return f;
}

typedef struct { uint32_t key; int used; XftColor c; } ColEntry;
static ColEntry colcache[2048];

static XftColor *xcol(uint32_t rgb, int alpha) {
    uint32_t key = (rgb & 0xffffff) | ((uint32_t)(alpha & 255) << 24);
    unsigned h = (key * 2654435761u) >> 21;
    for (int i = 0; i < 2048; i++) {
        ColEntry *e = &colcache[(h + i) & 2047];
        if (e->used && e->key == key) return &e->c;
        if (!e->used) {
            unsigned r = (rgb >> 16) & 255, g = (rgb >> 8) & 255, b = rgb & 255;
            XRenderColor rc = { (unsigned short)(r * 257 * alpha / 255), (unsigned short)(g * 257 * alpha / 255),
                                (unsigned short)(b * 257 * alpha / 255), (unsigned short)(alpha * 257) };
            XftColorAllocValue(dpy, visual, cmap, &rc, &e->c);
            e->key = key;
            e->used = 1;
            return &e->c;
        }
    }
    memset(colcache, 0, sizeof colcache);          /* full: start over */
    return xcol(rgb, alpha);
}

static uint32_t resolve(uint32_t c, int fg) {
    if (c == C_DEF) return fg ? FG_RGB : BG_RGB;
    if (c & C_RGB) return c & 0xffffff;
    return palette[c & 255];
}

static uint32_t blend(uint32_t a, uint32_t b, double t) {
    int r = (int)(((a >> 16) & 255) * (1 - t) + ((b >> 16) & 255) * t);
    int g = (int)(((a >> 8) & 255) * (1 - t) + ((b >> 8) & 255) * t);
    int bl = (int)((a & 255) * (1 - t) + (b & 255) * t);
    return (uint32_t)((r << 16) | (g << 8) | bl);
}

static void fill(uint32_t rgb, int alpha, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    XftColor *c = xcol(rgb, alpha);
    XRenderFillRectangle(dpy, PictOpSrc, XftDrawPicture(xd), &c->color, x, y, w, h);
}

static void fill_over(uint32_t rgb, int alpha, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    XftColor *c = xcol(rgb, alpha);
    XRenderFillRectangle(dpy, PictOpOver, XftDrawPicture(xd), &c->color, x, y, w, h);
}

/* ---------------------------------------------------------------- selection */
static void sel_norm(long *al, int *ac, long *bl, int *bc) {
    *al = sel_a_line; *ac = sel_a_col; *bl = sel_b_line; *bc = sel_b_col;
    if (*al > *bl || (*al == *bl && *ac > *bc)) {
        long tl = *al; *al = *bl; *bl = tl;
        int tc = *ac; *ac = *bc; *bc = tc;
    }
}

static int line_by_abs(long a, Cell **l, int *n) {
    long r = a - sb_total;
    if (r >= 0 && r < rows) { *l = cur()->line[r]; *n = cols; return 1; }
    if (r < 0 && !alt) {
        SLine *s = sb_get((int)(-r - 1));
        if (s && s->c) { *l = s->c; *n = s->n; return 1; }
    }
    return 0;
}

static int is_selected(long a, int x) {
    if (!sel_on) return 0;
    long al, bl;
    int ac, bc;
    sel_norm(&al, &ac, &bl, &bc);
    if (a < al || a > bl) return 0;
    if (a == al && x < ac) return 0;
    if (a == bl && x > bc) return 0;
    return 1;
}

static int word_char(uint32_t c) {
    return c > 127 || isalnum((int)c) || (c && strchr("-_./~:@%+#?=&", (int)c));
}

static void sel_extend_words(void) {
    long al, bl;
    int ac, bc;
    sel_norm(&al, &ac, &bl, &bc);
    Cell *l;
    int n;
    if (sel_mode == 2) { ac = 0; bc = 1 << 20; }
    else if (sel_mode == 1) {
        if (line_by_abs(al, &l, &n) && ac < n && word_char(l[ac].ch)) while (ac > 0 && word_char(l[ac - 1].ch)) ac--;
        if (line_by_abs(bl, &l, &n) && bc < n && word_char(l[bc].ch)) while (bc + 1 < n && word_char(l[bc + 1].ch)) bc++;
    }
    sel_a_line = al; sel_a_col = ac; sel_b_line = bl; sel_b_col = bc;
}

static char *sel_text(void) {
    if (!sel_on) return NULL;
    long al, bl;
    int ac, bc;
    sel_norm(&al, &ac, &bl, &bc);
    size_t cap = 4096, len = 0;
    char *out = malloc(cap);
    for (long a = al; a <= bl; a++) {
        Cell *l;
        int n;
        if (!line_by_abs(a, &l, &n)) continue;
        int from = a == al ? ac : 0, to = a == bl ? bc : n - 1;
        if (to >= n) to = n - 1;
        int last = to;
        while (last >= from && (l[last].ch == ' ' || l[last].ch == 0) && !(l[last].at & AT_DUMMY)) last--;
        for (int x = from; x <= last; x++) {
            if (l[x].at & AT_DUMMY) continue;
            uint32_t c = l[x].ch ? l[x].ch : ' ';
            if (len + 8 > cap) { cap *= 2; out = realloc(out, cap); }
            if (c < 0x80) out[len++] = (char)c;
            else if (c < 0x800) { out[len++] = 0xc0 | (c >> 6); out[len++] = 0x80 | (c & 63); }
            else if (c < 0x10000) { out[len++] = 0xe0 | (c >> 12); out[len++] = 0x80 | ((c >> 6) & 63); out[len++] = 0x80 | (c & 63); }
            else { out[len++] = 0xf0 | (c >> 18); out[len++] = 0x80 | ((c >> 12) & 63); out[len++] = 0x80 | ((c >> 6) & 63); out[len++] = 0x80 | (c & 63); }
        }
        int wrapped = n > 0 && (l[n - 1].at & AT_WRAP) && to == n - 1;
        if (a < bl && !wrapped) {
            if (len + 2 > cap) { cap *= 2; out = realloc(out, cap); }
            out[len++] = '\n';
        }
    }
    out[len] = 0;
    return out;
}

static void own(Atom selection, char *text) {
    if (!text) return;
    if (selection == XA_PRIMARY) { free(sel_primary); sel_primary = text; }
    else { free(sel_clip); sel_clip = text; }
    XSetSelectionOwner(dpy, selection, win, CurrentTime);
}

static void request_paste(Atom selection) {
    XConvertSelection(dpy, selection, a_utf8, a_paste, win, CurrentTime);
}

static void paste(const char *s, size_t n) {
    if (m_bpaste) tty_puts("\033[200~");
    char *t = malloc(n + 1);
    for (size_t i = 0; i < n; i++) t[i] = s[i] == '\n' ? '\r' : s[i];
    tty_write(t, n);
    free(t);
    if (m_bpaste) tty_puts("\033[201~");
    scroll_off = 0;
    dirty = 1;
}

/* ---------------------------------------------------------------- drawing */
static void draw_line(Cell *l, int n, int y, long absl, int is_cursor_line) {
    XftCharFontSpec specs[1024];
    int ns = 0;
    int x0 = PAD;
    for (int x = 0; x < n && x < cols && x < 1024; x++) {
        Cell c = l[x];
        if (c.at & AT_DUMMY) continue;
        uint32_t fg = resolve(c.fg, 1), bg = resolve(c.bg, 0);
        int bgdef = c.bg == C_DEF;
        if (c.at & AT_REV) { uint32_t t = fg; fg = bg; bg = t; bgdef = 0; }
        if (c.at & AT_DIM) fg = blend(fg, bg, 0.45);
        if (c.at & AT_HIDE) fg = bg;
        int wcell = (c.at & AT_WIDE) ? 2 : 1;
        if (is_selected(absl, x)) { bg = SEL_RGB; bgdef = 0; }
        int cursor_here = is_cursor_line && x == cx && m_cursor && scroll_off == 0 && fabs(view_px) < 0.5;
        if (cursor_here && blink && focused && !blink_on) cursor_here = 0;
        if (cursor_here && focused && cursor_style == 0) { uint32_t t = fg; fg = bg == SEL_RGB ? BG_RGB : BG_RGB; bg = CUR_RGB; bgdef = 0; (void)t; }
        if (!bgdef) fill(bg, 255, x0 + x * cw, y, wcell * cw, ch);
        if (cursor_here && !(focused && cursor_style == 0)) {
            if (cursor_style == 1) fill_over(CUR_RGB, 255, x0 + x * cw, y + ch - 2, wcell * cw, 2);
            else if (cursor_style == 2) fill_over(CUR_RGB, 255, x0 + x * cw, y, 2, ch);
            else {
                fill_over(CUR_RGB, 255, x0 + x * cw, y, wcell * cw, 1);
                fill_over(CUR_RGB, 255, x0 + x * cw, y + ch - 1, wcell * cw, 1);
                fill_over(CUR_RGB, 255, x0 + x * cw, y, 1, ch);
                fill_over(CUR_RGB, 255, x0 + (x + wcell) * cw - 1, y, 1, ch);
            }
        }
        if (c.ch && c.ch != ' ' && !(c.at & AT_HIDE)) {
            int variant = ((c.at & AT_BOLD) ? 1 : 0) | ((c.at & AT_ITALIC) ? 2 : 0);
            XftFont *f = font_for(c.ch, variant);
            specs[ns].font = f;
            specs[ns].ucs4 = c.ch;
            specs[ns].x = (short)(x0 + x * cw);
            specs[ns].y = (short)(y + 1 + ascent);
            ns++;
            XftDrawCharFontSpec(xd, xcol(fg, 255), specs + ns - 1, 1);
            ns = 0;
        }
        if (c.at & AT_UNDER) fill_over(fg, 255, x0 + x * cw, y + 1 + ascent + 2, wcell * cw, 1);
        if (c.at & AT_STRIKE) fill_over(fg, 255, x0 + x * cw, y + 1 + ascent * 2 / 3, wcell * cw, 1);
    }
}

static void draw(void) {
    int bga = argb ? (int)(opacity * 255) : 255;
    fill(BG_RGB, bga, 0, 0, winw, winh);
    double topv = -view_px / ch;
    int first = (int)floor(topv);
    int yoff = (int)lround((first - topv) * ch);
    for (int i = 0; i <= rows + 1; i++) {
        int v = first + i;
        int y = PAD + yoff + i * ch;
        if (y >= winh || y + ch <= 0) continue;
        if (v >= 0 && v < rows) draw_line(cur()->line[v], cols, y, sb_total + v, v == cy);
        else if (v < 0 && !alt) {
            SLine *s = sb_get(-v - 1);
            if (s && s->c) draw_line(s->c, s->n, y, sb_total + v, 0);
        }
    }
    /* clear the padding the lines may have scrolled into */
    fill(BG_RGB, bga, 0, 0, winw, PAD > 0 && view_px > 0.5 ? PAD : 0);
    double since = now_ms() - sbar_t0;
    double a = scroll_off > 0 ? 1 : since < 600 ? 1 : since < 1000 ? 1 - (since - 600) / 400 : 0;
    if (a > 0 && sb_len > 0 && !alt) {
        int track = winh - 2 * PAD;
        int total = sb_len + rows;
        int th = track * rows / total;
        if (th < 24) th = 24;
        double pos = 1 - (view_px / ch) / sb_len;
        if (pos < 0) pos = 0;
        if (pos > 1) pos = 1;
        int ty = PAD + (int)((track - th) * pos);
        fill_over(0xffffff, (int)(90 * a), winw - 7, ty, 4, th);
    }
    XCopyArea(dpy, buf, win, wgc, 0, 0, winw, winh, 0, 0);
    XFlush(dpy);
    last_draw = now_ms();
}

static int animating(void) {
    double target = scroll_off * (double)ch;
    if (fabs(view_px - target) > 0.5) return 1;
    double since = now_ms() - sbar_t0;
    return since < 1000 || scroll_off > 0 ? (since < 1000) : 0;
}

static void step_animation(double dt) {
    double target = scroll_off * (double)ch;
    view_px += (target - view_px) * (1 - exp(-dt / 55.0));
    if (fabs(view_px - target) < 0.5) view_px = target;
}

static void scroll_view(int lines) {
    if (alt) return;
    scroll_off += lines;
    if (scroll_off < 0) scroll_off = 0;
    if (scroll_off > sb_len) scroll_off = sb_len;
    sbar_t0 = now_ms();
    dirty = 1;
}

static void resize_window(int w, int h) {
    if (w == winw && h == winh && buf) return;
    winw = w;
    winh = h;
    if (xd) XftDrawDestroy(xd);
    if (buf) XFreePixmap(dpy, buf);
    buf = XCreatePixmap(dpy, win, winw, winh, depth);
    xd = XftDrawCreate(dpy, buf, visual, cmap);
    term_resize((winw - 2 * PAD) / cw, (winh - 2 * PAD) / ch);
    dirty = 1;
}

/* ---------------------------------------------------------------- input */
static void mouse_report(int button, int x, int y, int release, unsigned int state_) {
    int col = (x - PAD) / cw + 1, row = (y - PAD) / ch + 1;
    if (col < 1) col = 1;
    if (row < 1) row = 1;
    if (col > cols) col = cols;
    if (row > rows) row = rows;
    int b = button;
    if (state_ & ShiftMask) b |= 4;
    if (state_ & Mod1Mask) b |= 8;
    if (state_ & ControlMask) b |= 16;
    char s[64];
    if (m_sgrmouse) snprintf(s, sizeof s, "\033[<%d;%d;%d%c", b, col, row, release ? 'm' : 'M');
    else {
        if (release) b = 3 | (b & ~3);
        if (col > 222 || row > 222) return;
        snprintf(s, sizeof s, "\033[M%c%c%c", 32 + b, 32 + col, 32 + row);
    }
    tty_puts(s);
}

static void cell_at(int x, int y, long *absl, int *col) {
    double v = (y - PAD + view_px) / ch - view_px / ch * 0;   /* rows from the top of the view */
    double topv = -view_px / ch;
    int r = (int)floor(topv + (y - PAD) / (double)ch);
    (void)v;
    int c = (x - PAD) / cw;
    if (c < 0) c = 0;
    if (c >= cols) c = cols - 1;
    *absl = sb_total + r;
    *col = c;
}

static void spawn_detached(char *const argv[]) {
    pid_t p = fork();
    if (p == 0) {
        setsid();
        if (fork() == 0) {
            int nul = open("/dev/null", O_RDWR);
            if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
            execvp(argv[0], argv);
            _exit(127);
        }
        _exit(0);
    }
    if (p > 0) waitpid(p, NULL, 0);
}

static void new_window(void) {
    char *argv[] = { (char *)"yadw-term", NULL };
    spawn_detached(argv);
}

/* Ctrl+click on a link opens it in the web browser */
static int open_url_at(int px, int py) {
    long absl;
    int col;
    cell_at(px, py, &absl, &col);
    Cell *l;
    int n;
    if (!line_by_abs(absl, &l, &n)) return 0;
    char text[1024];
    int map[1024], len = 0;
    for (int x = 0; x < n && len < 1000; x++) {
        if (l[x].at & AT_DUMMY) continue;
        uint32_t c = l[x].ch;
        text[len] = c > 32 && c < 127 ? (char)c : ' ';
        map[len++] = x;
    }
    text[len] = 0;
    int at = 0;
    while (at < len && map[at] < col) at++;
    for (char *p = text; (p = strstr(p, "http")); p++) {
        if (strncmp(p, "http://", 7) && strncmp(p, "https://", 8)) continue;
        int st = (int)(p - text), en = st;
        while (en < len && text[en] != ' ' && !strchr("\"'<>()[]{}", text[en])) en++;
        while (en > st && strchr(".,;:!?", text[en - 1])) en--;
        if (at >= st && at < en) {
            char url[1024];
            snprintf(url, sizeof url, "%.*s", en - st, p);
            char *ff[] = { (char *)"firefox", url, NULL }, *xo[] = { (char *)"xdg-open", url, NULL };
            if (!system("command -v firefox >/dev/null 2>&1")) spawn_detached(ff);
            else spawn_detached(xo);
            return 1;
        }
    }
    return 0;
}

static void on_usr1(int sig) { (void)sig; reload_wanted = 1; }

static void key_press(XKeyEvent *e) {
    char text[64];
    KeySym sym = NoSymbol;
    Status st = 0;
    int n;
    if (xic) n = Xutf8LookupString(xic, e, text, sizeof text - 1, &sym, &st);
    else n = XLookupString(e, text, sizeof text - 1, &sym, NULL);
    if (n < 0) n = 0;
    text[n] = 0;
    unsigned int mods = e->state;
    int shift = mods & ShiftMask, ctrl = mods & ControlMask, altk = mods & Mod1Mask;

    blink_on = 1;
    blink_t0 = now_ms();
    if (ctrl && shift && (sym == XK_N || sym == XK_n)) { new_window(); return; }
    if (ctrl && shift && (sym == XK_C || sym == XK_c)) { if (sel_on) own(a_clipboard, sel_text()); return; }
    if (ctrl && shift && (sym == XK_V || sym == XK_v)) { request_paste(a_clipboard); return; }
    if (shift && sym == XK_Insert) { request_paste(XA_PRIMARY); return; }
    if (shift && sym == XK_Prior) { scroll_view(rows - 1); return; }
    if (shift && sym == XK_Next) { scroll_view(-(rows - 1)); return; }
    if (shift && sym == XK_Home) { scroll_view(sb_len); return; }
    if (shift && sym == XK_End) { scroll_view(-sb_len); return; }
    if (ctrl && (sym == XK_plus || sym == XK_equal || sym == XK_KP_Add || sym == XK_minus || sym == XK_KP_Subtract || sym == XK_0)) {
        font_size = sym == XK_0 ? 12 : font_size + ((sym == XK_minus || sym == XK_KP_Subtract) ? -1 : 1);
        if (font_size < 6) font_size = 6;
        if (font_size > 40) font_size = 40;
        open_fonts();
        int w = winw, h = winh;
        winw = 0;
        resize_window(w, h);
        return;
    }

    int mod = 1 + (shift ? 1 : 0) + (altk ? 2 : 0) + (ctrl ? 4 : 0);
    char seq[32] = "";
    const char *cursor_keys = "ABCD";
    switch (sym) {
    case XK_Up: case XK_Down: case XK_Right: case XK_Left: {
        char k = cursor_keys[sym == XK_Up ? 0 : sym == XK_Down ? 1 : sym == XK_Right ? 2 : 3];
        if (mod > 1) snprintf(seq, sizeof seq, "\033[1;%d%c", mod, k);
        else snprintf(seq, sizeof seq, m_appcursor ? "\033O%c" : "\033[%c", k);
        break;
    }
    case XK_Home: if (mod > 1) snprintf(seq, sizeof seq, "\033[1;%dH", mod); else strcpy(seq, m_appcursor ? "\033OH" : "\033[H"); break;
    case XK_End: if (mod > 1) snprintf(seq, sizeof seq, "\033[1;%dF", mod); else strcpy(seq, m_appcursor ? "\033OF" : "\033[F"); break;
    case XK_Insert: case XK_Delete: case XK_Prior: case XK_Next: {
        int k = sym == XK_Insert ? 2 : sym == XK_Delete ? 3 : sym == XK_Prior ? 5 : 6;
        if (mod > 1) snprintf(seq, sizeof seq, "\033[%d;%d~", k, mod);
        else snprintf(seq, sizeof seq, "\033[%d~", k);
        break;
    }
    case XK_F1: case XK_F2: case XK_F3: case XK_F4:
        if (mod > 1) snprintf(seq, sizeof seq, "\033[1;%d%c", mod, (int)('P' + (sym - XK_F1)));
        else snprintf(seq, sizeof seq, "\033O%c", (int)('P' + (sym - XK_F1)));
        break;
    case XK_F5: case XK_F6: case XK_F7: case XK_F8: case XK_F9: case XK_F10: case XK_F11: case XK_F12: {
        static const int codes[] = { 15, 17, 18, 19, 20, 21, 23, 24 };
        int k = codes[sym - XK_F5];
        if (mod > 1) snprintf(seq, sizeof seq, "\033[%d;%d~", k, mod);
        else snprintf(seq, sizeof seq, "\033[%d~", k);
        break;
    }
    case XK_BackSpace: strcpy(seq, ctrl ? "\010" : altk ? "\033\177" : "\177"); break;
    case XK_ISO_Left_Tab: strcpy(seq, "\033[Z"); break;
    case XK_Tab: strcpy(seq, shift ? "\033[Z" : "\t"); break;
    case XK_Return: case XK_KP_Enter: strcpy(seq, altk ? "\033\r" : "\r"); break;
    case XK_Escape: strcpy(seq, "\033"); break;
    default:
        if (n > 0) {
            if (altk && n == 1) { seq[0] = '\033'; seq[1] = text[0]; seq[2] = 0; }
            else { tty_write(text, n); scroll_off = 0; sel_on = 0; dirty = 1; return; }
        }
    }
    if (seq[0]) {
        tty_puts(seq);
        scroll_off = 0;
        dirty = 1;
    }
}

static void button(XButtonEvent *e, int press) {
    int b = e->button;
    if ((b == Button4 || b == Button5) && press) {
        int up = b == Button4;
        if (m_mouse && !(e->state & ShiftMask)) { mouse_report(up ? 64 : 65, e->x, e->y, 0, e->state); return; }
        if (alt) {                                 /* full-screen apps: the wheel moves like arrow keys */
            const char *k = up ? (m_appcursor ? "\033OA" : "\033[A") : (m_appcursor ? "\033OB" : "\033[B");
            for (int i = 0; i < 3; i++) tty_puts(k);
            return;
        }
        scroll_view(up ? 3 : -3);
        return;
    }
    if (b == Button4 || b == Button5) return;
    if (m_mouse && !(e->state & ShiftMask)) {
        mouse_report(b == Button1 ? 0 : b == Button2 ? 1 : 2, e->x, e->y, !press, e->state);
        return;
    }
    if (b == Button1 && press && (e->state & ControlMask) && open_url_at(e->x, e->y)) return;
    if (b == Button1) {
        if (press) {
            click_count = (e->time - last_click_time < 350) ? click_count % 3 + 1 : 1;
            last_click_time = e->time;
            cell_at(e->x, e->y, &sel_a_line, &sel_a_col);
            sel_b_line = sel_a_line;
            sel_b_col = sel_a_col;
            sel_mode = click_count - 1;
            sel_on = click_count > 1;
            selecting = 1;
            if (sel_on) sel_extend_words();
        } else {
            selecting = 0;
            if (sel_on) own(XA_PRIMARY, sel_text());
        }
        dirty = 1;
    } else if (b == Button2 && press) {
        request_paste(XA_PRIMARY);
    }
}

static void motion(XMotionEvent *e) {
    if (m_mouse == 1003 || (m_mouse == 1002 && (e->state & (Button1Mask | Button2Mask | Button3Mask)))) {
        if (!(e->state & ShiftMask)) {
            int b = (e->state & Button1Mask) ? 0 : (e->state & Button2Mask) ? 1 : (e->state & Button3Mask) ? 2 : 3;
            mouse_report(32 + b, e->x, e->y, 0, e->state);
            return;
        }
    }
    if (!selecting) return;
    long l;
    int c;
    cell_at(e->x, e->y, &l, &c);
    if (sel_mode) {
        long al = sel_a_line;
        int ac = sel_a_col;
        sel_b_line = l;
        sel_b_col = c;
        sel_extend_words();
        (void)al; (void)ac;
    } else {
        sel_b_line = l;
        sel_b_col = c;
        sel_on = sel_a_line != sel_b_line || sel_a_col != sel_b_col;
    }
    if (e->y < PAD) scroll_view(1);
    else if (e->y > winh - PAD) scroll_view(-1);
    dirty = 1;
}

static void selection_request(XSelectionRequestEvent *r) {
    XSelectionEvent ne;
    memset(&ne, 0, sizeof ne);
    ne.type = SelectionNotify;
    ne.requestor = r->requestor;
    ne.selection = r->selection;
    ne.target = r->target;
    ne.time = r->time;
    ne.property = None;
    Atom prop = r->property == None ? r->target : r->property;
    const char *data = r->selection == XA_PRIMARY ? sel_primary : sel_clip;
    if (data) {
        if (r->target == a_targets) {
            Atom t[] = { a_targets, a_utf8, XA_STRING, a_text };
            XChangeProperty(dpy, r->requestor, prop, XA_ATOM, 32, PropModeReplace, (unsigned char *)t, 4);
            ne.property = prop;
        } else if (r->target == a_utf8 || r->target == XA_STRING || r->target == a_text) {
            XChangeProperty(dpy, r->requestor, prop, r->target == XA_STRING ? XA_STRING : a_utf8, 8, PropModeReplace,
                            (const unsigned char *)data, strlen(data));
            ne.property = prop;
        }
    }
    XSendEvent(dpy, r->requestor, False, 0, (XEvent *)&ne);
}

static void selection_notify(XSelectionEvent *e) {
    if (e->property == None) {
        if (e->target == a_utf8) XConvertSelection(dpy, e->selection, XA_STRING, a_paste, win, CurrentTime);
        return;
    }
    Atom type;
    int fmt;
    unsigned long n = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, win, e->property, 0, 1 << 22, True, AnyPropertyType, &type, &fmt, &n, &after, &data) == Success
        && data && fmt == 8)
        paste((const char *)data, n);
    if (data) XFree(data);
}

/* ---------------------------------------------------------------- start */
static void on_child(int sig) {
    (void)sig;
    int saved_errno = errno, status;
    while (waitpid(-1, &status, WNOHANG) > 0) child_gone = 1;
    errno = saved_errno;
}

static void spawn_shell(char **argv, const char *dir) {
    pty = posix_openpt(O_RDWR | O_NOCTTY);
    if (pty < 0 || grantpt(pty) || unlockpt(pty)) { perror("yadw-term: pty"); exit(1); }
    char *slave = ptsname(pty);
    struct winsize ws = { (unsigned short)rows, (unsigned short)cols, (unsigned short)(cols * cw), (unsigned short)(rows * ch) };
    child = fork();
    if (child < 0) { perror("yadw-term: fork"); exit(1); }
    if (child == 0) {
        setsid();
        int s = open(slave, O_RDWR);
        if (s < 0) _exit(1);
        ioctl(s, TIOCSCTTY, 0);
        ioctl(s, TIOCSWINSZ, &ws);
        dup2(s, 0);
        dup2(s, 1);
        dup2(s, 2);
        if (s > 2) close(s);
        close(pty);
        char wid[32];
        snprintf(wid, sizeof wid, "%lu", (unsigned long)win);
        setenv("WINDOWID", wid, 1);
        setenv("TERM", "xterm-256color", 1);
        setenv("COLORTERM", "truecolor", 1);
        unsetenv("COLUMNS");
        unsetenv("LINES");
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        if (dir && chdir(dir)) { }
        if (argv && argv[0]) execvp(argv[0], argv);
        else {
            const char *sh = getenv("SHELL");
            if (!sh || !sh[0]) sh = "/bin/sh";
            execl(sh, sh, (char *)NULL);
            execl("/bin/sh", "sh", (char *)NULL);
        }
        _exit(127);
    }
    fcntl(pty, F_SETFL, fcntl(pty, F_GETFL) | O_NONBLOCK);
    fcntl(pty, F_SETFD, FD_CLOEXEC);
}

static int pick_argb_visual(void) {
    char cm[32];
    snprintf(cm, sizeof cm, "_NET_WM_CM_S%d", scr);
    if (XGetSelectionOwner(dpy, XInternAtom(dpy, cm, False)) == None) return 0;   /* nobody composites */
    XVisualInfo tpl = { .screen = scr, .depth = 32, .class = TrueColor };
    int n = 0;
    XVisualInfo *vi = XGetVisualInfo(dpy, VisualScreenMask | VisualDepthMask | VisualClassMask, &tpl, &n);
    for (int i = 0; i < n; i++) {
        XRenderPictFormat *f = XRenderFindVisualFormat(dpy, vi[i].visual);
        if (f && f->type == PictTypeDirect && f->direct.alphaMask) {
            visual = vi[i].visual;
            depth = 32;
            XFree(vi);
            return 1;
        }
    }
    if (vi) XFree(vi);
    return 0;
}

static void usage(void) {
    fprintf(stderr, "usage: yadw-term [-c class] [-t title] [-g COLSxROWS] [-f font] [-d dir] [-e command args...]\n");
    exit(1);
}

int main(int argc, char **argv) {
    setlocale(LC_ALL, "");
    if (!strstr(setlocale(LC_CTYPE, NULL) ? setlocale(LC_CTYPE, NULL) : "", "UTF-8")) setlocale(LC_CTYPE, "C.UTF-8");
    const char *cls = "Yadw-term", *title = "Terminal", *dir = NULL;
    int gc = 92, gr = 28;
    char **cmd = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-e")) { if (i + 1 < argc) cmd = &argv[i + 1]; break; }
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) cls = argv[++i];
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) title = argv[++i];
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) dir = argv[++i];
        else if (!strcmp(argv[i], "-f") && i + 1 < argc) {
            snprintf(font_name, sizeof font_name, "%s", argv[++i]);
            char *sz = strstr(font_name, ":size=");
            if (sz) { font_size = atof(sz + 6); *sz = 0; }
        } else if (!strcmp(argv[i], "-g") && i + 1 < argc) {
            if (sscanf(argv[++i], "%dx%d", &gc, &gr) != 2) usage();
        } else usage();
    }
    int cli_font = strcmp(font_name, DEF_FONT) != 0;
    char cli_name[128];
    double cli_size = font_size;
    snprintf(cli_name, sizeof cli_name, "%s", font_name);
    load_config();
    if (cli_font) { snprintf(font_name, sizeof font_name, "%s", cli_name); font_size = cli_size; }   /* -f wins */
    cursor_style = cfg_cursor;
    for (int i = 0; i < 16; i++) palette[i] = PAL16[i];
    for (int i = 0; i < 216; i++) {
        int r = i / 36, g = (i / 6) % 6, b = i % 6;
        palette[16 + i] = ((r ? r * 40 + 55 : 0) << 16) | ((g ? g * 40 + 55 : 0) << 8) | (b ? b * 40 + 55 : 0);
    }
    for (int i = 0; i < 24; i++) { int v = 8 + i * 10; palette[232 + i] = (v << 16) | (v << 8) | v; }
    tmpl = (Cell){ ' ', C_DEF, C_DEF, 0 };

    if (!(dpy = XOpenDisplay(NULL))) { fprintf(stderr, "yadw-term: no X display\n"); return 1; }
    scr = DefaultScreen(dpy);
    visual = DefaultVisual(dpy, scr);
    depth = DefaultDepth(dpy, scr);
    argb = opacity < 0.995 && pick_argb_visual();
    cmap = argb ? XCreateColormap(dpy, RootWindow(dpy, scr), visual, AllocNone) : DefaultColormap(dpy, scr);
    open_fonts();

    winw = gc * cw + 2 * PAD;
    winh = gr * ch + 2 * PAD;
    XSetWindowAttributes wa;
    memset(&wa, 0, sizeof wa);
    wa.colormap = cmap;
    wa.border_pixel = 0;
    wa.background_pixel = argb ? 0 : BG_RGB;
    wa.bit_gravity = NorthWestGravity;
    wa.event_mask = KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | ExposureMask |
                    StructureNotifyMask | FocusChangeMask | PropertyChangeMask;
    win = XCreateWindow(dpy, RootWindow(dpy, scr), 0, 0, winw, winh, 0, depth, InputOutput, visual,
                        CWColormap | CWBorderPixel | CWBackPixel | CWBitGravity | CWEventMask, &wa);
    XClassHint ch_ = { (char *)"yadw-term", (char *)cls };
    XSetClassHint(dpy, win, &ch_);
    XSizeHints *sh = XAllocSizeHints();
    sh->flags = PMinSize | PBaseSize | PResizeInc;
    sh->base_width = sh->base_height = 2 * PAD;
    sh->width_inc = cw;
    sh->height_inc = ch;
    sh->min_width = 2 * PAD + 10 * cw;
    sh->min_height = 2 * PAD + 2 * ch;
    XSetWMNormalHints(dpy, win, sh);
    XFree(sh);
    XWMHints *wh = XAllocWMHints();
    wh->flags = InputHint;
    wh->input = True;
    XSetWMHints(dpy, win, wh);
    XFree(wh);
    a_targets = XInternAtom(dpy, "TARGETS", False);
    a_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    a_text = XInternAtom(dpy, "TEXT", False);
    a_clipboard = XInternAtom(dpy, "CLIPBOARD", False);
    a_paste = XInternAtom(dpy, "YADW_PASTE", False);
    a_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    a_netname = XInternAtom(dpy, "_NET_WM_NAME", False);
    a_pid = XInternAtom(dpy, "_NET_WM_PID", False);
    XSetWMProtocols(dpy, win, &a_delete, 1);
    long pid = getpid();
    XChangeProperty(dpy, win, a_pid, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&pid, 1);
    set_title(title);
    XSetLocaleModifiers("");
    if ((xim = XOpenIM(dpy, NULL, NULL, NULL)))
        xic = XCreateIC(xim, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, win, XNFocusWindow, win, NULL);

    wgc = XCreateGC(dpy, win, 0, NULL);       /* matches the window depth (32 when see-through) */
    buf = 0;
    resize_window(winw, winh);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_child;
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);
    struct sigaction su;
    memset(&su, 0, sizeof su);
    su.sa_handler = on_usr1;
    sigaction(SIGUSR1, &su, NULL);
    signal(SIGPIPE, SIG_IGN);
    spawn_shell(cmd, dir);
    XMapWindow(dpy, win);

    int xfd = ConnectionNumber(dpy);
    unsigned char rbuf[65536];
    double last_step = now_ms();
    for (;;) {
        while (XPending(dpy)) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (XFilterEvent(&ev, None)) continue;
            switch (ev.type) {
            case KeyPress: key_press(&ev.xkey); break;
            case ButtonPress: button(&ev.xbutton, 1); break;
            case ButtonRelease: button(&ev.xbutton, 0); break;
            case MotionNotify: motion(&ev.xmotion); break;
            case Expose: if (ev.xexpose.count == 0) dirty = 1; break;
            case ConfigureNotify: resize_window(ev.xconfigure.width, ev.xconfigure.height); break;
            case FocusIn:
                focused = 1;
                if (xic) XSetICFocus(xic);
                if (m_focus) tty_puts("\033[I");
                dirty = 1;
                break;
            case FocusOut:
                focused = 0;
                if (xic) XUnsetICFocus(xic);
                if (m_focus) tty_puts("\033[O");
                dirty = 1;
                break;
            case SelectionRequest: selection_request(&ev.xselectionrequest); break;
            case SelectionNotify: selection_notify(&ev.xselection); break;
            case SelectionClear: break;
            case ClientMessage:
                if ((Atom)ev.xclient.data.l[0] == a_delete) { if (child > 0) kill(child, SIGHUP); goto out; }
                break;
            }
        }
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(xfd, &fds);
        FD_SET(pty, &fds);
        double now = now_ms();
        if (reload_wanted) {                     /* the Settings app changed something */
            reload_wanted = 0;
            int font_changed = load_config();
            for (int i = 0; i < 16; i++) palette[i] = PAL16[i];
            cursor_style = cfg_cursor;
            if (font_changed) {
                open_fonts();
                XSizeHints *hints = XAllocSizeHints();
                hints->flags = PMinSize | PBaseSize | PResizeInc;
                hints->base_width = hints->base_height = 2 * PAD;
                hints->width_inc = cw;
                hints->height_inc = ch;
                hints->min_width = 2 * PAD + 10 * cw;
                hints->min_height = 2 * PAD + 2 * ch;
                XSetWMNormalHints(dpy, win, hints);
                XFree(hints);
                int w = winw, h = winh;
                winw = 0;
                resize_window(w, h);
            }
            XSetWindowBackground(dpy, win, BG_RGB);
            dirty = 1;
        }
        if (blink && focused && now - blink_t0 >= 530) {   /* blinking cursor */
            blink_on = !blink_on;
            blink_t0 = now;
            dirty = 1;
        }
        int anim = animating();
        struct timeval tv, *tvp = NULL;
        double wait = 1e9;
        if (dirty || anim) wait = 16 - (now - last_draw);
        if (blink && focused) {
            double bw = blink_t0 + 530 - now;
            if (bw < wait) wait = bw;
        }
        if (wait < 1e9) {
            if (wait < 0) wait = 0;
            tv.tv_sec = (long)(wait / 1000);
            tv.tv_usec = (long)(fmod(wait, 1000) * 1000);
            tvp = &tv;
        }
        if (XEventsQueued(dpy, QueuedAfterFlush)) { tv.tv_sec = 0; tv.tv_usec = 0; tvp = &tv; }
        int r = select((xfd > pty ? xfd : pty) + 1, &fds, NULL, NULL, tvp);
        if (r < 0 && errno != EINTR) break;
        if (r > 0 && FD_ISSET(pty, &fds)) {
            for (int k = 0; k < 8; k++) {
                ssize_t n = read(pty, rbuf, sizeof rbuf);
                if (n > 0) { process(rbuf, n); blink_on = 1; blink_t0 = now_ms(); continue; }
                if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) goto out;   /* the shell ended */
                break;
            }
        }
        now = now_ms();
        if (anim || dirty) {
            step_animation(now - last_step);
            last_step = now;
        } else {
            last_step = now;
        }
        if ((dirty || anim) && now - last_draw >= 15) {
            dirty = 0;
            draw();
        }
    }
out:
    XCloseDisplay(dpy);
    return 0;
}
