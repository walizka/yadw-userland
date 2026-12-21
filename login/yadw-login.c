/* yadw-login: the yadwOS login screen.
 *
 * Runs as root from /usr/local/etc/rc.d/yadw_login. It starts the X server on vt9, shows the login screen
 * (clock, the users of this computer, a password field, Restart and Shut Down), checks the password
 * through PAM (/etc/pam.d/yadw-login), then starts the user's session (~/.xinitrc, or yadwde) as that user.
 * When the session ends (Log Out), it stops the X server and shows the login screen again on a fresh one.
 *
 *   yadw-login [-a USER]      -a: log USER in without asking, once, when the computer starts
 *   yadw-login -t             test: show the login screen on $DISPLAY, print who logged in, exit
 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <pango/pangocairo.h>
#include <security/pam_appl.h>
#include <sys/types.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <login_cap.h>
#include <math.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../common/wallpaper.h"

#define DISP    ":0"
#define AUTH    "/var/run/yadw-login.auth"
#define XORG    "/usr/local/bin/Xorg"
#define XAUTH   "/usr/local/bin/xauth"
#define FONT    "Noto Sans"
#define MAXU    8

extern char **environ;

static char cookie[33];
static pid_t xpid;
static volatile sig_atomic_t quitting;

/* ---------------------------------------------------------------- helpers */
static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static int run_wait(char *const argv[]) {
    pid_t p = fork();
    if (p == 0) {
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        execv(argv[0], argv);
        _exit(127);
    }
    int st = 1;
    if (p > 0) while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

/* ---------------------------------------------------------------- the X server */
static void stop_x(void) {
    if (xpid <= 0) return;
    kill(xpid, SIGTERM);
    for (int i = 0; i < 50; i++) {
        if (waitpid(xpid, NULL, WNOHANG) == xpid) { xpid = 0; return; }
        usleep(100000);
    }
    kill(xpid, SIGKILL);
    waitpid(xpid, NULL, 0);
    xpid = 0;
}

static Display *start_x(void) {
    unsigned char r[16];
    arc4random_buf(r, sizeof r);
    for (int i = 0; i < 16; i++) snprintf(cookie + 2 * i, 3, "%02x", r[i]);
    unlink(AUTH);
    int fd = open(AUTH, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (fd >= 0) close(fd);
    char *xa[] = { XAUTH, "-q", "-f", AUTH, "add", DISP, ".", cookie, NULL };
    run_wait(xa);
    setenv("DISPLAY", DISP, 1);
    setenv("XAUTHORITY", AUTH, 1);
    xpid = fork();
    if (xpid == 0) {
        setsid();
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        signal(SIGTERM, SIG_DFL);
        execl(XORG, "Xorg", DISP, "vt9", "-nolisten", "tcp", "-auth", AUTH, "-background", "none", (char *)NULL);
        _exit(127);
    }
    for (int i = 0; i < 150 && !quitting; i++) {          /* up to 15 s for the server to come up */
        usleep(100000);
        if (waitpid(xpid, NULL, WNOHANG) == xpid) { xpid = 0; return NULL; }
        Display *d = XOpenDisplay(DISP);
        if (d) return d;
    }
    stop_x();
    return NULL;
}

/* ---------------------------------------------------------------- users */
typedef struct {
    char name[64], full[128], home[256];
    uid_t uid;
    int wall;
} User;
static User users[MAXU];
static int nusers;

static int user_wallpaper(const char *home) {
    char p[512], line[128];
    snprintf(p, sizeof p, "%s/.config/yadwde/settings", home);
    FILE *f = fopen(p, "r");
    int w = 0;
    while (f && fgets(line, sizeof line, f)) if (!strncmp(line, "wallpaper=", 10)) w = atoi(line + 10);
    if (f) fclose(f);
    return w >= 0 && w < NWALL ? w : 0;
}

static void load_users(void) {
    nusers = 0;
    struct passwd *pw;
    setpwent();
    while ((pw = getpwent()) && nusers < MAXU) {
        if (pw->pw_uid < 1000 || pw->pw_uid >= 65534) continue;
        if (strstr(pw->pw_shell, "nologin") || !strcmp(pw->pw_shell, "/usr/bin/false")) continue;
        User *u = &users[nusers++];
        snprintf(u->name, sizeof u->name, "%s", pw->pw_name);
        snprintf(u->full, sizeof u->full, "%.*s", (int)strcspn(pw->pw_gecos, ","), pw->pw_gecos);
        char *amp = strchr(u->full, '&');
        if (amp) {
            char rest[128];
            snprintf(rest, sizeof rest, "%s", amp + 1);
            snprintf(amp, sizeof u->full - (size_t)(amp - u->full), "%c%s%s", toupper((unsigned char)pw->pw_name[0]), pw->pw_name + 1, rest);
        }
        if (!u->full[0]) snprintf(u->full, sizeof u->full, "%s", pw->pw_name);
        snprintf(u->home, sizeof u->home, "%s", pw->pw_dir);
        u->uid = pw->pw_uid;
        u->wall = user_wallpaper(pw->pw_dir);
    }
    endpwent();
}

/* ---------------------------------------------------------------- PAM */
static const char *conv_user, *conv_pass;
static char pam_info[160];

static int conv(int n, const struct pam_message **msg, struct pam_response **resp, void *data) {
    (void)data;
    struct pam_response *r = calloc((size_t)n, sizeof *r);
    if (!r) return PAM_BUF_ERR;
    for (int i = 0; i < n; i++) {
        switch (msg[i]->msg_style) {
        case PAM_PROMPT_ECHO_OFF: r[i].resp = strdup(conv_pass ? conv_pass : ""); break;
        case PAM_PROMPT_ECHO_ON: r[i].resp = strdup(conv_user ? conv_user : ""); break;
        case PAM_ERROR_MSG: case PAM_TEXT_INFO: snprintf(pam_info, sizeof pam_info, "%s", msg[i]->msg); break;
        }
    }
    *resp = r;
    return PAM_SUCCESS;
}

/* checks the password; on success returns an open PAM handle for the session, else NULL with why in err */
static pam_handle_t *authenticate(const char *user, const char *pass, char *err, size_t errn) {
    static struct pam_conv pc = { conv, NULL };
    pam_handle_t *ph = NULL;
    conv_user = user;
    conv_pass = pass;
    pam_info[0] = 0;
    int r = pam_start("yadw-login", user, &pc, &ph);
    if (r == PAM_SUCCESS) r = pam_set_item(ph, PAM_TTY, DISP);
    if (r == PAM_SUCCESS) r = pam_authenticate(ph, 0);
    if (r == PAM_SUCCESS) {
        r = pam_acct_mgmt(ph, 0);
        if (r == PAM_NEW_AUTHTOK_REQD) {
            snprintf(err, errn, "Your password has expired: change it on the text console (Ctrl+Alt+F1)");
            pam_end(ph, r);
            conv_pass = NULL;
            return NULL;
        }
    }
    conv_pass = NULL;
    if (r != PAM_SUCCESS) {
        snprintf(err, errn, "%s", r == PAM_AUTH_ERR || r == PAM_USER_UNKNOWN ? "Wrong password" :
                 pam_info[0] ? pam_info : pam_strerror(ph, r));
        if (ph) pam_end(ph, r);
        return NULL;
    }
    return ph;
}

/* ---------------------------------------------------------------- the session */
static void run_session(const char *user, pam_handle_t *ph) {
    struct passwd *pw = getpwnam(user);
    if (!pw) return;
    char home[256], path[512];
    snprintf(home, sizeof home, "%s", pw->pw_dir);
    int own_pam = 0;
    if (!ph) {                                          /* automatic login: a PAM session without a password */
        static struct pam_conv pc = { conv, NULL };
        if (pam_start("yadw-login", user, &pc, &ph) != PAM_SUCCESS) ph = NULL;
        if (ph) pam_set_item(ph, PAM_TTY, DISP);
        own_pam = 1;
    }
    (void)own_pam;
    if (ph) {
        pam_setcred(ph, PAM_ESTABLISH_CRED);
        pam_open_session(ph, 0);
    }
    pid_t p = fork();
    if (p == 0) {
        setsid();
        signal(SIGTERM, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        signal(SIGPIPE, SIG_DFL);
        static char *empty[] = { NULL };
        char **penv = ph ? pam_getenvlist(ph) : NULL;
        environ = empty;
        setenv("HOME", home, 1);
        setenv("USER", pw->pw_name, 1);
        setenv("LOGNAME", pw->pw_name, 1);
        setenv("SHELL", pw->pw_shell, 1);
        setenv("DISPLAY", DISP, 1);
        setenv("PATH", "/sbin:/bin:/usr/sbin:/usr/bin:/usr/local/sbin:/usr/local/bin", 1);
        snprintf(path, sizeof path, "%s/.Xauthority", home);
        setenv("XAUTHORITY", path, 1);
        for (char **e = penv; e && *e; e++) putenv(*e);
        login_cap_t *lc = login_getpwclass(pw);
        if (setusercontext(lc, pw, pw->pw_uid, LOGIN_SETALL) != 0) _exit(1);
        login_close(lc);
        if (chdir(home) != 0) chdir("/");
        char *xa[] = { XAUTH, "-q", "-f", path, "add", DISP, ".", cookie, NULL };
        run_wait(xa);
        snprintf(path, sizeof path, "%s/.xsession-errors", home);
        int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0600);
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) dup2(nul, 0);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); }
        snprintf(path, sizeof path, "%s/.xinitrc", home);
        if (access(path, R_OK) == 0) execl("/bin/sh", "sh", path, (char *)NULL);
        execlp("yadwde", "yadwde", (char *)NULL);
        _exit(127);
    }
    if (p > 0) while (waitpid(p, NULL, 0) < 0 && errno == EINTR && !quitting) {}
    if (ph) {
        pam_close_session(ph, 0);
        pam_setcred(ph, PAM_DELETE_CRED);
        pam_end(ph, PAM_SUCCESS);
    }
}

