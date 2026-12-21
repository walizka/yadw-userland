/* The yadwOS wallpapers, shared by yadwde (the desktop) and yadw-settings (previews).
 * Each is drawn by code at any size: a sky, a sun or moon glow, then five ridges from far to near. */
#ifndef YADW_WALLPAPER_H
#define YADW_WALLPAPER_H
#include <cairo.h>
#include <math.h>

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

static void wall_draw(cairo_t *cr, int sw, int sh, int style) {
    style = ((style % NWALL) + NWALL) % NWALL;
    const Wall *w = &WALL[style];
    cairo_save(cr);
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
    cairo_restore(cr);
}

#endif
