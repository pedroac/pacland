#include "tree.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int at_least(int v, int lo) { return v < lo ? lo : v; }

/* ---- nodes ---- */

static struct tnode *new_leaf(void *p) {
    struct tnode *n = calloc(1, sizeof *n);
    if (n) { n->leaf = true; n->p = p; n->w = 1; }
    return n;
}

static struct tnode *new_split(enum taxis axis) {
    struct tnode *n = calloc(1, sizeof *n);
    if (n) { n->axis = axis; n->w = 1; }
    return n;
}

static bool grow(struct tnode *n, int need) {
    if (need <= n->cap) return true;
    int cap = n->cap ? n->cap * 2 : 4;
    while (cap < need) cap *= 2;
    struct tnode **k = realloc(n->kid, (size_t)cap * sizeof *k);
    if (!k) return false;
    n->kid = k;
    n->cap = cap;
    return true;
}

static bool add_kid(struct tnode *n, struct tnode *k, int at) {
    if (!grow(n, n->n + 1)) return false;
    memmove(n->kid + at + 1, n->kid + at, (size_t)(n->n - at) * sizeof *n->kid);
    n->kid[at] = k;
    k->parent = n;
    n->n++;
    return true;
}

static int idx_of(const struct tnode *n, const struct tnode *k) {
    for (int i = 0; i < n->n; i++)
        if (n->kid[i] == k) return i;
    return -1;
}

static void del_kid(struct tnode *n, int i) {
    n->kid[i]->parent = NULL;
    memmove(n->kid + i, n->kid + i + 1, (size_t)(n->n - i - 1) * sizeof *n->kid);
    n->n--;
}

void tree_free(struct tnode *n) {
    if (!n) return;
    for (int i = 0; i < n->n; i++) tree_free(n->kid[i]);
    free(n->kid);
    free(n);
}

struct tnode *tree_find(const struct tnode *n, const void *p) {
    if (!n) return NULL;
    if (n->leaf) return n->p == p ? (struct tnode *)n : NULL;
    for (int i = 0; i < n->n; i++) {
        struct tnode *f = tree_find(n->kid[i], p);
        if (f) return f;
    }
    return NULL;
}

int tree_count(const struct tnode *n) {
    if (!n) return 0;
    if (n->leaf) return 1;
    int c = 0;
    for (int i = 0; i < n->n; i++) c += tree_count(n->kid[i]);
    return c;
}

int tree_leaves(const struct tnode *n, void **out, int max) {
    if (!n || max <= 0) return 0;
    if (n->leaf) { out[0] = n->p; return 1; }
    int c = 0;
    for (int i = 0; i < n->n && c < max; i++) c += tree_leaves(n->kid[i], out + c, max - c);
    return c;
}

bool tree_contains(const struct tnode *root, const struct tnode *node) {
    if (!root) return false;
    if (root == node) return true;
    for (int i = 0; i < root->n; i++)
        if (tree_contains(root->kid[i], node)) return true;
    return false;
}

void tree_swap(struct tnode *root, void *a, void *b) {
    struct tnode *x = tree_find(root, a), *y = tree_find(root, b);
    if (!x || !y || x == y) return;
    x->p = b;
    y->p = a;
}

struct tnode *tree_clone(const struct tnode *n) {
    if (!n) return NULL;
    struct tnode *c = n->leaf ? new_leaf(n->p) : new_split(n->axis);
    if (!c) return NULL;
    c->w = n->w;
    for (int i = 0; i < n->n; i++) {
        struct tnode *k = tree_clone(n->kid[i]);
        if (!k || !add_kid(c, k, c->n)) { free(k); tree_free(c); return NULL; }
    }
    return c;
}

/* ---- keeping the tree tidy ---- */

/* Children first; then a child split of the parent's own axis is merged into it (its children's
 * shares scaled by its own), and a split left with one child is replaced by that child. */
static struct tnode *normalize(struct tnode *n) {
    if (!n || n->leaf) return n;
    for (int i = 0; i < n->n; i++) {
        n->kid[i] = normalize(n->kid[i]);
        n->kid[i]->parent = n;
    }
    for (int i = 0; i < n->n;) {
        struct tnode *k = n->kid[i];
        if (k->leaf || k->axis != n->axis) { i++; continue; }
        int m = k->n;
        if (!grow(n, n->n - 1 + m)) { i++; continue; }
        struct tnode **kk = k->kid;
        double kw = k->w;
        memmove(n->kid + i + m, n->kid + i + 1, (size_t)(n->n - i - 1) * sizeof *n->kid);
        for (int j = 0; j < m; j++) {
            n->kid[i + j] = kk[j];
            kk[j]->w *= kw;
            kk[j]->parent = n;
        }
        n->n += m - 1;
        free(kk);
        free(k);
        i += m;
    }
    if (n->n == 1) {
        struct tnode *c = n->kid[0];
        c->w = n->w;
        c->parent = n->parent;
        free(n->kid);
        free(n);
        return c;
    }
    double sum = 0;
    for (int i = 0; i < n->n; i++) sum += n->kid[i]->w;
    for (int i = 0; i < n->n; i++) n->kid[i]->w = sum > 0 ? n->kid[i]->w / sum : 1.0 / n->n;
    return n;
}