/* ---------------------------------------------------------------- drawing */
static Display *dpy;
static int scr, W, H;
static Window win;
static Pixmap back;
static cairo_surface_t *backs, *wallsurf;
static int wall_of = -1;

static void col(cairo_t *cr, unsigned c, double a) {
    cairo_set_source_rgba(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0, a);
}

static void rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

/* align: 0 left, 1 centre, 2 right; y is the middle of the line */
static double text(cairo_t *cr, const char *s, const char *font, double x, double y, unsigned c, double a, int align) {
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string(font);
    pango_layout_set_font_description(l, fd);
    pango_layout_set_text(l, s, -1);
    int tw, th;
    pango_layout_get_pixel_size(l, &tw, &th);
    cairo_move_to(cr, align == 1 ? x - tw / 2.0 : align == 2 ? x - tw : x, y - th / 2.0);
    col(cr, c, a);
    pango_cairo_show_layout(cr, l);
    cairo_new_path(cr);
    pango_font_description_free(fd);
    g_object_unref(l);
    return tw;
}

static void make_wall(int style) {
    if (wallsurf && wall_of == style) return;
    if (wallsurf) cairo_surface_destroy(wallsurf);
    wallsurf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    cairo_t *cr = cairo_create(wallsurf);
    wall_draw(cr, W, H, style);
    /* a soft darkening so the text stands out */
    cairo_pattern_t *g = cairo_pattern_create_linear(0, 0, 0, H);
    cairo_pattern_add_color_stop_rgba(g, 0, 0, 0, 0, 0.30);
    cairo_pattern_add_color_stop_rgba(g, 0.5, 0, 0, 0, 0.18);
    cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, 0.40);
    cairo_set_source(cr, g);
    cairo_paint(cr);
    cairo_pattern_destroy(g);
    cairo_destroy(cr);
    wall_of = style;
}

