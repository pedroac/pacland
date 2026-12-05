/* Laying windows out, workspaces, reordering, and keeping frames complete. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "server.h"
#include "tunables.h"

/* ---- tiled windows of an output, in tiling order ---- */

int tiled_count(struct output *o) {
    int n = 0;
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->out == o && view_tiled(v)) n++;
    return n;
}

struct view *tiled_nth(struct output *o, int n) {
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->out == o && view_tiled(v) && n-- == 0) return v;
    return NULL;
}

int tiled_index(struct output *o, struct view *v) {
    int i = 0;
    struct view *w;
    wl_list_for_each(w, &srv.views, link) {
        if (w == v) return i;
        if (w->out == o && view_tiled(w)) i++;
    }
    return -1;
}

/* ---- frames are never shown half way: wait for the clients' answers (section 8) ---- */


static bool process_stopped(struct view *v) {
    struct wl_client *client = wl_resource_get_client(v->toplevel->resource);
    pid_t pid;
    wl_client_get_credentials(client, &pid, NULL, NULL);
    char path[64], line[512];
    snprintf(path, sizeof path, "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool stopped = false;
    if (fgets(line, sizeof line, f)) {
        char *p = strrchr(line, ')');
        stopped = p && p[1] == ' ' && (p[2] == 'T' || p[2] == 't');
    }
    fclose(f);
    return stopped;
}

bool outputs_waiting(struct output *o) {
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->out == o && v->pending_serial && view_visible(v)) return true;
    return false;
}

static void clear_pending(struct output *o) {
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->out == o) v->pending_serial = 0;
}

void view_send_size(struct view *v, int w, int h) {
    if (!v->toplevel) return;                  /* an X11 window is told its size with its place (xwayland_configure) */
    struct wlr_xdg_surface *base = v->toplevel->base;
    if (!base->initialized) return;
    bool floating = v->floating || v->fullscreen || (v->out && v->out->layout == LAYOUT_FLOATING);
    /* A floating window is resized by a drag that produces hundreds of sizes a second; the client
     * gets one at a time, and the latest one when it has answered. */
    if (floating && v->float_serial) {
        v->want_w = w;
        v->want_h = h;
        return;
    }
    if (v->req_w == w && v->req_h == h) return;
    v->req_w = v->want_w = w;
    v->req_h = v->want_h = h;
    uint32_t serial = wlr_xdg_toplevel_set_size(v->toplevel, w, h);
    if (floating) v->float_serial = serial;
    if (!serial || !v->out || v->floating || v->fullscreen || v->out->layout == LAYOUT_FLOATING) return;
    if (!view_visible(v) || process_stopped(v)) return;
    v->pending_serial = serial;
    /* A client that answers is given 250 ms for the next size too; only silence makes it expire. */
    if (v->out->wait_timer) {
        v->out->waiting = true;
        wl_event_source_timer_update(v->out->wait_timer, WAIT_MS);
    }
}

void view_commit_ack(struct view *v) {
    if (v->float_serial && (int32_t)(v->toplevel->base->current.configure_serial - v->float_serial) >= 0) {
        v->float_serial = 0;
        if (v->want_w != v->req_w || v->want_h != v->req_h) view_send_size(v, v->want_w, v->want_h);
    }
    if (!v->pending_serial || !v->out) return;
    uint32_t acked = v->toplevel->base->current.configure_serial;
    if ((int32_t)(acked - v->pending_serial) < 0) return;
    v->pending_serial = 0;
    struct output *o = v->out;
    view_commit_box(v);                        /* the size the client committed; ask for the latest */
    if (!outputs_waiting(o)) {
        if (o->wait_timer) wl_event_source_timer_update(o->wait_timer, 0);
        o->waiting = false;
        wlr_output_schedule_frame(o->wlr);
    }
}

/* Called when the 250 ms are over: a client that has not answered does not hold the layout. */
void tiling_wait_expired(struct output *o) {
    o->waiting = false;
    clear_pending(o);
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->out == o && view_visible(v)) view_apply_wanted_box(v);
    wlr_output_schedule_frame(o->wlr);
}

/* ---- the tiled windows: a tree of rows and columns ---- */

/* Make the tree hold exactly the windows that are tiled on the output: the ones that went away
 * (closed, floating, on a hidden workspace) are taken out, new ones go last. */