/* Take a leaf out of its split. With `absorb` its share goes to the neighbors on both sides, in
 * proportion to their own; without, the caller decides. The leaf itself is kept. */
static void detach(struct tnode *leaf, bool absorb) {
    struct tnode *c = leaf->parent;
    if (!c) return;
    int i = idx_of(c, leaf);
    del_kid(c, i);
    if (!absorb || c->n == 0) return;
    struct tnode *pv = i > 0 ? c->kid[i - 1] : NULL, *nx = i < c->n ? c->kid[i] : NULL;
    double wp = pv ? pv->w : 0, wn = nx ? nx->w : 0, s = wp + wn;
    if (s <= 0) return;
    if (pv) pv->w += leaf->w * wp / s;
    if (nx) nx->w += leaf->w * wn / s;
}

/* The share of the whole area that n takes up along an axis. */
static double extent(const struct tnode *n, enum taxis along) {
    double f = 1;
    for (const struct tnode *x = n; x->parent; x = x->parent)
        if (x->parent->axis == along) f *= x->w;
    return f;
}

struct tnode *tree_add(struct tnode *root, void *p) {
    struct tnode *leaf = new_leaf(p);
    if (!leaf) return root;
    if (!root) return leaf;
    if (root->leaf) {
        struct tnode *s = new_split(TAXIS_COLS);
        if (!s) { free(leaf); return root; }
        root->w = leaf->w = 0.5;
        add_kid(s, root, 0);
        add_kid(s, leaf, 1);
        return s;
    }
    double w = 1.0 / (root->n + 1);
    if (!add_kid(root, leaf, root->n)) { free(leaf); return root; }
    for (int i = 0; i < root->n - 1; i++) root->kid[i]->w *= 1 - w;
    leaf->w = w;
    return root;
}

/* Put a new split of `axis` in T's place holding T and N (N after T if `n_after`), N with share wn of it. */
static struct tnode *wrap(struct tnode *root, struct tnode *T, struct tnode *N, enum taxis axis, bool n_after, double wn) {
    struct tnode *S = new_split(axis), *par = T->parent;
    if (!S) return NULL;
    if (par) {
        S->w = T->w;
        par->kid[idx_of(par, T)] = S;
        S->parent = par;
    } else root = S;
    T->parent = NULL;
    T->w = 1 - wn;
    N->w = wn;
    add_kid(S, n_after ? T : N, 0);
    add_kid(S, n_after ? N : T, 1);
    return root;
}

struct largest { void *p; struct box b; long area; };
static void largest_put(void *p, struct box b, void *ud) {
    struct largest *l = ud;
    long a = (long)b.w * b.h;
    if (!l->p || a > l->area) { l->p = p; l->b = b; l->area = a; }     /* the first of equals wins */
}

struct tnode *tree_add_best(struct tnode *root, void *p, struct box area, int gap) {
    if (!root) return new_leaf(p);
    struct largest l = { NULL, { 0, 0, 0, 0 }, 0 };
    tree_layout(root, area, gap, largest_put, &l);
    struct tnode *T = tree_find(root, l.p), *N = new_leaf(p);
    if (!T || !N) { free(N); return tree_add(root, p); }
    enum taxis axis = l.b.w > l.b.h ? TAXIS_COLS : TAXIS_ROWS;
    struct tnode *par = T->parent;
    if (par && par->axis == axis) {            /* T gives half of its place to the new window */
        T->w /= 2;
        N->w = T->w;
        if (!add_kid(par, N, idx_of(par, T) + 1)) { free(N); T->w *= 2; }
        return root;
    }
    struct tnode *r = wrap(root, T, N, axis, true, 0.5);
    if (!r) { free(N); return root; }
    return r;
}

struct tnode *tree_remove(struct tnode *root, void *p) {
    struct tnode *f = tree_find(root, p);
    if (!f) return root;
    if (f == root) { free(f); return NULL; }
    detach(f, true);
    free(f);
    return normalize(root);
}

/* ---- the drop ---- */

/* F is detached. It becomes a neighbor of T on the side `after` of the axis `za`: in T's own split if that
 * runs along the axis (`host`), and otherwise in a new split that T shares with it. */