/* ---------------------------------------------------------------- the login screen */
enum { B_NONE, B_GO, B_USER, B_RESTART, B_SHUTDOWN };
typedef struct { double x, y, w, h; int kind, val; } Btn;
static Btn btns[32];
static int nbtn, mx = -1, my = -1;

static int add_btn(double x, double y, double w, double h, int kind, int val) {
    if (nbtn < 32) btns[nbtn++] = (Btn){ x, y, w, h, kind, val };
    return mx >= x && mx < x + w && my >= y && my < y + h;
}

static int sel;                     /* the chosen user */
static char *pass;                  /* locked in memory, wiped after use */
static int plen;
static char err[160];
static double shake_t0 = -1e9, err_t0 = -1e9, open_t0, sel_t0 = -1e9, caret_t0;
static int busy;

static void avatar(cairo_t *cr, const User *u, double cx, double cy, double r, double a) {
    static const unsigned AV[] = { 0x1f9ed1, 0x8a5cf0, 0xe0607e, 0x2fb67c, 0xf29b38, 0x3f6fe0 };
    unsigned c = AV[u->uid % 6];
    cairo_arc(cr, cx, cy, r, 0, 2 * M_PI);
    cairo_pattern_t *g = cairo_pattern_create_linear(0, cy - r, 0, cy + r);
    cairo_pattern_add_color_stop_rgba(g, 0, (((c >> 16) & 255) + 40) / 295.0, (((c >> 8) & 255) + 40) / 295.0, ((c & 255) + 40) / 295.0, a);
    cairo_pattern_add_color_stop_rgba(g, 1, ((c >> 16) & 255) / 255.0 * 0.8, ((c >> 8) & 255) / 255.0 * 0.8, (c & 255) / 255.0 * 0.8, a);
    cairo_set_source(cr, g);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(g);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.35 * a);
    cairo_set_line_width(cr, 2);
    cairo_stroke(cr);
    char init[8];
    snprintf(init, sizeof init, "%c", toupper((unsigned char)u->full[0]));
    char font[48];
    snprintf(font, sizeof font, FONT " Bold %d", (int)(r * 0.62));
    text(cr, init, font, cx, cy, 0xffffff, a, 1);
}

