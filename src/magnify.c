#include "magnify.h"
#include "tunables.h"
#include <math.h>

static double clamp(double v, double lo, double hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

struct mag_box mag_viewport(double zoom, double out_w, double out_h, double px, double py) {
    if (!(out_w > 0) || !(out_h > 0)) return (struct mag_box){ 0, 0, 0, 0 };
    if (!(zoom > 1) || !isfinite(zoom)) return (struct mag_box){ 0, 0, out_w, out_h };
    double w = out_w / zoom, h = out_h / zoom;
    px = isfinite(px) ? clamp(px, 0, out_w) : out_w / 2;
    py = isfinite(py) ? clamp(py, 0, out_h) : out_h / 2;
    /* The pointer keeps its relative place: at 40% across the screen it is at 40% across the part shown. */
    return (struct mag_box){ clamp(px * (1 - 1 / zoom), 0, out_w - w), clamp(py * (1 - 1 / zoom), 0, out_h - h), w, h };
}

double mag_step(double zoom, int direction, double step, double max) {
    if (!(step >= MAGNIFIER_STEP_MIN && step <= MAGNIFIER_STEP_MAX)) step = MAGNIFIER_STEP_DEFAULT;
    if (!(max >= MAGNIFIER_MAX_MIN && max <= MAGNIFIER_MAX_MAX)) max = MAGNIFIER_MAX_DEFAULT;
    if (!(zoom >= 1) || !isfinite(zoom)) zoom = 1;
    if (direction == 0) return 1;
    double z = clamp(zoom + (direction > 0 ? step : -step), 1, max);
    return z < 1 + 1e-6 ? 1 : z;
}