static struct tnode *place(struct tnode *root, struct tnode *F, struct tnode *T, struct tnode *host,
                           enum taxis za, bool after, bool f_has, double f_ext) {
    if (host && host->axis == za) {            /* a new neighbor of T in a split of this axis */
        double wf;
        if (f_has) {
            double e = extent(host, za);
            wf = e > 0 ? f_ext / e : 1.0 / (host->n + 1);
            wf = clampd(wf, 0.1, 0.6);
        } else wf = 1.0 / (host->n + 1);
        if (!add_kid(host, F, idx_of(host, T) + (after ? 1 : 0))) { tree_free(F); return root; }
        for (int i = 0; i < host->n; i++)
            if (host->kid[i] != F) host->kid[i]->w *= 1 - wf;
        F->w = wf;
        return normalize(root);
    }

    /* T and F share T's place in a new split of the new axis */
    double c = extent(T, za), wf = 0.5;
    if (f_has) wf = clampd(c > 0 ? f_ext / c : 0.5, 0.1, 0.9);
    struct tnode *r = wrap(root, T, F, za, after, wf);
    if (!r) { tree_free(F); return root; }
    root = r;
    return normalize(root);
}

struct tnode *tree_drop(struct tnode *root, void *from, void *to, enum drop_zone zone) {
    struct tnode *F = tree_find(root, from), *T = tree_find(root, to);
    if (!F || !T || F == T) return root;
    if (zone == DROP_SWAP) {
        F->p = to;
        T->p = from;
        return root;
    }
    bool cols = zone == DROP_COL_LEFT || zone == DROP_COL_RIGHT, after = zone == DROP_COL_RIGHT || zone == DROP_BELOW;
    if (zone != DROP_COL_LEFT && zone != DROP_COL_RIGHT && zone != DROP_ABOVE && zone != DROP_BELOW) return root;
    enum taxis za = cols ? TAXIS_COLS : TAXIS_ROWS;
    struct tnode *Pf = F->parent, *Pt = T->parent;
    if (!Pf || !Pt) return root;

    if (Pf == Pt && Pt->axis == za) {          /* a move inside one split: every size stays */
        del_kid(Pt, idx_of(Pt, F));
        add_kid(Pt, F, idx_of(Pt, T) + (after ? 1 : 0));
        return root;
    }

    /* does the window have a size of its own along the new axis? then it keeps it */
    bool f_has = Pf->axis == za;
    double f_ext = f_has ? extent(F, za) : 0, wf_old = F->w;
    struct tnode *host;                        /* the split that T is in, once F is gone */
    if (Pf == Pt) {                            /* F's space becomes part of T's place */
        detach(F, false);
        T->w += wf_old;
        host = NULL;
    } else {
        detach(F, true);
        root = normalize(root);
        host = T->parent;
    }

    return place(root, F, T, host, za, after, f_has, f_ext);
}

/* ---- geometry ---- */

static struct box kid_box(const struct tnode *n, struct box b, int gap, int i) {
    int k = n->n;
    bool cols = n->axis == TAXIS_COLS;
    int ext = cols ? b.w : b.h;
    int avail = at_least(ext - gap * (k - 1), k * MIN_SIZE);
    double a0 = 0;
    for (int j = 0; j < i; j++) a0 += n->kid[j]->w;
    int e0 = (int)lround(a0 * avail);
    int e1 = i == k - 1 ? avail : (int)lround((a0 + n->kid[i]->w) * avail);
    int sz = at_least(e1 - e0, MIN_SIZE);
    int pos = (cols ? b.x : b.y) + e0 + gap * i;
    return cols ? (struct box){ pos, b.y, sz, b.h } : (struct box){ b.x, pos, b.w, sz };
}

static void lay(const struct tnode *n, struct box b, int gap, tree_put put, void *ud) {
    if (n->leaf) { put(n->p, b, ud); return; }
    for (int i = 0; i < n->n; i++) lay(n->kid[i], kid_box(n, b, gap, i), gap, put, ud);
}

static struct box inset(struct box a, int gap) {
    return (struct box){ a.x + gap, a.y + gap, at_least(a.w - 2 * gap, MIN_SIZE), at_least(a.h - 2 * gap, MIN_SIZE) };
}

void tree_layout(const struct tnode *root, struct box area, int gap, tree_put put, void *ud) {
    if (root) lay(root, inset(area, gap), gap, put, ud);
}

struct find_rect { const void *p; struct box b; bool found; };
static void find_put(void *p, struct box b, void *ud) {
    struct find_rect *f = ud;
    if (p == f->p) { f->b = b; f->found = true; }
}

bool tree_rect(const struct tnode *root, struct box area, int gap, const void *p, struct box *out) {
    struct find_rect f = { p, { 0, 0, 0, 0 }, false };
    tree_layout(root, area, gap, find_put, &f);
    if (f.found) *out = f.b;
    return f.found;
}

/* Collects the boundaries near (x, y), at most one per axis; a crossing of a column and a row boundary gives both.
 * The kids whose box is within reach are searched too, as the point may be in the gap between them. */
