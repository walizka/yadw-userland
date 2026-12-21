/* yadw-installer: Install yadwOS, the window that puts yadwOS from the live USB / SD card on a disk.
 *
 * Steps on the left: Introduction, Destination (which disk), Installation Type (next to Windows with a
 * slider for how much space each gets, or erase the disk), Account (a password for the login screen),
 * Summary, Installation (progress), Done. The work is done as root by
 * `doas -n /usr/local/sbin/yadwos-install --list / --install DISK HOW USER`; this window runs as you. */
#define _DEFAULT_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo-xlib.h>
#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <librsvg/rsvg.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define W        820
#define H        560
#define SIDE     220
#define FONT     "Noto Sans 10"
#define FONT_B   "Noto Sans Bold 10"
#define FONT_T   "Noto Sans Bold 18"
#define FONT_S   "Noto Sans 9"
#define BG       0x1c2026
#define SIDEBG   0x16191e
#define CARD     0x242a32
#define CARD2    0x2d343d
#define TXT      0xe9edf2
#define TXT2     0x9aa3ad
#define ACCENT   0x3b82f6
#define RED      0xd9454f
#define WINC     0x7c8ea3
#define YADWC    0x3b82f6
#define BACKEND  "/usr/local/sbin/yadwos-install"
#define GB       1000000000.0

static Display *dpy;
static Window win;
static int scr;
static Pixmap back;
static cairo_surface_t *backs;
static Atom a_delete;
static int animating;
static double frame_dt = 16;

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}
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
/* text; align 0 left, 1 center, 2 right; maxw > 0 wraps (wrap) or cuts it; returns the height */
static int text_w(cairo_t *cr, const char *s, const char *font, double x, double y, unsigned rgb, double a, int align,
                  int maxw, int wrap) {
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string(font);
    pango_layout_set_font_description(l, fd);
    pango_layout_set_text(l, s, -1);
    if (maxw > 0) {
        pango_layout_set_width(l, maxw * PANGO_SCALE);
        if (wrap) pango_layout_set_wrap(l, PANGO_WRAP_WORD);
        else pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    }
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    double tx = align == 1 ? x - tw / 2.0 : align == 2 ? x - tw : x;
    cairo_move_to(cr, tx, wrap ? y : y - th / 2.0);
    col(cr, rgb, a);
    pango_cairo_show_layout(cr, l);
    cairo_new_path(cr);
    pango_font_description_free(fd);
    g_object_unref(l);
    return th;
}
static void text(cairo_t *cr, const char *s, const char *font, double x, double y, unsigned rgb, int align) {
    text_w(cr, s, font, x, y, rgb, 1, align, 0, 0);
}
static int para(cairo_t *cr, const char *s, double x, double y, double w, unsigned rgb) {
    return text_w(cr, s, FONT, x, y, rgb, 1, 0, (int)w, 1);
}

static cairo_surface_t *icon(const char *name, int size) {
    static struct { char name[64]; int size; cairo_surface_t *s; } cache[16];
    static int n;
    for (int i = 0; i < n; i++) if (cache[i].size == size && !strcmp(cache[i].name, name)) return cache[i].s;
    static const char *dirs[] = { "apps", "devices", "places", "actions" };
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
    if (n < 16) { snprintf(cache[n].name, sizeof cache[n].name, "%s", name); cache[n].size = size; cache[n].s = s; n++; }
    return s;
}
static void draw_icon(cairo_t *cr, const char *name, double x, double y, int size) {
    cairo_surface_t *s = icon(name, size);
    if (!s) return;
    cairo_set_source_surface(cr, s, x, y);
    cairo_paint(cr);
}

/* ---------------------------------------------------------------- what's on the disks (from --list) */
typedef struct { int idx; double start, size, min; char type[40], fs[16], info[24]; } Part;
typedef struct { double start, size; } Free;
typedef struct {
    char name[16], scheme[8], desc[96];
    double bytes;
    int np, nf;
    Part p[24];
    Free f[24];
} Disk;
static Disk disks[8];
static int ndisks, list_state;                  /* 0 looking, 1 done, 2 failed */
static char boot_method[8] = "UEFI", list_err[256];
static double need_bytes = 16e9;

static void parse_list(char *buf) {
    ndisks = 0;
    for (char *l = strtok(buf, "\n"); l; l = strtok(NULL, "\n")) {
        Disk *d = ndisks ? &disks[ndisks - 1] : NULL;
        if (l[0] == 'M') sscanf(l, "M %7s %lf", boot_method, &need_bytes);
        else if (l[0] == 'D' && ndisks < 8) {
            d = &disks[ndisks++];
            memset(d, 0, sizeof *d);
            int off = 0;
            double ss;
            sscanf(l, "D %15s %lf %lf %7s %n", d->name, &d->bytes, &ss, d->scheme, &off);
            snprintf(d->desc, sizeof d->desc, "%s", off ? l + off : "Disk");
        } else if (l[0] == 'P' && d && d->np < 24) {
            Part *p = &d->p[d->np];
            char dn[16];
            if (sscanf(l, "P %15s %d %lf %lf %39s %15s %23s", dn, &p->idx, &p->start, &p->size, p->type, p->fs, p->info) == 7) {
                p->min = atof(p->info);
                d->np++;
            }
        } else if (l[0] == 'F' && d && d->nf < 24) {
            char dn[16];
            Free *f = &d->f[d->nf];
            if (sscanf(l, "F %15s %lf %lf", dn, &f->start, &f->size) == 3 && f->size >= 8e6) d->nf++;
        }
    }
}