static void tree_sync(struct output *o) {
    int n = tree_count(o->tree);
    void **leaves = n ? calloc((size_t)n, sizeof *leaves) : NULL;
    if (n && !leaves) return;
    n = tree_leaves(o->tree, leaves, n);
    for (int i = 0; i < n; i++) {
        bool alive = false;       /* by address only: the window may be gone */
        struct view *v;
        wl_list_for_each(v, &srv.views, link)
            if ((void *)v == leaves[i] && v->out == o && view_tiled(v)) { alive = true; break; }
        if (!alive) o->tree = tree_remove(o->tree, leaves[i]);
    }
    free(leaves);
    struct box area = { o->usable.x, o->usable.y, o->usable.width, o->usable.height };
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->out == o && view_tiled(v) && !tree_find(o->tree, v)) o->tree = tree_add_best(o->tree, v, area, srv.config.gap);
}

static void tree_put_view(void *p, struct box s, void *ud) {
    (void)ud;
    view_set_box(p, (struct wlr_box){ s.x, s.y, s.w, s.h });
}

/* ---- arrange ---- */

void arrange(struct output *o) {
    if (!o) return;
    struct view *v;
    wl_list_for_each(v, &srv.views, link) {
        if (v->out != o) continue;
        bool vis = view_visible(v);
        wlr_scene_node_set_enabled(&v->scene->node, vis && v->placed);
        if (!vis) v->pending_serial = 0;
        view_update_layer(v);
    }

    switch (o->layout) {
    case LAYOUT_TILE: {
        tree_sync(o);
        struct box area = { o->usable.x, o->usable.y, o->usable.width, o->usable.height };
        tree_layout(o->tree, area, srv.config.gap, tree_put_view, NULL);
        break;
    }
    case LAYOUT_MONOCLE: {
        struct box area = { o->usable.x, o->usable.y, o->usable.width, o->usable.height };
        struct box s = layout_monocle(area, srv.config.gap);
        struct view *top = NULL;
        wl_list_for_each(v, &srv.views, link)
            if (v->out == o && view_tiled(v)) {
                view_set_box(v, (struct wlr_box){ s.x, s.y, s.w, s.h });
                if (v == srv.focused) top = v;
            }
        if (!top) top = tiled_nth(o, 0);
        if (top) wlr_scene_node_raise_to_top(&top->scene->node);
        break;
    }
    case LAYOUT_FLOATING:
    default:
        break;
    }

    wl_list_for_each(v, &srv.views, link) {
        if (v->out != o || !v->mapped) continue;
        if (v->fullscreen) {
            view_set_box(v, o->full);
        } else if (v->floating || o->layout == LAYOUT_FLOATING) {
            struct wlr_box prev = v->box;
            v->box = v->float_box;
            view_clamp_floating(v);
            v->float_box = v->box;
            v->box = prev;
            view_set_box(v, v->float_box);
        }
    }
    ws_update(o);
    if (o == srv.focus_output) server_status();
}

void arrange_all(void) {
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link) arrange(o);
}

/* ---- workspaces and layouts ---- */

void output_refresh_focus(struct output *o) {
    arrange(o);
    if (o == srv.focus_output) {
        struct view *v = view_top_visible(o);
        if (v) view_focus(v, false);
        else view_unfocus_all();
    }
    ws_update(o);
    cursor_refresh();
    server_update_idle_inhibit();
}

void tiling_forget(struct output *o, void *view) {
    o->tree = tree_remove(o->tree, view);
    for (int i = 0; i < TREE_SAVED; i++) o->saved[i].tree = tree_remove(o->saved[i].tree, view);
}

void tiling_free_trees(struct output *o) {
    tree_free(o->tree);
    o->tree = NULL;
    for (int i = 0; i < TREE_SAVED; i++) { tree_free(o->saved[i].tree); o->saved[i].tree = NULL; }
}

