/* Layout geometry shared by the tiling code. Pure functions, no Wayland. */
#ifndef LAYOUT_H
#define LAYOUT_H

#include <stdbool.h>

struct box { int x, y, w, h; };

#define MIN_SIZE 1

double clampd(double v, double lo, double hi);
bool box_contains(const struct box *b, int x, int y);

/* The index of the first of the `n` zones that holds (x, y), -1 for none. A zone with no width or height
 * is not set. */
int box_zone_at(const struct box *zones, int n, int x, int y);

/* Monocle: one slot for every window. */
struct box layout_monocle(struct box area, int gap);

/* After the boundary between two neighbors moved to `pos` (a coordinate along their axis), the new
 * shares of the pair: their sum stays the same. `top` and `bottom` are the outer edges of the pair. */
void layout_set_boundary(double *wa, double *wb, int top, int bottom, int pos);

/* Dragging the border of a floating window: the sides the pointer grabs (a mask), none when it is not on
 * the border. The border is `bw` wide inside the box and `out` wide outside it; near a corner (`corner`
 * from it) both sides are grabbed. */
enum { EDGE_L = 1, EDGE_R = 2, EDGE_T = 4, EDGE_B = 8 };
unsigned box_border_edges(const struct box *b, int bw, int out, int corner, int x, int y);

/* The box after the grabbed sides moved by (dx, dy) from `start`; never smaller than min_w x min_h, and the
 * opposite side stays where it was. */
struct box box_drag_edges(struct box start, unsigned edges, int dx, int dy, int min_w, int min_h);

/* Where a new floating window of w x h goes in `area`, among the `n` floating windows already there
 * (`others`, the most recently used first). The center if it is free; else beside, below, left of or
 * above one of them (`gap` apart) where nothing is covered; else a corner of the area; else, when that is not found within a bounded
 * search, `offset` right and down from the first, so the one behind still shows, back to the corner of
 * the area when that would leave it. Returns the box with its position set. */
struct box layout_place_floating(struct box area, int w, int h, const struct box *others, int n, int gap, int offset);

/* The box a floating window takes for a size preset of w x h pixels of the screen (`ratio`: only the
 * shape w:h, as large as fits), on an output of that `scale` whose free part is `area`. A size that does
 * not fit is made smaller with its shape kept (`shrunk`). A size worked out here has exactly the shape asked for, where that costs little. It keeps the center of `now` as far as the
 * area allows. The result is in layout coordinates, as `area` and `now` are. */
struct box layout_preset(struct box area, struct box now, int w, int h, bool ratio, double scale, bool *shrunk);

/* Where a dragged window goes relative to the one it is dropped on (see tree.h). */
enum drop_zone { DROP_SWAP, DROP_ABOVE, DROP_BELOW, DROP_COL_LEFT, DROP_COL_RIGHT };

#endif
