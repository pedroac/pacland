#include "tablet.h"
#include <linux/input-event-codes.h>
#include <math.h>
#include <string.h>

static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

void tablet_crop(double tablet_w, double tablet_h, double box_w, double box_h, double *x, double *y) {
    if (!(tablet_w > 0 && tablet_h > 0 && box_w > 0 && box_h > 0)) return;
    double tablet_shape = tablet_w / tablet_h, box_shape = box_w / box_h;
    if (box_shape < tablet_shape) {          /* a narrower screen: the sides of the tablet are left out */
        double used = box_shape / tablet_shape;
        *x = clamp01((*x - (1 - used) / 2) / used);
    } else if (box_shape > tablet_shape) {   /* a wider one: the top and the bottom are left out */
        double used = tablet_shape / box_shape;
        *y = clamp01((*y - (1 - used) / 2) / used);
    }
    if (!isnan(*x)) *x = clamp01(*x);
    if (!isnan(*y)) *y = clamp01(*y);
}

double tablet_pressure(double p, double curve) {
    p = clamp01(p);
    if (!(curve >= -1 && curve <= 1)) curve = 0;   /* also for a NaN */
    if (curve == 0) return p;
    return clamp01(pow(p, pow(2.0, 1.5 * curve)));   /* softer: an exponent below 1 lifts a light touch */
}

int tablet_parse_pen_button(const char *name) {
    if (!strcmp(name, "none")) return PEN_NONE;
    if (!strcmp(name, "left")) return PEN_LEFT;
    if (!strcmp(name, "middle")) return PEN_MIDDLE;
    if (!strcmp(name, "right")) return PEN_RIGHT;
    return -1;
}

unsigned tablet_pen_button_code(int b) {
    switch (b) {
    case PEN_LEFT: return BTN_LEFT;
    case PEN_MIDDLE: return BTN_MIDDLE;
    case PEN_RIGHT: return BTN_RIGHT;
    default: return 0;
    }
}