void output_set_shown(struct output *o, unsigned mask) {
    mask &= WS_ALL_MASK;
    if (!mask || mask == o->shown) return;
    /* keep the tree of the workspaces being left, and take back the one of those being shown */
    int slot = -1;
    for (int i = 0; i < TREE_SAVED; i++) if (o->saved[i].tree && o->saved[i].mask == o->shown) slot = i;
    if (slot < 0 && o->tree) {   /* nothing to keep without a tree; else an empty slot, else the oldest, but never the one to be shown */
        for (int i = 0; i < TREE_SAVED && slot < 0; i++) if (!o->saved[i].tree) slot = i;
        for (int n = 0; n < TREE_SAVED && slot < 0; n++) {
            int c = (o->saved_next + n) % TREE_SAVED;
            if (!o->saved[c].tree || o->saved[c].mask != mask) slot = c;
        }
        if (slot < 0) slot = o->saved_next;
        o->saved_next = (slot + 1) % TREE_SAVED;
    }
    if (slot >= 0) {
        tree_free(o->saved[slot].tree);
        o->saved[slot].tree = o->tree;
        o->saved[slot].mask = o->shown;
    }
    o->tree = NULL;
    for (int i = 0; i < TREE_SAVED; i++)
        if (o->saved[i].tree && o->saved[i].mask == mask) { o->tree = o->saved[i].tree; o->saved[i].tree = NULL; break; }
    o->prev_shown = o->shown;
    o->shown = mask;
    output_refresh_focus(o);
    layer_empty_menu(o);
}

void output_set_layout(struct output *o, enum layout_kind k) {
    if (k == LAYOUT_PREVIOUS) k = o->prev_layout;
    else if (k == LAYOUT_TOGGLE) k = o->layout == LAYOUT_FLOATING ? LAYOUT_TILE : LAYOUT_FLOATING;
    if (k == o->layout) return;
    if (k == LAYOUT_FLOATING) {
        /* windows keep where they are */
        struct view *v;
        wl_list_for_each(v, &srv.views, link)
            if (v->out == o && v->mapped && !v->floating && !v->fullscreen) v->float_box = v->box;
    }
    o->prev_layout = o->layout;
    o->layout = k;
    arrange(o);
}

/* ---- reordering ---- */

static void list_swap(struct wl_list *a, struct wl_list *b) {
    if (a == b) return;
    struct wl_list tmp;
    wl_list_insert(a, &tmp);
    wl_list_remove(a);
    wl_list_insert(b, a);
    wl_list_remove(b);
    wl_list_insert(&tmp, b);
    wl_list_remove(&tmp);
}

static void swap_views(struct view *a, struct view *b) {
    if (a->out) tree_swap(a->out->tree, a, b);      /* the places keep their size */
    list_swap(&a->link, &b->link);
}

void tiling_swap(struct view *v, int dir) {
    if (!v || !v->out || !view_tiled(v)) return;
    struct output *o = v->out;
    int n = tiled_count(o);
    if (n < 2) return;
    int i = tiled_index(o, v);
    struct view *other = tiled_nth(o, ((i + dir) % n + n) % n);
    if (other && other != v) swap_views(v, other);
    arrange(o);
}

void tiling_promote(struct view *v) {
    if (!v || !v->out || !view_tiled(v)) return;
    struct output *o = v->out;
    if (tiled_count(o) < 2) return;
    struct view *first = tiled_nth(o, 0);
    struct view *target = v == first ? tiled_nth(o, 1) : first;
    if (target) swap_views(v, target);
    arrange(o);
}

/* Put the tiled windows of the output into the list in tree order, so that "focus next" follows it. */
static void list_follow_tree(struct output *o) {
    int n = tiled_count(o);
    struct view **old = calloc((size_t)n, sizeof *old);
    void **order = calloc((size_t)n, sizeof *order);
    struct wl_list *marks = calloc((size_t)n, sizeof *marks);
    if (!old || !order || !marks) goto out;
    int i = 0;
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->out == o && view_tiled(v)) old[i++] = v;
    if (tree_leaves(o->tree, order, n) != n) goto out;
    for (i = 0; i < n; i++) wl_list_insert(&old[i]->link, &marks[i]);
    for (i = 0; i < n; i++) wl_list_remove(&old[i]->link);
    for (i = 0; i < n; i++) wl_list_insert(&marks[i], &((struct view *)order[i])->link);
    for (i = 0; i < n; i++) wl_list_remove(&marks[i]);
out:
    free(old);
    free(order);
    free(marks);
}