static int has_windows(Disk *d) {
    for (int i = 0; i < d->np; i++)
        if (!strcmp(d->p[i].fs, "ntfs") || !strcmp(d->p[i].info, "windows") || !strcmp(d->p[i].info, "locked")) return 1;
    return 0;
}

static void disk_summary(Disk *d, char *out, size_t n) {
    double free_ = 0;
    for (int i = 0; i < d->nf; i++) free_ += d->f[i].size;
    if (!d->np) { snprintf(out, n, "Empty"); return; }
    const char *what = has_windows(d) ? "Windows" : "Has other partitions";
    for (int i = 0; i < d->np && !has_windows(d); i++) if (!strcmp(d->p[i].info, "bsd")) what = "yadwOS or FreeBSD";
    if (free_ >= 1e9) snprintf(out, n, "%s, %.0f GB free", what, free_ / GB);
    else snprintf(out, n, "%s", what);
}

/* next to Windows: the NTFS partition to make smaller and the free space right after it */
typedef struct { int ok, shrink_idx; double ntfs_size, ntfs_min, adj_start, adj_size, ymin, ymax; char why[200]; } Beside;
static Beside beside;
static double ysize;                             /* what yadwOS gets, chosen on the slider */

static void plan_beside(Disk *d) {
    memset(&beside, 0, sizeof beside);
    beside.shrink_idx = -1;
    if (strcmp(boot_method, "UEFI")) { snprintf(beside.why, sizeof beside.why, "This computer started in BIOS mode: installing next to another system needs UEFI."); return; }
    if (strcmp(d->scheme, "GPT")) { snprintf(beside.why, sizeof beside.why, "This disk uses the old MBR layout. Only erasing it works."); return; }
    /* the biggest NTFS partition that can shrink */
    Part *best = NULL;
    const char *blocked = NULL;
    for (int i = 0; i < d->np; i++) {
        Part *p = &d->p[i];
        if (!strcmp(p->info, "locked")) blocked = "Windows is encrypted with BitLocker. Turn BitLocker off in Windows first.";
        if (strcmp(p->fs, "ntfs")) continue;
        if (!strcmp(p->info, "hibernated")) { blocked = "Windows is asleep (Fast Startup). In Windows turn off Fast Startup, shut down, then try again."; continue; }
        if (p->min <= 0) { blocked = "Windows needs a disk check. Start Windows, shut it down normally, then try again."; continue; }
        if (!best || p->size > best->size) best = p;
    }
    Free *bigfree = NULL;
    for (int i = 0; i < d->nf; i++) if (!bigfree || d->f[i].size > bigfree->size) bigfree = &d->f[i];
    if (best) {
        beside.shrink_idx = best->idx;
        beside.ntfs_size = best->size;
        beside.ntfs_min = best->min;
        beside.adj_start = best->start + best->size;
        for (int i = 0; i < d->nf; i++)
            if (fabs(d->f[i].start - beside.adj_start) < 2e6) beside.adj_size = d->f[i].size;
        double keep = best->min * 1.1 + 8e9;          /* Windows keeps room for its updates */
        beside.ymax = beside.adj_size + best->size - keep;
        beside.ymin = need_bytes > beside.adj_size ? need_bytes : beside.adj_size;
        if (beside.ymax >= beside.ymin) {
            beside.ok = 1;
            double half = (best->size + beside.adj_size) / 2;
            ysize = half < beside.ymin ? beside.ymin : half > beside.ymax ? beside.ymax : half;
            return;
        }
    }
    if (bigfree && bigfree->size >= need_bytes) {      /* no Windows to shrink, but free space */
        beside.ok = 1;
        beside.shrink_idx = -1;
        beside.adj_start = bigfree->start;
        beside.adj_size = beside.ymin = beside.ymax = ysize = bigfree->size;
        return;
    }
    snprintf(beside.why, sizeof beside.why, "%s", blocked ? blocked : "There isn't enough room: yadwOS needs about 16 GB.");
    if (!blocked) snprintf(beside.why, sizeof beside.why, "There isn't enough room next to what's there: yadwOS needs %.0f GB.", need_bytes / GB + 1);
}

/* ---------------------------------------------------------------- running the backend */
static pid_t child = -1;
static int child_out = -1;
static char obuf[65536];
static size_t olen;

