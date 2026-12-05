#ifndef PACLAND_TABLET_H
#define PACLAND_TABLET_H

/* What a graphics tablet needs that is not wlroots: the shape of its area, the curve of its pressure, and what
 * the pen's buttons mean to a client that has no tablet support. No wlroots here, so `make test` tries it alone. */

/* Where on a screen of box_w by box_h a point (x, y) of the tablet, each from 0 to 1, goes when only the part of the
 * tablet with the shape of the screen is used (the rest is left out, evenly on both sides): so that a circle drawn on
 * the tablet is a circle on the screen. x and y are changed in place; a NaN (an axis that did not move) stays. A size
 * of 0 or less leaves them as they are. The result is held between 0 and 1. */
void tablet_crop(double tablet_w, double tablet_h, double box_w, double box_h, double *x, double *y);

/* The pressure p (0 to 1) after a curve from -1 (softer) to 1 (firmer); 0 changes nothing. Always from 0 to 1. */
double tablet_pressure(double p, double curve);

/* What a pen button does for a client that cannot tell a pen from a mouse. */
enum pen_button { PEN_NONE, PEN_LEFT, PEN_MIDDLE, PEN_RIGHT };

/* none, left, middle or right: -1 for anything else. */
int tablet_parse_pen_button(const char *name);
/* The evdev button of a mouse that it stands for (BTN_LEFT ...), 0 for none. */
unsigned tablet_pen_button_code(int pen_button);

#endif