/* The nearest tiled window in that direction among those that overlap across; of equal ones the first in layout order. */
static struct view *tile_neighbor(struct output *o, struct view *v, enum direction d) {
    struct box area = { o->usable.x, o->usable.y, o->usable.width, o->usable.height };
    struct box c;
    if (!tree_rect(o->tree, area, srv.config.gap, v, &c)) return NULL;
    bool horiz = d == DIR_LEFT || d == DIR_RIGHT;
    int n = tree_count(o->tree);
    void **leaf = calloc((size_t)n, sizeof *leaf);
    struct view *best = NULL;
    if (!leaf) return NULL;
    n = tree_leaves(o->tree, leaf, n);
    long best_gap = 0;
    bool best_overlap = false;
    for (int i = 0; i < n; i++) {
        struct view *w = leaf[i];
        struct box b;
        if (w == v || !tree_rect(o->tree, area, srv.config.gap, w, &b)) continue;
        long gap;
        bool overlap;
        if (horiz) {
            if (d == DIR_RIGHT ? b.x + b.w / 2 <= c.x + c.w / 2 : b.x + b.w / 2 >= c.x + c.w / 2) continue;
            gap = d == DIR_RIGHT ? b.x - (c.x + c.w) : c.x - (b.x + b.w);
            overlap = b.y < c.y + c.h && c.y < b.y + b.h;
        } else {
            if (d == DIR_DOWN ? b.y + b.h / 2 <= c.y + c.h / 2 : b.y + b.h / 2 >= c.y + c.h / 2) continue;
            gap = d == DIR_DOWN ? b.y - (c.y + c.h) : c.y - (b.y + b.h);
            overlap = b.x < c.x + c.w && c.x < b.x + b.w;
        }
        if (gap < 0) gap = 0;
        if (!best || (overlap && !best_overlap) || (overlap == best_overlap && gap < best_gap)) {
            best = w; best_gap = gap; best_overlap = overlap;
        }
    }
    free(leaf);
    return best;
}

/* Like dragging the window towards that direction. The window next to it in the same row or column
 * changes places with it; otherwise the window goes in beside the one it meets, on the side it came from. */
bool tiling_move(struct view *v, enum direction d) {
    if (!v || !v->out || !view_tiled(v) || v->out->layout != LAYOUT_TILE) return false;
    struct output *o = v->out;
    if (tiled_count(o) < 2) return false;
    tree_sync(o);
    struct view *n = tile_neighbor(o, v, d);
    if (!n) return false;
    bool horiz = d == DIR_LEFT || d == DIR_RIGHT;
    struct tnode *fv = tree_find(o->tree, v), *fn = tree_find(o->tree, n);
    enum drop_zone z;
    if (fv && fn && fv->parent && fv->parent == fn->parent && fv->parent->axis == (horiz ? TAXIS_COLS : TAXIS_ROWS))
        z = DROP_SWAP;
    else
        z = d == DIR_RIGHT ? DROP_COL_LEFT : d == DIR_LEFT ? DROP_COL_RIGHT : d == DIR_DOWN ? DROP_ABOVE : DROP_BELOW;
    o->tree = tree_drop(o->tree, v, n, z);
    list_follow_tree(o);
    arrange(o);
    return true;
}

bool tiling_drop_preview(struct output *o, struct view *from, int x, int y, struct box *out) {
    struct box area = { o->usable.x, o->usable.y, o->usable.width, o->usable.height };
    struct tnode *t = tree_drop_point(o->tree, area, srv.config.gap, from, x, y);
    if (!t) return false;
    bool ok = tree_rect(t, area, srv.config.gap, from, out);
    tree_free(t);
    return ok;
}

void tiling_apply_drop(struct output *o, struct view *from, int x, int y) {
    if (tiled_count(o) < 2) return;
    tree_sync(o);
    struct box area = { o->usable.x, o->usable.y, o->usable.width, o->usable.height };
    struct tnode *t = tree_drop_point(o->tree, area, srv.config.gap, from, x, y);
    if (!t) return;
    tree_free(o->tree);
    o->tree = t;
    list_follow_tree(o);
    arrange(o);
}

/* ---- the edges that can be dragged ---- */

/* The window's edge in that direction moves by `step`; the edge on the other side when it has no neighbor there. */
bool tile_resize(struct output *o, struct view *v, bool cols, int delta) {
    if (o->layout != LAYOUT_TILE || !view_tiled(v)) return false;
    struct box area = { o->usable.x, o->usable.y, o->usable.width, o->usable.height };
    if (!tree_resize(o->tree, area, srv.config.gap, v, cols, delta)) return false;
    arrange(o);
    return true;
}


int tile_edge_find(struct output *o, double x, double y, struct tedge hit[2]) {
    if (o->layout != LAYOUT_TILE) return 0;
    struct box area = { o->usable.x, o->usable.y, o->usable.width, o->usable.height };
    return tree_edges_at(o->tree, area, srv.config.gap, srv.config.gap / 2 + GRAB_EXTRA, (int)x, (int)y, hit);
}