static int start_backend(char *const args[], const char *stdin_text) {
    int in[2], out[2];
    if (pipe(in) || pipe(out)) return -1;
    child = fork();
    if (child == 0) {
        dup2(in[0], 0);
        dup2(out[1], 1);
        dup2(out[1], 2);
        close(in[1]);
        close(out[0]);
        execvp(args[0], args);
        printf("E Couldn't start the installer (%s).\n", strerror(errno));
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    if (stdin_text) { ssize_t r = write(in[1], stdin_text, strlen(stdin_text)); (void)r; }
    close(in[1]);
    child_out = out[0];
    fcntl(child_out, F_SETFL, O_NONBLOCK);
    olen = 0;
    obuf[0] = 0;
    return 0;
}

/* ---------------------------------------------------------------- the steps */
enum { S_INTRO, S_DISK, S_TYPE, S_ACCOUNT, S_SUMMARY, S_INSTALL, S_DONE };
static const char *STEPS[] = { "Introduction", "Destination", "Installation Type", "Account", "Summary", "Installation" };
static int step, dsel = -1, how;                 /* how: 0 next to Windows, 1 erase */
static double sel_y = -1, step_t = 1, prog = 0, prog_shown = 0;
static char prog_text[160] = "Getting ready...", err_msg[400];
static char user[64], pass1[128], pass2[128];
static int field;                                /* 0 password, 1 again */
static int confirm_erase;

typedef struct { double x, y, w, h; int kind, val; } Hit;
enum { H_NEXT, H_BACK, H_DISK, H_HOW, H_SLIDER, H_FIELD, H_RESTART, H_QUIT, H_CONFIRM };
static Hit hits[64];
static int nhits, mx = -1, my = -1, pressed = -1, sliding;
static double slider_x, slider_w;
static int hit(double x, double y, double w, double h, int kind, int val) {
    if (nhits < 64) hits[nhits++] = (Hit){ x, y, w, h, kind, val };
    return mx >= x && mx < x + w && my >= y && my < y + h;
}
static int hit_at(int x, int y) {
    for (int i = nhits - 1; i >= 0; i--)
        if (x >= hits[i].x && x < hits[i].x + hits[i].w && y >= hits[i].y && y < hits[i].y + hits[i].h) return i;
    return -1;
}

static void button(cairo_t *cr, double x, double y, double w, const char *label, unsigned c, int enabled, int kind, int val) {
    int hov = enabled && hit(x, y, w, 32, kind, val);
    rrect(cr, x, y, w, 32, 8);
    col(cr, c, enabled ? (hov ? 1 : 0.88) : 0.35);
    cairo_fill(cr);
    text_w(cr, label, FONT_B, x + w / 2, y + 16, 0xffffff, enabled ? 1 : 0.5, 1, 0, 0);
}
static void card(cairo_t *cr, double x, double y, double w, double h, int selected, int hov) {
    rrect(cr, x, y, w, h, 12);
    col(cr, hov && !selected ? CARD2 : CARD, 1);
    cairo_fill(cr);
    if (selected) {
        rrect(cr, x + 1, y + 1, w - 2, h - 2, 11);
        col(cr, ACCENT, 1);
        cairo_set_line_width(cr, 2);
        cairo_stroke(cr);
    }
}

/* a disk as a bar: its partitions to scale; with yadwOS, the part it gets */
static void disk_bar(cairo_t *cr, Disk *d, double x, double y, double w, double h, int with_yadwos) {
    rrect(cr, x, y, w, h, 5);
    col(cr, 0x14171b, 1);
    cairo_fill(cr);
    cairo_save(cr);
    rrect(cr, x, y, w, h, 5);
    cairo_clip(cr);
    for (int i = 0; i < d->np; i++) {
        Part *p = &d->p[i];
        double px = x + p->start / d->bytes * w, pw = p->size / d->bytes * w;
        if (with_yadwos && how == 1) continue;
        if (with_yadwos && how == 0 && p->idx == beside.shrink_idx) pw = (p->size - (ysize - beside.adj_size)) / d->bytes * w;
        unsigned c = !strcmp(p->fs, "ntfs") ? WINC : !strcmp(p->type, "efi") ? 0x8a6fb0 : !strcmp(p->info, "bsd") ? 0x4a9f75 : 0x55606c;
        cairo_rectangle(cr, px + 0.5, y, pw - 1 > 1 ? pw - 1 : 1, h);
        col(cr, c, 1);
        cairo_fill(cr);
    }
    if (with_yadwos) {
        double ys = how == 1 ? 0 : beside.shrink_idx >= 0 ? beside.adj_start - (ysize - beside.adj_size) : beside.adj_start;
        double yw = how == 1 ? d->bytes : ysize;
        cairo_rectangle(cr, x + ys / d->bytes * w, y, yw / d->bytes * w, h);
        col(cr, YADWC, 1);
        cairo_fill(cr);
        text(cr, "yadwOS", FONT_B, x + (ys + yw / 2) / d->bytes * w, y + h / 2, 0xffffff, 1);
    }
    cairo_restore(cr);
}

static const char *disk_name(Disk *d, char *b, size_t n) {
    snprintf(b, n, "%.0f GB  %s", d->bytes / GB, d->desc);
    return b;
}

static void s_intro(cairo_t *cr, double x, double y, double w) {
    draw_icon(cr, "yadwos", x, y, 72);
    text(cr, "Install yadwOS", FONT_T, x + 90, y + 24, TXT, 0);
    text(cr, "on the JNU kernel", FONT, x + 90, y + 50, TXT2, 0);
    y += 100;
    y += para(cr, "This puts yadwOS on a disk of this computer, with your files, settings and apps from this USB stick "
                  "or SD card. Then it starts without the stick, and faster.", x, y, w, TXT) + 14;
    y += para(cr, "You can keep Windows: yadwOS goes next to it, and when the computer starts you pick which one. "
                  "Or give yadwOS the whole disk.", x, y, w, TXT) + 14;
    para(cr, "Before you start: if you keep Windows, back up what matters to you, and in Windows turn off "
             "Fast Startup and BitLocker.", x, y, w, TXT2);
}

static void s_disk(cairo_t *cr, double x, double y, double w) {
    text(cr, "Where should yadwOS go?", FONT_T, x, y + 12, TXT, 0);
    y += 40;
    if (list_state == 0) {
        text(cr, "Looking at the disks...", FONT, x, y + 20, TXT2, 0);
        animating = 1;
        double t = now_ms() / 140;
        for (int i = 0; i < 8; i++) {
            double a = 2 * M_PI * i / 8;
            cairo_arc(cr, x + w / 2 + cos(a) * 14, y + 120 + sin(a) * 14, 3, 0, 2 * M_PI);
            col(cr, TXT, 0.15 + 0.85 * fmod(i - t + 80, 8) / 8);
            cairo_fill(cr);
        }
        return;
    }
    if (list_state == 2 || !ndisks) {
        para(cr, list_state == 2 ? list_err : "There's no disk to install on: yadwOS needs a disk of 16 GB or more, "
                                              "besides the stick or card it started from.", x, y, w, TXT2);
        return;
    }
    for (int i = 0; i < ndisks; i++) {
        Disk *d = &disks[i];
        double ch = 84;
        int hov = hit(x, y, w, ch, H_DISK, i);
        card(cr, x, y, w, ch, dsel == i, hov);
        draw_icon(cr, "drive-harddisk", x + 14, y + 12, 40);
        char b[160], s[160];
        text_w(cr, disk_name(d, b, sizeof b), FONT_B, x + 66, y + 22, TXT, 1, 0, (int)w - 80, 0);
        disk_summary(d, s, sizeof s);
        text(cr, s, FONT_S, x + 66, y + 42, TXT2, 0);
        disk_bar(cr, d, x + 66, y + 58, w - 84, 12, 0);
        y += ch + 10;
    }
}

static void s_type(cairo_t *cr, double x, double y, double w) {
    Disk *d = &disks[dsel];
    char b[160];
    text(cr, "How should yadwOS go on it?", FONT_T, x, y + 12, TXT, 0);
    text_w(cr, disk_name(d, b, sizeof b), FONT, x, y + 38, TXT2, 1, 0, (int)w, 0);
    y += 60;
    /* next to Windows */
    double ch = beside.ok ? 168 : 86;
    int hov = beside.ok && hit(x, y, w, beside.ok ? 64 : ch, H_HOW, 0);
    card(cr, x, y, w, ch, how == 0 && beside.ok, hov);
    const char *t0 = has_windows(d) ? "Install next to Windows" : "Install next to what's on the disk";
    text_w(cr, t0, FONT_B, x + 18, y + 24, TXT, beside.ok ? 1 : 0.5, 0, 0, 0);
    if (!beside.ok) para(cr, beside.why, x + 18, y + 40, w - 36, TXT2);
    else {
        text(cr, beside.shrink_idx >= 0 ? "Windows gets smaller to make room. Choose the sizes:" :
                                          "yadwOS goes in the free space; nothing on the disk changes.", FONT_S, x + 18, y + 44, TXT2, 0);
        if (how == 0) {
            /* the slider: Windows on the left, yadwOS on the right, the line between them dragged */
            double bx = x + 18, bw = w - 36, by = y + 78, bh = 34;
            double total = beside.ntfs_size + beside.adj_size;
            if (beside.shrink_idx < 0) total = ysize;
            double split = (total - ysize) / total;
            rrect(cr, bx, by, bw, bh, 8);
            col(cr, YADWC, 1);
            cairo_fill(cr);
            if (split > 0) {
                cairo_save(cr);
                rrect(cr, bx, by, bw, bh, 8);
                cairo_clip(cr);
                cairo_rectangle(cr, bx, by, bw * split, bh);
                col(cr, WINC, 1);
                cairo_fill(cr);
                /* how full Windows is */
                cairo_rectangle(cr, bx, by + bh - 5, bw * beside.ntfs_min / total, 5);
                cairo_set_source_rgba(cr, 0, 0, 0, 0.3);
                cairo_fill(cr);
                cairo_restore(cr);
                double kx = bx + bw * split;
                if (beside.ymax > beside.ymin) {
                    hit(bx, by - 6, bw, bh + 12, H_SLIDER, 0);
                    slider_x = bx;
                    slider_w = bw;
                    cairo_rectangle(cr, kx - 2, by - 4, 4, bh + 8);
                    col(cr, 0xffffff, 1);
                    cairo_fill(cr);
                }
                snprintf(b, sizeof b, "Windows  %.0f GB", (total - ysize) / GB);
                text(cr, b, FONT_B, bx + 10, by + bh / 2, 0xffffff, 0);
            }
            snprintf(b, sizeof b, "yadwOS  %.0f GB", ysize / GB);
            text(cr, b, FONT_B, bx + bw - 10, by + bh / 2, 0xffffff, 2);
            if (beside.ymax > beside.ymin)
                text(cr, "Drag the white line. The dark strip is what Windows already uses.", FONT_S, x + 18, by + bh + 18, TXT2, 0);
        }
    }
    y += ch + 12;
    /* erase */
    hov = hit(x, y, w, 70, H_HOW, 1);
    card(cr, x, y, w, 70, how == 1, hov);
    text(cr, "Erase the disk and install yadwOS", FONT_B, x + 18, y + 24, TXT, 0);
    text(cr, has_windows(d) ? "Windows and everything on this disk will be deleted." : "Everything on this disk will be deleted.",
         FONT_S, x + 18, y + 46, has_windows(d) || d->np ? 0xf08a90 : TXT2, 0);
}

static void field_box(cairo_t *cr, double x, double y, double w, const char *val, int i, const char *ph) {
    int hov = hit(x, y, w, 34, H_FIELD, i);
    rrect(cr, x, y, w, 34, 8);
    col(cr, 0x14171b, 1);
    cairo_fill_preserve(cr);
    col(cr, field == i ? ACCENT : hov ? 0x55606c : 0x3a424c, 1);
    cairo_set_line_width(cr, field == i ? 2 : 1);
    cairo_stroke(cr);
    int n = (int)strlen(val);
    if (!n && field != i) text(cr, ph, FONT, x + 12, y + 17, 0x6b7480, 0);
    for (int k = 0; k < n && k < 40; k++) {
        cairo_arc(cr, x + 16 + k * 12, y + 17, 3.6, 0, 2 * M_PI);
        col(cr, TXT, 1);
        cairo_fill(cr);
    }
    if (field == i && fmod(now_ms(), 1000) < 600) {
        cairo_rectangle(cr, x + 12 + (n < 40 ? n : 40) * 12, y + 9, 1.5, 16);
        col(cr, TXT, 1);
        cairo_fill(cr);
    }
    if (field == i) animating = 1;
}

static void s_account(cairo_t *cr, double x, double y, double w) {
    text(cr, "A password for the login screen", FONT_T, x, y + 12, TXT, 0);
    y += 44;
    char b[200];
    snprintf(b, sizeof b, "Your account %s comes along with its files. Choose the password you'll type when the computer starts. "
                          "Leave it empty to be logged in automatically, like now.", user);
    y += para(cr, b, x, y, w, TXT2) + 20;
    text(cr, "Password", FONT_B, x, y + 8, TXT, 0);
    field_box(cr, x, y + 20, w, pass1, 0, "No password");
    y += 70;
    text(cr, "Again", FONT_B, x, y + 8, TXT, 0);
    field_box(cr, x, y + 20, w, pass2, 1, "");
    y += 66;
    if (pass1[0] && strcmp(pass1, pass2)) text(cr, pass2[0] ? "The passwords don't match." : "Type it again to be sure.", FONT_S, x, y, pass2[0] ? 0xf08a90 : TXT2, 0);
}

static void s_summary(cairo_t *cr, double x, double y, double w) {
    Disk *d = &disks[dsel];
    char b[300], dn[160];
    text(cr, "Ready to install", FONT_T, x, y + 12, TXT, 0);
    y += 46;
    card(cr, x, y, w, 190, 0, 0);
    double ly = y + 22;
    text(cr, "Disk", FONT_S, x + 18, ly, TXT2, 0);
    text_w(cr, disk_name(d, dn, sizeof dn), FONT, x + 140, ly, TXT, 1, 0, (int)w - 160, 0);
    ly += 30;
    text(cr, "What happens", FONT_S, x + 18, ly, TXT2, 0);
    if (how == 1) snprintf(b, sizeof b, "Everything on the disk is erased; yadwOS gets all %.0f GB.", d->bytes / GB);
    else if (beside.shrink_idx >= 0 && ysize > beside.adj_size)
        snprintf(b, sizeof b, "Windows gets smaller: %.0f GB \xe2\x86\x92 %.0f GB. yadwOS gets %.0f GB.",
                 beside.ntfs_size / GB, (beside.ntfs_size - (ysize - beside.adj_size)) / GB, ysize / GB);
    else snprintf(b, sizeof b, "yadwOS goes in %.0f GB of free space. Nothing else changes.", ysize / GB);
    para(cr, b, x + 140, ly - 9, w - 160, TXT);
    ly += 40;
    text(cr, "Starting up", FONT_S, x + 18, ly, TXT2, 0);
    text(cr, how == 0 && has_windows(d) ? "yadwOS starts first; its boot menu has Boot Windows (press W)." : "yadwOS starts.", FONT, x + 140, ly, TXT, 0);
    ly += 30;
    text(cr, "Login", FONT_S, x + 18, ly, TXT2, 0);
    snprintf(b, sizeof b, "%s, %s", user, pass1[0] ? "with a password" : "automatically");
    text(cr, b, FONT, x + 140, ly, TXT, 0);
    disk_bar(cr, d, x + 18, y + 150, w - 36, 22, 1);
    y += 206;
    if (how == 1) {
        int hov = hit(x, y, w, 30, H_CONFIRM, 0);
        rrect(cr, x + 2, y + 6, 18, 18, 4);
        col(cr, confirm_erase ? RED : 0x3a424c, 1);
        cairo_fill(cr);
        if (confirm_erase) {
            cairo_move_to(cr, x + 6, y + 15); cairo_line_to(cr, x + 10, y + 19); cairo_line_to(cr, x + 17, y + 10);
            col(cr, 0xffffff, 1);
            cairo_set_line_width(cr, 2);
            cairo_stroke(cr);
        }
        text_w(cr, "I know everything on this disk will be deleted", FONT, x + 30, y + 15, TXT, hov ? 1 : 0.85, 0, 0, 0);
    } else if (beside.shrink_idx >= 0 && ysize > beside.adj_size)
        para(cr, "Making Windows smaller is safe when Windows was shut down normally, but have a backup of what matters.", x, y, w, TXT2);
}

static void s_install(cairo_t *cr, double x, double y, double w) {
    text(cr, step == S_DONE ? (err_msg[0] ? "The installation didn't finish" : "yadwOS is installed") : "Installing yadwOS...",
         FONT_T, x, y + 12, TXT, 0);
    y += 60;
    if (step == S_DONE && err_msg[0]) {
        y += para(cr, err_msg, x, y, w, 0xf08a90) + 12;
        para(cr, "Details are in /tmp/yadwos-install.log. You can go back and try again.", x, y, w, TXT2);
        return;
    }
    if (step == S_DONE) {
        draw_icon(cr, "yadwos", x, y, 64);
        para(cr, "Restart the computer and take out the USB stick or SD card when the screen goes dark. "
                 "yadwOS then starts from the disk.", x + 84, y + 6, w - 84, TXT);
        return;
    }
    approach(&prog_shown, prog, 120);
    rrect(cr, x, y, w, 10, 5);
    col(cr, 0x14171b, 1);
    cairo_fill(cr);
    if (prog_shown > 0.005) {
        rrect(cr, x, y, w * prog_shown, 10, 5);
        col(cr, ACCENT, 1);
        cairo_fill(cr);
    }
    text_w(cr, prog_text, FONT, x, y + 32, TXT2, 1, 0, (int)w, 0);
    para(cr, "Don't take out the stick and don't turn the computer off.", x, y + 60, w, TXT2);
    animating = 1;
}

static int can_next(void) {
    switch (step) {
    case S_DISK: return dsel >= 0;
    case S_TYPE: return how == 1 || beside.ok;
    case S_ACCOUNT: return !pass1[0] || !strcmp(pass1, pass2);
    case S_SUMMARY: return how == 0 || confirm_erase;
    default: return 1;
    }
}

static void paint(void) {
    nhits = 0;
    animating = 0;
    cairo_t *cr = cairo_create(backs);
    col(cr, BG, 1);
    cairo_paint(cr);
    cairo_rectangle(cr, 0, 0, SIDE, H);
    col(cr, SIDEBG, 1);
    cairo_fill(cr);
    text(cr, "Install yadwOS", FONT_T, 22, 32, TXT, 0);
    int cur = step > S_INSTALL ? S_INSTALL : step;
    double target = 70 + cur * 40;
    if (sel_y < 0) sel_y = target;
    approach(&sel_y, target, 45);
    rrect(cr, 12, sel_y, SIDE - 24, 34, 8);
    col(cr, ACCENT, 0.9);
    cairo_fill(cr);
    for (int i = 0; i < 6; i++) {
        double ry = 70 + i * 40;
        cairo_arc(cr, 32, ry + 17, 5, 0, 2 * M_PI);
        col(cr, i < cur || step == S_DONE ? 0x4ade80 : i == cur ? 0xffffff : 0x4a525c, 1);
        cairo_fill(cr);
        text(cr, STEPS[i], i == cur ? FONT_B : FONT, 48, ry + 17, i <= cur ? TXT : TXT2, 0);
    }
    approach(&step_t, 1, 70);
    double cx = SIDE + 36, cy = 30, cw = W - SIDE - 72;
    cairo_push_group(cr);
    cairo_translate(cr, (1 - step_t) * 16, 0);
    switch (step) {
    case S_INTRO: s_intro(cr, cx, cy, cw); break;
    case S_DISK: s_disk(cr, cx, cy, cw); break;
    case S_TYPE: s_type(cr, cx, cy, cw); break;
    case S_ACCOUNT: s_account(cr, cx, cy, cw); break;
    case S_SUMMARY: s_summary(cr, cx, cy, cw); break;
    default: s_install(cr, cx, cy, cw); break;
    }
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, step_t);
    /* the buttons at the bottom */
    double by = H - 56;
    if (step == S_DONE) {
        if (err_msg[0]) button(cr, W - 36 - 120, by, 120, "Back", CARD2, 1, H_BACK, 0);
        else button(cr, W - 36 - 120, by, 120, "Restart", ACCENT, 1, H_RESTART, 0);
        button(cr, W - 36 - 250, by, 120, "Quit", CARD2, 1, H_QUIT, 0);
    } else if (step != S_INSTALL) {
        const char *nl = step == S_SUMMARY ? "Install" : "Continue";
        unsigned nc = step == S_SUMMARY && how == 1 ? RED : ACCENT;
        button(cr, W - 36 - 120, by, 120, nl, nc, can_next(), H_NEXT, 0);
        if (step > S_INTRO) button(cr, W - 36 - 250, by, 120, "Back", CARD2, 1, H_BACK, 0);
    }
    cairo_destroy(cr);
    cairo_surface_flush(backs);
    XCopyArea(dpy, back, win, DefaultGC(dpy, scr), 0, 0, W, H, 0, 0);
    XFlush(dpy);
}