static void edge_walk(const struct tnode *n, struct box b, int gap, int reach, int x, int y, struct tedge *out, int *count) {
    if (n->leaf) return;
    bool cols = n->axis == TAXIS_COLS;
    bool across = cols ? (y >= b.y - reach && y < b.y + b.h + reach) : (x >= b.x - reach && x < b.x + b.w + reach);
    int p = cols ? x : y;
    for (int i = 0; across && i + 1 < n->n; i++) {
        struct box k0 = kid_box(n, b, gap, i), k1 = kid_box(n, b, gap, i + 1);
        int end = cols ? k0.x + k0.w : k0.y + k0.h, start = cols ? k1.x : k1.y;
        if (p < end - reach || p > start + reach) continue;
        bool have = false;
        for (int j = 0; j < *count; j++) if (out[j].cols == cols) have = true;
        if (!have && *count < 2) out[(*count)++] = (struct tedge){ (struct tnode *)n, i, cols, cols ? k0.x : k0.y, cols ? k1.x + k1.w : k1.y + k1.h };
        break;
    }
    for (int i = 0; i < n->n; i++) {
        struct box k = kid_box(n, b, gap, i);
        if (x >= k.x - reach && x < k.x + k.w + reach && y >= k.y - reach && y < k.y + k.h + reach)
            edge_walk(n->kid[i], k, gap, reach, x, y, out, count);
    }
}

int tree_edges_at(const struct tnode *root, struct box area, int gap, int reach, int x, int y, struct tedge out[2]) {
    if (!root || !box_contains(&area, x, y)) return 0;
    int count = 0;
    edge_walk(root, inset(area, gap), gap, reach, x, y, out, &count);
    return count;
}

bool tree_edge_at(const struct tnode *root, struct box area, int gap, int reach, int x, int y, struct tedge *out) {
    if (!root) return false;
    struct tedge e[2];
    if (tree_edges_at(root, area, gap, reach, x, y, e) < 1) return false;
    *out = e[0];
    return true;
}

void tree_set_edge(const struct tedge *e, int pos) {
    if (!e->c || e->i < 0 || e->i + 1 >= e->c->n) return;
    layout_set_boundary(&e->c->kid[e->i]->w, &e->c->kid[e->i + 1]->w, e->top, e->bottom, pos);
}

/* The box a split gets, found by walking down from the root. */
static bool node_box(const struct tnode *n, struct box b, int gap, const struct tnode *target, struct box *out) {
    if (n == target) { *out = b; return true; }
    if (n->leaf) return false;
    for (int i = 0; i < n->n; i++)
        if (node_box(n->kid[i], kid_box(n, b, gap, i), gap, target, out)) return true;
    return false;
}

bool tree_resize(struct tnode *root, struct box area, int gap, const void *p, bool cols, int delta) {
    struct tnode *leaf = tree_find(root, p);
    if (!leaf || !delta) return false;
    enum taxis ax = cols ? TAXIS_COLS : TAXIS_ROWS;
    /* the nearest boundary after the window along the axis; failing that, the nearest one before it */
    struct tnode *host = NULL, *before = NULL;
    int at = 0, before_at = 0;
    for (struct tnode *c = leaf; c->parent && !host; c = c->parent) {
        struct tnode *par = c->parent;
        if (par->axis != ax) continue;
        int i = 0;
        while (par->kid[i] != c) i++;
        if (i + 1 < par->n) { host = par; at = i; }
        else if (i > 0 && !before) { before = par; before_at = i - 1; }
    }
    if (!host) { host = before; at = before_at; }
    if (!host) return false;
    struct box pb;
    if (!node_box(root, inset(area, gap), gap, host, &pb)) return false;
    int avail = at_least((cols ? pb.w : pb.h) - gap * (host->n - 1), host->n * MIN_SIZE);
    double *wa = &host->kid[at]->w, *wb = &host->kid[at + 1]->w;
    double sum = *wa + *wb, lo = sum * 0.1;
    double na = *wa + (double)delta / avail;
    if (na < lo) na = lo;
    if (na > sum - lo) na = sum - lo;
    *wa = na;
    *wb = sum - na;
    return true;
}

int tree_format(const struct tnode *n, char *buf, int size) {
    if (!n || size <= 0) { if (size > 0) buf[0] = 0; return 0; }
    if (n->leaf) {
        if (size < 2) return 0;
        buf[0] = *(const char *)n->p;
        buf[1] = 0;
        return 1;
    }
    int len = 0;
    buf[len++] = n->axis == TAXIS_COLS ? '(' : '[';
    for (int i = 0; i < n->n && len < size - 3; i++) {
        if (i) buf[len++] = ' ';
        len += tree_format(n->kid[i], buf + len, size - len - 2);
    }
    buf[len++] = n->axis == TAXIS_COLS ? ')' : ']';
    buf[len] = 0;
    return len;
}


/* ---- dropping at a point ---- */

