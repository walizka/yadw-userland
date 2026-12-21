/* yadw-about: "About This yadwOS". A small window with the logo, the version and what the computer has. */
#define _DEFAULT_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <cairo.h>
#include <librsvg/rsvg.h>
#include <locale.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <unistd.h>
#ifdef __FreeBSD__
#include <sys/types.h>
#include <sys/sysctl.h>
#endif

#ifndef SHARE
#define SHARE "/usr/local/share/yadwde"
#endif
#ifndef YADWOS_VERSION
#define YADWOS_VERSION "1.0"
#endif
#define W 560
#define H 300

static Display *dpy;
static Window win;
static int hover, sw_, sh_;
static char kernel[128], cpu[128], mem[64], disp[64];

static void text(cairo_t *cr, const char *font, const char *s, double x, double y, unsigned c) {
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string(font);
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(l, s, -1);
    pango_layout_set_width(l, (W - (int)x - 24) * PANGO_SCALE);
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    cairo_set_source_rgb(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
}

static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

static void draw(void) {
    cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    cairo_t *cr = cairo_create(img);
    cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, H);
    cairo_pattern_add_color_stop_rgb(g, 0, 0.13, 0.15, 0.18);
    cairo_pattern_add_color_stop_rgb(g, 1, 0.10, 0.11, 0.13);
    cairo_set_source(cr, g);
    cairo_paint(cr);
    cairo_pattern_destroy(g);

    char path[512];
    snprintf(path, sizeof path, "%s/icons/yadwos.svg", getenv("YADWDE_SHARE") ? getenv("YADWDE_SHARE") : SHARE);
    GError *err = NULL;
    RsvgHandle *h = rsvg_handle_new_from_file(path, &err);
    if (h) {
        RsvgRectangle vp = { 34, 64, 150, 150 };
        rsvg_handle_render_document(h, cr, &vp, NULL);
        g_object_unref(h);
    }
    if (err) g_error_free(err);

    double x = 214;
    text(cr, "Noto Sans Bold 26", "yadwOS", x, 40, 0xf2f5f8);
    text(cr, "Noto Sans 11", "Version " YADWOS_VERSION, x, 82, 0x9aa3ad);
    const char *keys[] = { "Kernel", "Processor", "Memory", "Display", "Desktop", "Shell" };
    const char *vals[] = { kernel, cpu, mem, disp, "yadwde", "yadwsh" };
    for (int i = 0; i < 6; i++) {
        text(cr, "Noto Sans Bold 10", keys[i], x, 116 + i * 22, 0xe9edf2);
        text(cr, "Noto Sans 10", vals[i], x + 86, 116 + i * 22, 0xb7bfc8);
    }
    rrect(cr, W - 150, H - 50, 126, 32, 8);
    cairo_set_source_rgb(cr, hover ? 0.20 : 0.12, hover ? 0.68 : 0.62, hover ? 0.90 : 0.82);
    cairo_fill(cr);
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string("Noto Sans Bold 10");
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(l, "More Info...", -1);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_move_to(cr, W - 150 + (126 - tw) / 2.0, H - 50 + (32 - th) / 2.0);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
    text(cr, "Noto Sans 9", "JNU is based on FreeBSD.", 34, H - 42, 0x6f7a85);
    cairo_destroy(cr);

    XWindowAttributes wa;
    XGetWindowAttributes(dpy, win, &wa);
    cairo_surface_t *s = cairo_xlib_surface_create(dpy, win, wa.visual, W, H);
    cr = cairo_create(s);
    cairo_set_source_surface(cr, img, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(s);
    cairo_surface_destroy(img);
    XFlush(dpy);
}

static void info(void) {
    struct utsname u;
    if (!uname(&u)) snprintf(kernel, sizeof kernel, "%s %s", u.sysname, u.release);
    snprintf(cpu, sizeof cpu, "unknown");
#ifdef __FreeBSD__
    size_t l = sizeof cpu;
    if (sysctlbyname("hw.model", cpu, &l, NULL, 0)) snprintf(cpu, sizeof cpu, "unknown");
#else
    FILE *f = fopen("/proc/cpuinfo", "r");
    char line[256];
    while (f && fgets(line, sizeof line, f))
        if (!strncmp(line, "model name", 10) && strchr(line, ':')) {
            snprintf(cpu, sizeof cpu, "%s", strchr(line, ':') + 2);
            cpu[strcspn(cpu, "\n")] = 0;
            break;
        }
    if (f) fclose(f);
#endif
    int n = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (n > 1) {
        char t[160];
        snprintf(t, sizeof t, "%s (%d cores)", cpu, n);
        snprintf(cpu, sizeof cpu, "%s", t);
    }
    double gb = (double)sysconf(_SC_PHYS_PAGES) * (double)sysconf(_SC_PAGESIZE) / (1024.0 * 1024 * 1024);
    snprintf(mem, sizeof mem, "%.1f GB", gb);
    snprintf(disp, sizeof disp, "%d x %d", sw_, sh_);
}

int main(void) {
    setlocale(LC_ALL, "");
    signal(SIGCHLD, SIG_IGN);
    if (!(dpy = XOpenDisplay(NULL))) { fprintf(stderr, "yadw-about: no X display\n"); return 1; }
    int scr = DefaultScreen(dpy);
    sw_ = DisplayWidth(dpy, scr);
    sh_ = DisplayHeight(dpy, scr);
    info();
    win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), (sw_ - W) / 2, (sh_ - H) / 3, W, H, 0, 0, 0x1b1e22);
    XSizeHints *hints = XAllocSizeHints();
    hints->flags = PMinSize | PMaxSize;
    hints->min_width = hints->max_width = W;
    hints->min_height = hints->max_height = H;
    XSetWMNormalHints(dpy, win, hints);
    XFree(hints);
    XClassHint ch = { "yadw-about", "About" };
    XSetClassHint(dpy, win, &ch);
    XStoreName(dpy, win, "About This yadwOS");
    Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_NAME", False), utf8, 8, PropModeReplace,
                    (unsigned char *)"About This yadwOS", 17);
    Atom del = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &del, 1);
    XSelectInput(dpy, win, ExposureMask | ButtonPressMask | PointerMotionMask | KeyPressMask | LeaveWindowMask);
    XMapWindow(dpy, win);
    for (;;) {
        XEvent e;
        XNextEvent(dpy, &e);
        if (e.type == Expose && e.xexpose.count == 0) draw();
        else if (e.type == MotionNotify || e.type == LeaveNotify) {
            int x = e.xmotion.x, y = e.xmotion.y;
            int h = e.type == MotionNotify && x >= W - 150 && x < W - 24 && y >= H - 50 && y < H - 18;
            if (h != hover) { hover = h; draw(); }
        } else if (e.type == ButtonPress) {
            int x = e.xbutton.x, y = e.xbutton.y;
            if (x >= W - 150 && x < W - 24 && y >= H - 50 && y < H - 18 && fork() == 0) {
                setsid();
                signal(SIGCHLD, SIG_DFL);
                execlp("st", "st", "-c", "About", "-f", "Noto Sans Mono:size=12", "-e", "sh", "-c",
                       "fastfetch; printf '\\n  Press Enter to close'; read x", (char *)NULL);
                _exit(127);
            }
        } else if (e.type == KeyPress) {
            KeySym k = XLookupKeysym(&e.xkey, 0);
            if (k == XK_Escape || k == XK_q || k == XK_w) break;
        } else if (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == del) {
            break;
        }
    }
    XCloseDisplay(dpy);
    return 0;
}