static void go(int s) { step = s; step_t = 0; }

static void start_install(void) {
    Disk *d = &disks[dsel];
    static char howarg[96];
    if (how == 1) snprintf(howarg, sizeof howarg, "erase");
    else if (beside.shrink_idx >= 0 && ysize > beside.adj_size + 1e6)
        snprintf(howarg, sizeof howarg, "shrink:%d:%.0f", beside.shrink_idx, beside.ntfs_size - (ysize - beside.adj_size));
    else snprintf(howarg, sizeof howarg, "free:%.0f", beside.adj_start + 1048576);
    char pw[160];
    snprintf(pw, sizeof pw, "%s\n", pass1);
    char *args[] = { (char *)"doas", (char *)"-n", (char *)BACKEND, (char *)"--install", d->name, howarg, user, NULL };
    prog = prog_shown = 0;
    snprintf(prog_text, sizeof prog_text, "Getting ready...");
    err_msg[0] = 0;
    go(S_INSTALL);
    if (start_backend(args, pw) < 0) { snprintf(err_msg, sizeof err_msg, "Couldn't start the installer."); go(S_DONE); }
    explicit_bzero(pw, sizeof pw);
}

static void start_list(void) {
    char *args[] = { (char *)"doas", (char *)"-n", (char *)BACKEND, (char *)"--list", NULL };
    list_state = 0;
    if (start_backend(args, NULL) < 0) { list_state = 2; snprintf(list_err, sizeof list_err, "Couldn't look at the disks."); }
}