/* Like tree_drop, but the new neighbor spans the whole line that the side of `to` lies on: it climbs
 * to the largest group whose side is on that line. */
static struct tnode *drop_line(struct tnode *root, void *from, void *to, enum drop_zone zone) {
    struct tnode *F = tree_find(root, from), *Y = tree_find(root, to);
    if (!F || !Y || F == Y || !F->parent) return root;
    bool cols = zone == DROP_COL_LEFT || zone == DROP_COL_RIGHT, after = zone == DROP_COL_RIGHT || zone == DROP_BELOW;
    enum taxis za = cols ? TAXIS_COLS : TAXIS_ROWS;
    bool f_has = F->parent->axis == za;
    double f_ext = f_has ? extent(F, za) : 0;
    detach(F, true);
    root = normalize(root);
    struct tnode *N = Y;
    while (N->parent) {
        struct tnode *P = N->parent;
        int i = idx_of(P, N);
        if (P->axis == za && (after ? i != P->n - 1 : i != 0)) break;     /* a neighbor is on the line */
        N = P;
    }
    if (!N->parent) N = Y;                     /* the line is the border of the layout */
    return place(root, F, N, N->parent, za, after, f_has, f_ext);
}

#define TOL 2

struct rc { void *p; struct box b; };
struct rcs { struct rc *r; int n; };
enum side { SIDE_L, SIDE_R, SIDE_T, SIDE_B };

static void rc_put(void *p, struct box b, void *ud) {
    struct rcs *s = ud;
    s->r[s->n].p = p;
    s->r[s->n].b = b;
    s->n++;
}

static bool close_to(int a, int b, int tol) { return a - b <= tol && b - a <= tol; }
static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* The rectangle made of a and b, if they are side by side and make one. */
static bool merge_rect(struct box a, struct box b, struct box *out) {
    bool h = close_to(a.y, b.y, TOL) && close_to(a.h, b.h, TOL) && (close_to(a.x + a.w, b.x, TOL) || close_to(b.x + b.w, a.x, TOL));
    bool v = close_to(a.x, b.x, TOL) && close_to(a.w, b.w, TOL) && (close_to(a.y + a.h, b.y, TOL) || close_to(b.y + b.h, a.y, TOL));
    if (!h && !v) return false;
    int x0 = imin(a.x, b.x), y0 = imin(a.y, b.y);
    *out = (struct box){ x0, y0, imax(a.x + a.w, b.x + b.w) - x0, imax(a.y + a.h, b.y + b.h) - y0 };
    return true;
}

/* A tree for windows that tile `reg`, cutting along lines no window crosses; NULL if there is none. */
static struct tnode *from_rects(const struct rc *r, const int *idx, int k, struct box reg) {
    if (k == 1) return new_leaf(r[idx[0]].p);
    for (int pass = 0; pass < 2; pass++) {
        bool cols = pass == 0;
        int lo = cols ? reg.x : reg.y, ext = cols ? reg.w : reg.h;
        for (int a = 0; a < k; a++) {
            int c = cols ? r[idx[a]].b.x : r[idx[a]].b.y;
            if (c - lo <= TOL || c - lo >= ext - TOL) continue;
            int nl = 0, nr = 0;
            bool ok = true;
            for (int j = 0; j < k && ok; j++) {
                int s = cols ? r[idx[j]].b.x : r[idx[j]].b.y, e = s + (cols ? r[idx[j]].b.w : r[idx[j]].b.h);
                if (e <= c + TOL) nl++;
                else if (s >= c - TOL) nr++;
                else ok = false;
            }
            if (!ok || !nl || !nr) continue;
            int *li = malloc((size_t)k * sizeof *li), *ri = malloc((size_t)k * sizeof *ri);
            struct tnode *res = NULL;
            if (li && ri) {
                nl = nr = 0;
                for (int j = 0; j < k; j++) {
                    int s = cols ? r[idx[j]].b.x : r[idx[j]].b.y;
                    if (s < c - TOL || s + (cols ? r[idx[j]].b.w : r[idx[j]].b.h) <= c + TOL) li[nl++] = idx[j];
                    else ri[nr++] = idx[j];
                }
                struct box rl = reg, rr = reg;
                if (cols) { rl.w = c - reg.x; rr.x = c; rr.w = reg.x + reg.w - c; }
                else { rl.h = c - reg.y; rr.y = c; rr.h = reg.y + reg.h - c; }
                struct tnode *S = new_split(cols ? TAXIS_COLS : TAXIS_ROWS);
                struct tnode *L = from_rects(r, li, nl, rl), *R = from_rects(r, ri, nr, rr);
                if (S && L && R && add_kid(S, L, 0) && add_kid(S, R, 1)) {
                    L->w = (double)(c - lo) / ext;
                    R->w = 1 - L->w;
                    res = S;
                } else {
                    tree_free(S);
                    if (!S || !L || L->parent != S) tree_free(L);
                    if (!S || !R || R->parent != S) tree_free(R);
                }
            }
            free(li);
            free(ri);
            return res;
        }
    }
    return NULL;
}