/* the power buttons' glyphs */
static void power_glyph(cairo_t *cr, double cx, double cy, int restart, double a) {
    cairo_set_line_width(cr, 2.4);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_source_rgba(cr, 1, 1, 1, a);
    cairo_new_path(cr);
    if (restart) {
        cairo_arc(cr, cx, cy, 8, -M_PI * 0.35, M_PI * 1.45);
        cairo_stroke(cr);
        double ex = cx + 8 * cos(-M_PI * 0.35), ey = cy + 8 * sin(-M_PI * 0.35);
        cairo_move_to(cr, ex - 5, ey - 2);
        cairo_line_to(cr, ex + 1, ey);
        cairo_line_to(cr, ex - 1, ey + 6);
        cairo_stroke(cr);
    } else {
        cairo_arc(cr, cx, cy, 8, -M_PI * 0.3, M_PI * 1.3);
        cairo_stroke(cr);
        cairo_move_to(cr, cx, cy - 11);
        cairo_line_to(cr, cx, cy - 1);
        cairo_stroke(cr);
    }
}

static void paint(void) {
    double t = now_ms();
    nbtn = 0;
    User *u = &users[sel];
    make_wall(u->wall);
    cairo_t *cr = cairo_create(backs);
    cairo_set_source_surface(cr, wallsurf, 0, 0);
    cairo_paint(cr);
    double open = fmin(1, (t - open_t0) / 600), ease = 1 - pow(1 - open, 3);

    /* the clock */
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char hm[16], date[64];
    strftime(hm, sizeof hm, "%H:%M", &tm);
    strftime(date, sizeof date, "%A, %d %B", &tm);
    double fs = H / 9.0;
    char font[48];
    snprintf(font, sizeof font, FONT " Light %d", (int)(fs * 0.75));
    double cy0 = H * 0.17 - (1 - ease) * 20;
    text(cr, date, FONT " Medium 15", W / 2.0, cy0 - fs * 0.62, 0xffffff, 0.85 * ease, 1);
    text(cr, hm, font, W / 2.0, cy0 + fs * 0.12, 0xffffff, 0.95 * ease, 1);

    /* the chosen user, the password field */
    double sa = fmin(1, (t - sel_t0) / 300);
    double shake = 0, st = (t - shake_t0) / 450;
    if (st >= 0 && st < 1) shake = sin(st * M_PI * 6) * 14 * (1 - st);
    double ax = W / 2.0, ay = H * 0.52 + (1 - ease) * 30;
    double r = fmin(60, H / 12.0);
    avatar(cr, u, ax, ay - r * 0.9, r, ease * (0.6 + 0.4 * sa));
    text(cr, u->full, FONT " SemiBold 17", ax, ay + r * 0.5, 0xffffff, ease, 1);
    double fw = 280, fh = 40, fx = ax - fw / 2 + shake, fy = ay + r * 0.5 + 30;
    rrect(cr, fx, fy, fw, fh, fh / 2);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.20 * ease);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.30 * ease);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    if (busy) {
        for (int i = 0; i < 3; i++) {
            double ph = fmod(t / 600 + i / 3.0, 1);
            cairo_arc(cr, ax - 16 + i * 16, fy + fh / 2, 4, 0, 2 * M_PI);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.4 + 0.6 * sin(ph * M_PI));
            cairo_fill(cr);
        }
    } else if (plen == 0) {
        text(cr, "Enter Password", FONT " 11", fx + 20, fy + fh / 2, 0xffffff, 0.55 * ease, 0);
    } else {
        int n = plen > 22 ? 22 : plen;
        for (int i = 0; i < n; i++) {
            cairo_arc(cr, fx + 22 + i * 11, fy + fh / 2, 3.6, 0, 2 * M_PI);
            cairo_set_source_rgba(cr, 1, 1, 1, ease);
            cairo_fill(cr);
        }
    }
    if (!busy && fmod(t - caret_t0, 1060) < 530) {             /* the caret */
        double cx = plen ? fx + 22 + (plen > 22 ? 22 : plen) * 11 - 2 : fx + 18;
        cairo_rectangle(cr, cx, fy + 11, 1.6, fh - 22);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.9 * ease);
        cairo_fill(cr);
    }
    /* the arrow button */
    double bx = fx + fw - fh / 2, by = fy + fh / 2;
    int hov = add_btn(fx + fw - fh, fy, fh, fh, B_GO, 0);
    cairo_arc(cr, bx, by, 14, 0, 2 * M_PI);
    cairo_set_source_rgba(cr, 1, 1, 1, (plen ? (hov ? 0.55 : 0.4) : 0.15) * ease);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, ease);
    cairo_set_line_width(cr, 2.2);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_move_to(cr, bx - 6, by);
    cairo_line_to(cr, bx + 6, by);
    cairo_move_to(cr, bx + 1, by - 5);
    cairo_line_to(cr, bx + 6, by);
    cairo_line_to(cr, bx + 1, by + 5);
    cairo_stroke(cr);
    /* the error, or a hint */
    double ea = t - err_t0 < 4000 && err[0] ? fmin(1, (4000 - (t - err_t0)) / 400) : 0;
    if (ea > 0) text(cr, err, FONT " 11", ax, fy + fh + 24, 0xffd0d0, ea * ease, 1);
    else text(cr, "Press Enter to log in", FONT " 10", ax, fy + fh + 24, 0xffffff, 0.45 * ease, 1);

    /* the other users */
    if (nusers > 1) {
        double ur = 26, gap = 92, ux0 = W / 2.0 - (nusers - 1) * gap / 2, uy = H - 120;
        for (int i = 0; i < nusers; i++) {
            double ux = ux0 + i * gap;
            int h = add_btn(ux - 40, uy - ur - 4, 80, ur * 2 + 32, B_USER, i);
            double a = i == sel ? 1 : h ? 0.85 : 0.6;
            avatar(cr, &users[i], ux, uy, ur, a * ease);
            text(cr, users[i].full, FONT " 10", ux, uy + ur + 14, 0xffffff, a * ease, 1);
        }
    }

    /* Restart, Shut Down, the computer's name */
    for (int i = 0; i < 2; i++) {
        double px = W - 120 + i * 64, py = H - 60;
        int h = add_btn(px - 24, py - 24, 48, 64, i ? B_SHUTDOWN : B_RESTART, 0);
        cairo_arc(cr, px, py, 20, 0, 2 * M_PI);
        cairo_set_source_rgba(cr, 1, 1, 1, (h ? 0.28 : 0.14) * ease);
        cairo_fill(cr);
        power_glyph(cr, px, py, !i, ease);
        if (h) text(cr, i ? "Shut Down" : "Restart", FONT " 10", px, py + 34, 0xffffff, 0.9 * ease, 1);
    }
    char host[64] = "yadwOS";
    gethostname(host, sizeof host);
    text(cr, "yadwOS", FONT " Bold 11", 28, H - 60, 0xffffff, 0.85 * ease, 0);
    if (strcasecmp(host, "yadwos")) text(cr, host, FONT " Medium 11", 28, H - 40, 0xffffff, 0.6 * ease, 0);

    if (open < 1) {                                       /* fades in from black */
        cairo_set_source_rgba(cr, 0, 0, 0, 1 - ease);
        cairo_paint(cr);
    }
    cairo_destroy(cr);
    cairo_surface_flush(backs);
    XCopyArea(dpy, back, win, DefaultGC(dpy, scr), 0, 0, (unsigned)W, (unsigned)H, 0, 0);
    XFlush(dpy);
}

