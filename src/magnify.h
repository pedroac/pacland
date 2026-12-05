#ifndef PACLAND_MAGNIFY_H
#define PACLAND_MAGNIFY_H
/* The geometry of the screen magnifier, with no wlroots in it so that it can be tested (output.c draws it).
 * The screen is shown zoomed, and the part shown follows the pointer in proportion: with the pointer at the left edge
 * the left edge of the screen is shown, at the right edge the right one, and in between the part moves smoothly. So
 * every point of the screen can be reached, the pointer is seen where it really is, and a click lands where it shows. */

struct mag_box {
    double x, y, w, h;
};

/* The part of an output of out_w by out_h pixels to show at `zoom`, with the pointer at px, py in the output's pixels.
 * A zoom of 1 or less (or anything that is not a number) shows it all. The box is always inside the output. */
struct mag_box mag_viewport(double zoom, double out_w, double out_h, double px, double py);

/* The zoom after a step: direction +1 in, -1 out, 0 back to 1. Never below 1 or above `max`; a step or a max that
 * makes no sense is replaced by the defaults of tunables.h. A result within a hair of 1 is 1. */
double mag_step(double zoom, int direction, double step, double max);

#endif