static struct tnode *tree_from_rects(const struct rc *r, int n, struct box area) {
    int *idx = malloc((size_t)n * sizeof *idx);
    if (!idx) return NULL;
    for (int i = 0; i < n; i++) idx[i] = i;
    struct tnode *t = from_rects(r, idx, n, area);
    free(idx);
    return normalize(t);
}

/* Where the grid lines of the other windows cut the window h, along x or along y (sorted, no repeats). */
static int grid_cuts(const struct rc *g, int n, int h, bool xaxis, int *out) {
    struct box Y = g[h].b;
    int lo = xaxis ? Y.x : Y.y, hi = lo + (xaxis ? Y.w : Y.h), c = 0;
    for (int j = 0; j < n; j++) {
        if (j == h) continue;
        struct box W = g[j].b;
        bool beside = xaxis ? (close_to(W.y + W.h, Y.y, TOL) || close_to(W.y, Y.y + Y.h, TOL)) && W.x < Y.x + Y.w - TOL && W.x + W.w > Y.x + TOL
                            : (close_to(W.x + W.w, Y.x, TOL) || close_to(W.x, Y.x + Y.w, TOL)) && W.y < Y.y + Y.h - TOL && W.y + W.h > Y.y + TOL;
        if (!beside) continue;
        int e[2] = { xaxis ? W.x : W.y, xaxis ? W.x + W.w : W.y + W.h };
        for (int k = 0; k < 2; k++) {
            if (e[k] <= lo + TOL || e[k] >= hi - TOL) continue;
            int at = 0;
            while (at < c && out[at] < e[k] - TOL) at++;
            if (at < c && close_to(out[at], e[k], TOL)) continue;
            memmove(out + at + 1, out + at, (size_t)(c - at) * sizeof *out);
            out[at] = e[k];
            c++;
        }
    }
    return c;
}

/* The part of [lo, lo + ext) between the cuts that holds p. */
static void cell_span(const int *cuts, int nc, int lo, int ext, int p, int *c0, int *c1) {
    *c0 = lo;
    *c1 = lo + ext;
    for (int i = 0; i < nc; i++) {
        if (cuts[i] <= p) *c0 = cuts[i];
        else { *c1 = cuts[i]; break; }
    }
}

/* Is b across the side `side` of a? */
static bool touches(struct box a, struct box b, enum side side, int tol) {
    switch (side) {
    case SIDE_T: return close_to(b.y + b.h, a.y, tol) && b.x < a.x + a.w && b.x + b.w > a.x;
    case SIDE_B: return close_to(b.y, a.y + a.h, tol) && b.x < a.x + a.w && b.x + b.w > a.x;
    case SIDE_L: return close_to(b.x + b.w, a.x, tol) && b.y < a.y + a.h && b.y + b.h > a.y;
    default:     return close_to(b.x, a.x + a.w, tol) && b.y < a.y + a.h && b.y + b.h > a.y;
    }
}

/* The window across the side of window `self` that is nearest to `coord` along that side, or -1. */
static int across(const struct rc *r, int n, int self, enum side side, int coord, int gap) {
    int best = -1, bd = 0;
    bool horiz = side == SIDE_T || side == SIDE_B;
    for (int j = 0; j < n; j++) {
        if (j == self || !touches(r[self].b, r[j].b, side, gap + TOL)) continue;
        int s = horiz ? r[j].b.x : r[j].b.y, e = s + (horiz ? r[j].b.w : r[j].b.h);
        int d = coord < s ? s - coord : coord >= e ? coord - e + 1 : 0;
        if (best < 0 || d < bd) { best = j; bd = d; }
    }
    return best;
}

/* Does the line along the side of window h go on past one of its ends (the first or the last)? */
static bool line_goes_on(const struct rc *r, int n, int h, enum side side, bool last, int gap) {
    struct box b = r[h].b;
    bool vertical = side == SIDE_L || side == SIDE_R;
    int line = vertical ? (side == SIDE_L ? b.x : b.x + b.w) : (side == SIDE_T ? b.y : b.y + b.h), tol = gap + TOL;
    for (int j = 0; j < n; j++) {
        if (j == h) continue;
        struct box w = r[j].b;
        bool on = vertical ? close_to(w.x, line, tol) || close_to(w.x + w.w, line, tol)
                           : close_to(w.y, line, tol) || close_to(w.y + w.h, line, tol);
        bool past = vertical ? (last ? close_to(w.y, b.y + b.h, tol) : close_to(w.y + w.h, b.y, tol))
                             : (last ? close_to(w.x, b.x + b.w, tol) : close_to(w.x + w.w, b.x, tol));
        if (on && past) return true;
    }
    return false;
}