/* what the backend printed: whole lines */
static void child_read(void) {
    if (child_out < 0) return;
    for (;;) {
        ssize_t r = read(child_out, obuf + olen, sizeof obuf - 1 - olen);
        if (r > 0) { olen += (size_t)r; obuf[olen] = 0; continue; }
        if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) {     /* it finished */
            close(child_out);
            child_out = -1;
            int st = 0;
            waitpid(child, &st, 0);
            child = -1;
            if (step == S_INSTALL) {
                if (!strstr(obuf, "\nOK") && strncmp(obuf, "OK", 2)) {
                    char *e = strstr(obuf, "E ");
                    while (e && e != obuf && e[-1] != '\n') e = strstr(e + 1, "E ");
                    snprintf(err_msg, sizeof err_msg, "%s", e ? e + 2 : "The installer stopped. If it asked for a password, "
                                                                        "your account isn't allowed to install (doas).");
                    err_msg[strcspn(err_msg, "\n")] = 0;
                }
                go(S_DONE);
            } else {
                if (strstr(obuf, "doas:") || (WIFEXITED(st) && WEXITSTATUS(st))) {
                    list_state = 2;
                    snprintf(list_err, sizeof list_err, "Your account isn't allowed to install yadwOS: run it as root, or add "
                                                        "you to the wheel group. (%.120s)", obuf);
                } else {
                    parse_list(obuf);
                    list_state = 1;
                    if (ndisks == 1) dsel = 0;
                }
            }
            return;
        }
        break;
    }
    if (step == S_INSTALL) {                         /* the newest "P <percent> <what>" */
        char *last = NULL;
        for (char *p = obuf; (p = strstr(p, "P ")); p += 2) if (p == obuf || p[-1] == '\n') last = p;
        if (last) {
            int pct = 0, off = 0;
            if (sscanf(last, "P %d %n", &pct, &off) >= 1) {
                prog = pct / 100.0;
                char *nl = strchr(last + off, '\n');
                size_t n = nl ? (size_t)(nl - last - off) : strlen(last + off);
                if (n >= sizeof prog_text) n = sizeof prog_text - 1;
                memcpy(prog_text, last + off, n);
                prog_text[n] = 0;
            }
        }
    }
}

