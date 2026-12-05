#include "layout.h"
#include "tunables.h"

static int at_least(int v, int lo) { return v < lo ? lo : v; }

double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

bool box_contains(const struct box *b, int x, int y) {
    return x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h;
}

int box_zone_at(const struct box *zones, int n, int x, int y) {
    for (int i = 0; i < n; i++)
        if (zones[i].w > 0 && zones[i].h > 0 && box_contains(&zones[i], x, y)) return i;
    return -1;
}

struct box layout_monocle(struct box area, int gap) {
    return (struct box){ area.x + gap, area.y + gap, at_least(area.w - 2 * gap, MIN_SIZE), at_least(area.h - 2 * gap, MIN_SIZE) };
}

void layout_set_boundary(double *wa, double *wb, int top, int bottom, int pos) {
    double sum = *wa + *wb;
    if (bottom <= top || sum <= 0) return;
    double f = clampd((double)(pos - top) / (double)(bottom - top), 0.1, 0.9);
    *wa = sum * f;
    *wb = sum - *wa;
}

unsigned box_border_edges(const struct box *b, int bw, int out, int corner, int x, int y) {
    struct box outer = { b->x - out, b->y - out, b->w + 2 * out, b->h + 2 * out };
    struct box inner = { b->x + bw, b->y + bw, b->w - 2 * bw, b->h - 2 * bw };
    if (!box_contains(&outer, x, y) || (inner.w > 0 && inner.h > 0 && box_contains(&inner, x, y))) return 0;
    unsigned m = 0;
    if (x < b->x + bw) m |= EDGE_L;
    if (x >= b->x + b->w - bw) m |= EDGE_R;
    if (y < b->y + bw) m |= EDGE_T;
    if (y >= b->y + b->h - bw) m |= EDGE_B;
    if (m & (EDGE_L | EDGE_R)) {
        if (y < b->y + corner) m |= EDGE_T;
        else if (y >= b->y + b->h - corner) m |= EDGE_B;
    }
    if (m & (EDGE_T | EDGE_B)) {
        if (x < b->x + corner) m |= EDGE_L;
        else if (x >= b->x + b->w - corner) m |= EDGE_R;
    }
    return m;
}

struct box box_drag_edges(struct box s, unsigned edges, int dx, int dy, int min_w, int min_h) {
    struct box r = s;
    if (edges & EDGE_R) r.w = at_least(s.w + dx, min_w);
    if (edges & EDGE_L) { r.w = at_least(s.w - dx, min_w); r.x = s.x + s.w - r.w; }
    if (edges & EDGE_B) r.h = at_least(s.h + dy, min_h);
    if (edges & EDGE_T) { r.h = at_least(s.h - dy, min_h); r.y = s.y + s.h - r.h; }
    return r;
}

/* ---- placing a new floating window ---- */

#define PLACE_REFS 16          /* windows tried as the neighbor: the search stays a few thousand steps */

static bool box_overlap(struct box a, struct box b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static bool place_fits(struct box area, struct box c, const struct box *others, int n) {
    if (c.x < area.x || c.y < area.y || c.x + c.w > area.x + area.w || c.y + c.h > area.y + area.h) return false;
    for (int i = 0; i < n; i++) if (box_overlap(c, others[i])) return false;
    return true;
}

struct box layout_place_floating(struct box area, int w, int h, const struct box *others, int n, int gap, int offset) {
    struct box c = { area.x + (area.w - w) / 2, area.y + (area.h - h) / 2, w, h };
    if (n <= 0 || place_fits(area, c, others, n)) return c;
    for (int i = 0; i < n && i < PLACE_REFS; i++) {
        const struct box o = others[i];
        const struct box tries[4] = {
            { o.x + o.w + gap, o.y, w, h },                /* right of it */
            { o.x, o.y + o.h + gap, w, h },                /* below it */
            { o.x - w - gap, o.y, w, h },                  /* left of it */
            { o.x, o.y - h - gap, w, h },                  /* above it */
        };
        for (int k = 0; k < 4; k++) if (place_fits(area, tries[k], others, n)) return tries[k];
    }
    const struct box corners[4] = {
        { area.x, area.y, w, h }, { area.x + area.w - w, area.y, w, h },
        { area.x, area.y + area.h - h, w, h }, { area.x + area.w - w, area.y + area.h - h, w, h },
    };
    for (int k = 0; k < 4; k++) if (place_fits(area, corners[k], others, n)) return corners[k];
    c.x = others[0].x + offset;
    c.y = others[0].y + offset;
    if (c.x + w > area.x + area.w || c.y + h > area.y + area.h || c.x < area.x || c.y < area.y) {
        c.x = area.x;
        c.y = area.y;
    }
    return c;
}

/* The largest size of exactly the shape w:h that is no larger than w*fit x h*fit: whole multiples of the
 * ratio in its lowest terms. A shape with large terms (683:384) would lose too much that way: it is left
 * as it is, to be rounded. */
static void exact_shape(int w, int h, double fit, double *pw, double *ph) {
    int a = w, b = h;
    while (b) { int r = a % b; a = b; b = r; }
    int rw = w / a, rh = h / a;
    int k = (int)(w * fit / rw + 1e-9);
    if (k < 1 || k * rw < w * fit * PRESET_EXACT_MIN) return;
    *pw = k * rw;
    *ph = k * rh;
}

struct box layout_preset(struct box area, struct box now, int w, int h, bool ratio, double scale, bool *shrunk) {
    double bw = w / scale, bh = h / scale;
    double fit_w = area.w / bw, fit_h = area.h / bh, fit = fit_w < fit_h ? fit_w : fit_h;
    *shrunk = !ratio && fit < 1;
    if (ratio || fit < 1) {
        double pw = w * fit, ph = h * fit;                  /* in the screen's pixels */
        exact_shape(w, h, fit, &pw, &ph);
        bw = pw / scale;
        bh = ph / scale;
    }
    struct box b = { 0, 0, (int)(bw + .5), (int)(bh + .5) };
    if (b.w < MIN_SIZE) b.w = MIN_SIZE;
    if (b.h < MIN_SIZE) b.h = MIN_SIZE;
    b.x = (int)clampd(now.x + (now.w - b.w) / 2, area.x, area.x + area.w - b.w);
    b.y = (int)clampd(now.y + (now.h - b.h) / 2, area.y, area.y + area.h - b.h);
    return b;
}