static enum drop_zone facing(enum side s) {
    return s == SIDE_L ? DROP_COL_RIGHT : s == SIDE_R ? DROP_COL_LEFT : s == SIDE_T ? DROP_BELOW : DROP_ABOVE;
}

/* The window beside `self` (on side ps) whose `side` edge is in line with its own. */
static int aligned_neighbor(const struct rc *r, int n, int self, enum side ps, enum side side, int gap) {
    struct box b = r[self].b;
    for (int j = 0; j < n; j++) {
        if (j == self || !touches(b, r[j].b, ps, gap + TOL)) continue;
        struct box w = r[j].b;
        bool in_line = side == SIDE_T ? close_to(w.y, b.y, TOL) : side == SIDE_B ? close_to(w.y + w.h, b.y + b.h, TOL)
                     : side == SIDE_L ? close_to(w.x, b.x, TOL) : close_to(w.x + w.w, b.x + b.w, TOL);
        if (in_line) return j;
    }
    return -1;
}

static struct tnode *swap_clone(const struct tnode *root, void *from, void *to) {
    return tree_drop(tree_clone(root), from, to, DROP_SWAP);
}

/* What is left of window Y once `cell` of it is taken, if that is a rectangle. */
static bool cell_rest(struct box Y, struct box cell, struct box *rest) {
    if (cell.y == Y.y && cell.h == Y.h) {
        if (close_to(cell.x, Y.x, TOL)) *rest = (struct box){ cell.x + cell.w, Y.y, Y.w - cell.w, Y.h };
        else if (close_to(cell.x + cell.w, Y.x + Y.w, TOL)) *rest = (struct box){ Y.x, Y.y, Y.w - cell.w, Y.h };
        else return false;
    } else if (cell.x == Y.x && cell.w == Y.w) {
        if (close_to(cell.y, Y.y, TOL)) *rest = (struct box){ Y.x, cell.y + cell.h, Y.w, Y.h - cell.h };
        else if (close_to(cell.y + cell.h, Y.y + Y.h, TOL)) *rest = (struct box){ Y.x, Y.y, Y.w, Y.h - cell.h };
        else return false;
    } else return false;
    return true;
}

/* Dropping on the cell of a window made of several: the dragged window takes that cell. The window it
 * leaves is filled by the one dropped on if they make a rectangle; if not, it keeps its place and grows. */
static struct tnode *cell_swap(struct rc *g, int n, int fi, int h, struct box area, struct box cell) {
    struct box Y = g[h].b, X = g[fi].b, rest, m;
    if (!cell_rest(Y, cell, &rest)) return NULL;
    if (merge_rect(rest, X, &m)) { g[h].b = m; g[fi].b = cell; }
    else if (merge_rect(X, cell, &m)) { g[fi].b = m; g[h].b = rest; }
    else return NULL;
    return tree_from_rects(g, n, area);
}

/* The dragged window pushed into one of its own cells: the rest of it goes to a window beside it. */
static struct tnode *shrink_to_cell(struct rc *g, int n, int fi, struct box area, struct box cell) {
    struct box rest, m;
    if (!cell_rest(g[fi].b, cell, &rest)) return NULL;
    for (int j = 0; j < n; j++) {
        if (j == fi || !merge_rect(g[j].b, rest, &m)) continue;
        g[j].b = m;
        g[fi].b = cell;
        return tree_from_rects(g, n, area);
    }
    return NULL;
}

struct tnode *tree_drop_point(const struct tnode *root, struct box area, int gap, void *from, int x, int y) {
    int n = tree_count(root);
    if (n < 2 || !tree_find(root, from)) return NULL;
    struct rc *r = calloc((size_t)n, sizeof *r), *g = calloc((size_t)n, sizeof *g);
    int *cx = calloc((size_t)(2 * n + 2), sizeof *cx), *cy = calloc((size_t)(2 * n + 2), sizeof *cy);
    struct tnode *res = NULL;
    if (!r || !g || !cx || !cy) goto out;
    struct rcs rs = { r, 0 }, gs = { g, 0 };
    tree_layout(root, area, gap, rc_put, &rs);          /* what the screen shows */
    tree_layout(root, area, 0, rc_put, &gs);            /* the cells, without gaps */

    int fi = -1, h = -1;
    long best = -1;
    for (int i = 0; i < n; i++) {
        if (r[i].p == from) fi = i;
        struct box k = r[i].b;
        long dx = x < k.x ? k.x - x : x >= k.x + k.w ? x - (k.x + k.w) + 1 : 0;
        long dy = y < k.y ? k.y - y : y >= k.y + k.h ? y - (k.y + k.h) + 1 : 0;
        if (best < 0 || dx * dx + dy * dy < best) { best = dx * dx + dy * dy; h = i; }
    }
    if (fi < 0 || h < 0) goto out;