static void activate(Hit *h) {
    switch (h->kind) {
    case H_NEXT:
        if (!can_next()) return;
        if (step == S_DISK) { plan_beside(&disks[dsel]); how = beside.ok ? 0 : 1; confirm_erase = 0; }
        if (step == S_SUMMARY) { start_install(); return; }
        go(step + 1);
        break;
    case H_BACK:
        if (step == S_DONE) { go(S_SUMMARY); start_list(); break; }
        if (step > S_INTRO) go(step - 1);
        break;
    case H_DISK: dsel = h->val; break;
    case H_HOW: how = h->val; confirm_erase = 0; break;
    case H_FIELD: field = h->val; break;
    case H_CONFIRM: confirm_erase = !confirm_erase; break;
    case H_RESTART: {
        char *a[] = { (char *)"doas", (char *)"-n", (char *)BACKEND, (char *)"--reboot", NULL };
        if (fork() == 0) { execvp("shutdown", (char *[]){ "shutdown", "-r", "now", NULL }); execvp(a[0], a); _exit(1); }
        break;
    }
    case H_QUIT: exit(0);
    }
}

static void slide(int x) {
    double total = beside.ntfs_size + beside.adj_size;
    double split = (x - slider_x) / slider_w;
    if (split < 0) split = 0;
    if (split > 1) split = 1;
    ysize = total * (1 - split);
    if (ysize < beside.ymin) ysize = beside.ymin;
    if (ysize > beside.ymax) ysize = beside.ymax;
}