static void fade_out(void) {
    cairo_t *cr = cairo_create(backs);
    for (int i = 1; i <= 12; i++) {
        cairo_set_source_rgba(cr, 0, 0, 0, 0.25);
        cairo_paint(cr);
        cairo_surface_flush(backs);
        XCopyArea(dpy, back, win, DefaultGC(dpy, scr), 0, 0, (unsigned)W, (unsigned)H, 0, 0);
        XSync(dpy, False);
        usleep(16000);
    }
    cairo_destroy(cr);
}

static void wipe(void) {
    explicit_bzero(pass, 256);
    plen = 0;
}

static void power(int restart) {
    wipe();
    fade_out();
    stop_x();
    execl("/sbin/shutdown", "shutdown", restart ? "-r" : "-p", "now", (char *)NULL);
    _exit(1);
}

/* shows the login screen until someone logs in; returns their PAM handle and name */
static pam_handle_t *greet(char *who, size_t whon) {
    scr = DefaultScreen(dpy);
    W = DisplayWidth(dpy, scr);
    H = DisplayHeight(dpy, scr);
    Window root = RootWindow(dpy, scr);
    XSetWindowAttributes wa = { 0 };
    wa.override_redirect = True;
    wa.background_pixel = BlackPixel(dpy, scr);
    wa.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    win = XCreateWindow(dpy, root, 0, 0, (unsigned)W, (unsigned)H, 0, CopyFromParent, InputOutput, CopyFromParent,
                        CWOverrideRedirect | CWBackPixel | CWEventMask, &wa);
    XDefineCursor(dpy, win, XCreateFontCursor(dpy, XC_left_ptr));
    XDefineCursor(dpy, root, XCreateFontCursor(dpy, XC_left_ptr));
    XMapRaised(dpy, win);
    back = XCreatePixmap(dpy, win, (unsigned)W, (unsigned)H, (unsigned)DefaultDepth(dpy, scr));
    backs = cairo_xlib_surface_create(dpy, back, DefaultVisual(dpy, scr), W, H);
    for (int i = 0; i < 50; i++) {
        if (XGrabKeyboard(dpy, win, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess) break;
        usleep(50000);
    }
    XSetInputFocus(dpy, win, RevertToParent, CurrentTime);
    open_t0 = caret_t0 = now_ms();
    plen = 0;
    err[0] = 0;
    pam_handle_t *ph = NULL;
    int pressed = -1, fd = ConnectionNumber(dpy);
    while (!ph && !quitting) {
        paint();
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            if (e.type == MotionNotify) { mx = e.xmotion.x; my = e.xmotion.y; }
            else if (e.type == ButtonPress && e.xbutton.button == Button1) {
                pressed = -1;
                for (int i = 0; i < nbtn; i++)
                    if (e.xbutton.x >= btns[i].x && e.xbutton.x < btns[i].x + btns[i].w &&
                        e.xbutton.y >= btns[i].y && e.xbutton.y < btns[i].y + btns[i].h) pressed = i;
            } else if (e.type == ButtonRelease && e.xbutton.button == Button1 && pressed >= 0) {
                Btn b = btns[pressed];
                pressed = -1;
                if (!(e.xbutton.x >= b.x && e.xbutton.x < b.x + b.w && e.xbutton.y >= b.y && e.xbutton.y < b.y + b.h)) continue;
                if (b.kind == B_USER && b.val != sel) { sel = b.val; sel_t0 = now_ms(); wipe(); err[0] = 0; }
                else if (b.kind == B_RESTART) power(1);
                else if (b.kind == B_SHUTDOWN) power(0);
                else if (b.kind == B_GO) goto check;
            } else if (e.type == KeyPress) {
                char buf[32];
                KeySym k;
                int n = XLookupString(&e.xkey, buf, sizeof buf, &k, NULL);
                caret_t0 = now_ms();
                if (k == XK_Return || k == XK_KP_Enter) goto check;   /* an account without a password: Enter alone */
                else if (k == XK_BackSpace) { if (plen) pass[--plen] = 0; }
                else if (k == XK_Escape || ((e.xkey.state & ControlMask) && k == XK_u)) wipe();
                else if (k == XK_Left && nusers > 1) { sel = (sel + nusers - 1) % nusers; sel_t0 = now_ms(); wipe(); err[0] = 0; }
                else if (k == XK_Right && nusers > 1) { sel = (sel + 1) % nusers; sel_t0 = now_ms(); wipe(); err[0] = 0; }
                else if (n > 0 && !(e.xkey.state & ControlMask))
                    for (int i = 0; i < n; i++)
                        if ((unsigned char)buf[i] >= 32 && buf[i] != 127 && plen < 255) { pass[plen++] = buf[i]; pass[plen] = 0; }
                explicit_bzero(buf, sizeof buf);
            }
            continue;
        check:
            busy = 1;
            paint();
            XSync(dpy, False);
            pass[plen] = 0;
            ph = authenticate(users[sel].name, pass, err, sizeof err);
            wipe();
            busy = 0;
            if (!ph) { shake_t0 = err_t0 = now_ms(); }
            else { snprintf(who, whon, "%s", users[sel].name); break; }
        }
        if (ph) break;
        fd_set fs;
        FD_ZERO(&fs);
        FD_SET(fd, &fs);
        struct timeval tv = { 0, 16000 };
        select(fd + 1, &fs, NULL, NULL, &tv);
    }
    if (ph) fade_out();
    XUngrabKeyboard(dpy, CurrentTime);
    cairo_surface_destroy(backs);
    XFreePixmap(dpy, back);
    XDestroyWindow(dpy, win);
    XSync(dpy, False);
    return ph;
}

