/* The tree layout: windows in nested rows and columns. Pure functions, no Wayland. */
#ifndef TREE_H
#define TREE_H

#include <stdbool.h>

#include "layout.h"

enum taxis { TAXIS_COLS, TAXIS_ROWS };      /* COLS: children side by side; ROWS: one above the other */

/* A leaf holds a window (p). A split holds two or more children whose weights `w` sum to 1. A tree
 * kept through the functions below never has a split with one child, nor a split directly inside a
 * split of the same axis. */
struct tnode {
    struct tnode *parent;
    void *p;
    bool leaf;
    enum taxis axis;
    struct tnode **kid;
    int n, cap;
    double w;                               /* share of the parent's extent along its axis */
};

struct tnode *tree_add(struct tnode *root, void *p);            /* the new window goes last in the root */
/* The new window splits the window with the largest area in half, along that window's longer side,
 * so the pieces stay close to squares; every other window keeps its size. */
struct tnode *tree_add_best(struct tnode *root, void *p, struct box area, int gap);
struct tnode *tree_remove(struct tnode *root, void *p);         /* its space goes to its neighbors */
void tree_free(struct tnode *root);
struct tnode *tree_find(const struct tnode *root, const void *p);
int tree_count(const struct tnode *root);
/* The windows in layout order (left to right, top to bottom); returns how many were stored. */
int tree_leaves(const struct tnode *root, void **out, int max);
bool tree_contains(const struct tnode *root, const struct tnode *node);
void tree_swap(struct tnode *root, void *a, void *b);           /* the places keep their sizes */

/* Move `from` relative to `to`. DROP_SWAP exchanges them; DROP_ABOVE / DROP_BELOW / DROP_COL_LEFT /
 * DROP_COL_RIGHT put it on that side of `to`. The space `from` leaves is given to its neighbors; the
 * windows keep their sizes where they can, and only the new split decides sizes of its own. */
struct tnode *tree_drop(struct tnode *root, void *from, void *to, enum drop_zone zone);
struct tnode *tree_clone(const struct tnode *root);

/* Place the windows in `area` (gap around and between them); `put` is called for each. */
typedef void (*tree_put)(void *p, struct box b, void *ud);
void tree_layout(const struct tnode *root, struct box area, int gap, tree_put put, void *ud);
bool tree_rect(const struct tnode *root, struct box area, int gap, const void *p, struct box *out);
/* What dropping `from` at the point (x, y) does, as a new tree (NULL: nothing changes). The window under the
 * point decides. Its middle swaps; on one of several cells `from` takes that cell. Near an edge `from` goes
 * into the gap there, along the line of that edge when the point is at an end of it and the line goes on.
 * Over `from` itself only its edges count: they pick the gap between it and the window across. */
struct tnode *tree_drop_point(const struct tnode *root, struct box area, int gap, void *from, int x, int y);

/* The boundary between two neighbors that can be dragged. top/bottom are the outer edges of the pair
 * along the container's axis. */
struct tedge { struct tnode *c; int i; bool cols; int top, bottom; };
bool tree_edge_at(const struct tnode *root, struct box area, int gap, int reach, int x, int y, struct tedge *out);
/* All the boundaries at a point: 2 where a column and a row boundary cross (drag both), else 0 or 1. */
int tree_edges_at(const struct tnode *root, struct box area, int gap, int reach, int x, int y, struct tedge out[2]);
void tree_set_edge(const struct tedge *e, int pos);
/* Move the boundary after the window along the axis (columns or rows) by `delta` pixels, positive to the right or
 * down. A window with nothing after it along that axis moves the boundary before it instead. False: nothing moved. */
bool tree_resize(struct tnode *root, struct box area, int gap, const void *p, bool cols, int delta);

/* For tests: "(A B)" for columns, "[A B]" for rows; a window is the first character of p. */
int tree_format(const struct tnode *root, char *buf, int size);

#endif