static void key(XKeyEvent *e) {
    char buf[32];
    KeySym k;
    int n = XLookupString(e, buf, sizeof buf - 1, &k, NULL);
    if (step == S_ACCOUNT) {
        char *f = field ? pass2 : pass1;
        size_t len = strlen(f);
        if (k == XK_BackSpace) { if (len) f[len - 1] = 0; return; }
        if (k == XK_Tab) { field = !field; return; }
        if (k == XK_Return) { if (!field) field = 1; else if (can_next()) go(step + 1); return; }
        if (n > 0 && (unsigned char)buf[0] >= 32 && len + n < 120) { memcpy(f + len, buf, n); f[len + n] = 0; return; }
    }
    if (k == XK_Return && step != S_INSTALL && step != S_DONE && can_next()) {
        Hit h = { 0, 0, 0, 0, H_NEXT, 0 };
        activate(&h);
    }
    if (k == XK_Escape && step != S_INSTALL) exit(0);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    struct passwd *pw = getpwuid(getuid());
    snprintf(user, sizeof user, "%s", getenv("DOAS_USER") ? getenv("DOAS_USER") : pw ? pw->pw_name : "you");
    if (!(dpy = XOpenDisplay(NULL))) { fprintf(stderr, "yadw-installer: no X display\n"); return 1; }
    scr = DefaultScreen(dpy);
    XSetWindowAttributes wa = { 0 };
    wa.background_pixel = BG;
    wa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask;
    win = XCreateWindow(dpy, RootWindow(dpy, scr), 0, 0, W, H, 0, CopyFromParent, InputOutput, CopyFromParent,
                        CWBackPixel | CWEventMask, &wa);
    XClassHint ch = { (char *)"yadw-installer", (char *)"YadwosInstall" };
    XSetClassHint(dpy, win, &ch);
    XSizeHints *sh = XAllocSizeHints();
    sh->flags = PMinSize | PMaxSize;
    sh->min_width = sh->max_width = W;
    sh->min_height = sh->max_height = H;
    XSetWMNormalHints(dpy, win, sh);
    XFree(sh);
    XStoreName(dpy, win, "Install yadwOS");
    Atom netname = XInternAtom(dpy, "_NET_WM_NAME", False), utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    XChangeProperty(dpy, win, netname, utf8, 8, PropModeReplace, (const unsigned char *)"Install yadwOS", 14);
    a_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &a_delete, 1);
    back = XCreatePixmap(dpy, win, W, H, DefaultDepth(dpy, scr));
    backs = cairo_xlib_surface_create(dpy, back, DefaultVisual(dpy, scr), W, H);
    XMapWindow(dpy, win);
    start_list();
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
                if (sliding) slide(mx);
                dirty = 1;
                break;
            case LeaveNotify: mx = my = -1; dirty = 1; break;
            case ButtonPress:
                if (e.xbutton.button == Button1) {
                    pressed = hit_at(e.xbutton.x, e.xbutton.y);
                    if (pressed >= 0 && hits[pressed].kind == H_SLIDER) { sliding = 1; slide(e.xbutton.x); }
                }
                dirty = 1;
                break;
            case ButtonRelease:
                if (e.xbutton.button == Button1) {
                    int h = hit_at(e.xbutton.x, e.xbutton.y);
                    if (!sliding && h >= 0 && h == pressed) activate(&hits[h]);
                    sliding = 0;
                    pressed = -1;
                }
                dirty = 1;
                break;
            case KeyPress: key(&e.xkey); dirty = 1; break;
            case ClientMessage:
                if ((Atom)e.xclient.data.l[0] == a_delete && step != S_INSTALL) return 0;
                break;
            }
        }
        child_read();
        double now = now_ms();
        if (dirty || animating || child_out >= 0) {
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
        int mfd = fd;
        if (child_out >= 0) { FD_SET(child_out, &fds); if (child_out > mfd) mfd = child_out; }
        struct timeval tv = { 0, 16000 };
        if (!XPending(dpy)) select(mfd + 1, &fds, NULL, NULL, (animating || child_out >= 0) ? &tv : NULL);
        if (!animating && child_out < 0) last = now_ms();
    }
}