static void on_term(int s) { (void)s; quitting = 1; }

int main(int argc, char **argv) {
    const char *autologin = NULL;
    int c;
    int test = 0;
    while ((c = getopt(argc, argv, "a:t")) != -1) {
        if (c == 'a') autologin = optarg;
        if (c == 't') test = 1;
    }
    if (!test && getuid() != 0) { fprintf(stderr, "yadw-login: run as root (service yadw_login start)\n"); return 1; }
    struct sigaction sa = { 0 };
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    pass = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (pass == MAP_FAILED) return 1;
    mlock(pass, 4096);
    if (test) {
        if (!(dpy = XOpenDisplay(NULL))) return 1;
        load_users();
        if (!nusers) return 1;
        char who[64] = "";
        pam_handle_t *ph = greet(who, sizeof who);
        printf("logged in: %s\n", who);
        if (ph) pam_end(ph, PAM_SUCCESS);
        return 0;
    }
    int fails = 0;
    while (!quitting) {
        dpy = start_x();
        if (!dpy) {                                       /* no X server: let the text console take over */
            if (++fails >= 5) { fprintf(stderr, "yadw-login: the X server won't start, giving up\n"); return 1; }
            sleep(2);
            continue;
        }
        fails = 0;
        char who[64] = "";
        pam_handle_t *ph = NULL;
        if (autologin && getpwnam(autologin)) {
            snprintf(who, sizeof who, "%s", autologin);
            autologin = NULL;                             /* only once: after Log Out the login screen shows */
        } else {
            autologin = NULL;
            load_users();
            if (!nusers) { fprintf(stderr, "yadw-login: no users to log in\n"); stop_x(); return 1; }
            if (sel >= nusers) sel = 0;
            ph = greet(who, sizeof who);
        }
        XCloseDisplay(dpy);
        dpy = NULL;
        if (who[0] && !quitting) run_session(who, ph);
        stop_x();
    }
    stop_x();
    return 0;
}