    /* the window under the pointer, and where in it: near an edge, or in the middle */
    struct box b = r[h].b, Yg = g[h].b;
    double fx = clamp01((double)(x - b.x) / b.w), fy = clamp01((double)(y - b.y) / b.h);
    int px = Yg.x + (int)(fx * Yg.w), py = Yg.y + (int)(fy * Yg.h);
    int mx = grid_cuts(g, n, h, true, cx), my = grid_cuts(g, n, h, false, cy);   /* several cells across/down */
    /* the edge band; narrower on a window of several cells, where the rest is for choosing a cell */
    double ex = imax((int)(b.w * (mx ? 0.1 : 0.2)), 12), ey = imax((int)(b.h * (my ? 0.1 : 0.2)), 12);
    if (ex > b.w / 2.0) ex = b.w / 2.0;
    if (ey > b.h / 2.0) ey = b.h / 2.0;
    double score = 1;
    int side = -1;
    double dl = (x - b.x) / ex, dr = (b.x + b.w - 1 - x) / ex, dt = (y - b.y) / ey, db = (b.y + b.h - 1 - y) / ey;
    if (dl < score) { score = dl; side = SIDE_L; }
    if (dr < score) { score = dr; side = SIDE_R; }
    if (dt < score) { score = dt; side = SIDE_T; }
    if (db < score) { score = db; side = SIDE_B; }

    if (side < 0) {                                      /* the middle */
        bool midx = !mx || (fx > 0.4 && fx < 0.6), midy = !my || (fy > 0.4 && fy < 0.6);
        if (h == fi) {                                   /* pushed into the cell under the pointer */
            if ((!mx && !my) || (midx && midy)) goto out;
        } else if (midx && midy) { res = swap_clone(root, from, r[h].p); goto out; }
        int x0, x1, y0, y1;
        cell_span(cx, mx, Yg.x, Yg.w, px, &x0, &x1);
        cell_span(cy, my, Yg.y, Yg.h, py, &y0, &y1);
        struct box cell = { x0, y0, x1 - x0, y1 - y0 };
        if (h == fi) { res = shrink_to_cell(g, n, fi, area, cell); goto out; }
        res = cell_swap(g, n, fi, h, area, cell);
        if (!res) res = swap_clone(root, from, r[h].p);
        goto out;
    }

    bool horiz = side == SIDE_T || side == SIDE_B;
    int along = horiz ? x : y;
    double t = horiz ? fx : fy;
    enum drop_zone zone = side == SIDE_L ? DROP_COL_LEFT : side == SIDE_R ? DROP_COL_RIGHT : side == SIDE_T ? DROP_ABOVE : DROP_BELOW;

    if (h != fi) {
        if (across(r, n, h, (enum side)side, along, gap) == fi) { res = swap_clone(root, from, r[h].p); goto out; }
        bool whole = (t < 0.25 && line_goes_on(r, n, h, (enum side)side, false, gap)) ||
                     (t > 0.75 && line_goes_on(r, n, h, (enum side)side, true, gap));
        res = tree_clone(root);
        res = whole ? drop_line(res, from, r[h].p, zone) : tree_drop(res, from, r[h].p, zone);
        goto out;
    }

    /* over the dragged window's own edge: into the gap between it and what is across */
    int z = across(r, n, fi, (enum side)side, along, gap);
    if (z >= 0) {
        struct box zb = r[z].b;
        int bt = gap + TOL;
        double tz = horiz ? (double)(x - zb.x) / zb.w : (double)(y - zb.y) / zb.h;
        enum drop_zone zz = facing((enum side)side);
        if (horiz) {
            if (tz > 0.8 && zb.x + zb.w < area.x + area.w - bt) zz = DROP_COL_RIGHT;
            else if (tz < 0.2 && zb.x > area.x + bt) zz = DROP_COL_LEFT;
        } else {
            if (tz > 0.8 && zb.y + zb.h < area.y + area.h - bt) zz = DROP_BELOW;
            else if (tz < 0.2 && zb.y > area.y + bt) zz = DROP_ABOVE;
        }
        res = tree_drop(tree_clone(root), from, r[z].p, zz);
        goto out;
    }
    /* nothing across (the border of the screen): push it that way, beside a window that is in line */
    bool low_first = horiz ? x < b.x + b.w / 2 : y < b.y + b.h / 2;
    for (int k = 0; k < 2 && !res; k++) {
        bool low = (k == 0) == low_first;
        enum side ps = horiz ? (low ? SIDE_L : SIDE_R) : (low ? SIDE_T : SIDE_B);
        int j = aligned_neighbor(r, n, fi, ps, (enum side)side, gap);
        if (j >= 0) res = tree_drop(tree_clone(root), from, r[j].p, facing(ps));
    }
out:
    free(r);
    free(g);
    free(cx);
    free(cy);
    return res;
}
