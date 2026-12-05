/* Windows: lifecycle, focus, borders, floating and fullscreen state. */
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/util/log.h>

#include "server.h"
#include "tunables.h"


/* ---- helpers ---- */

static void update_outline(struct view *v);

static struct view *view_from_toplevel(struct wlr_xdg_toplevel *tl) {
    struct wlr_scene_tree *t = tl->base->data;
    return t && t->node.parent ? t->node.parent->node.data : NULL;
}

struct view *view_from_surface(struct wlr_surface *surface) {
    struct wlr_surface *root = wlr_surface_get_root_surface(surface);
#ifndef NO_XWAYLAND
    struct wlr_xwayland_surface *x = root ? wlr_xwayland_surface_try_from_wlr_surface(root) : NULL;
    if (x) return x->override_redirect ? NULL : x->data;
#endif
    struct wlr_xdg_surface *xs = root ? wlr_xdg_surface_try_from_wlr_surface(root) : NULL;
    if (!xs || xs->role != WLR_XDG_SURFACE_ROLE_TOPLEVEL) return NULL;
    return view_from_toplevel(xs->toplevel);
}

struct view *view_at_node(struct wlr_scene_node *node) {
    while (node) {
        if (node->type == WLR_SCENE_NODE_TREE && node->data) {
            /* only view trees carry data; layer surfaces keep theirs on other nodes */
            struct view *v = node->data;
            struct wlr_scene_tree *tree = wl_container_of(node, tree, node);
            if (v->scene == tree) return v;
        }
        node = node->parent ? &node->parent->node : NULL;
    }
    return NULL;
}

const char *view_title(const struct view *v) {
    const char *t = v->toplevel ? v->toplevel->title : NULL;
#ifndef NO_XWAYLAND
    if (v->xsurface) t = v->xsurface->title;
#endif
    return t ? t : "";
}

const char *view_app_id(const struct view *v) {
    const char *a = v->toplevel ? v->toplevel->app_id : NULL;
#ifndef NO_XWAYLAND
    if (v->xsurface) a = v->xsurface->class ? v->xsurface->class : v->xsurface->instance;
#endif
    return a ? a : "";
}

struct wlr_surface *view_surface(const struct view *v) {
#ifndef NO_XWAYLAND
    if (v->xsurface) return v->xsurface->surface;
#endif
    return v->toplevel->base->surface;
}

/* The window it is a dialog of, or NULL. */
static struct view *view_parent(const struct view *v) {
#ifndef NO_XWAYLAND
    if (v->xsurface) return v->xsurface->parent && !v->xsurface->parent->override_redirect ? v->xsurface->parent->data : NULL;
#endif
    return v->toplevel->parent ? view_from_toplevel(v->toplevel->parent) : NULL;
}

static bool has_parent(const struct view *v) {
#ifndef NO_XWAYLAND
    if (v->xsurface) return v->xsurface->parent != NULL;
#endif
    return v->toplevel->parent != NULL;
}

static bool is_child_of(const struct view *c, const struct view *p) {
#ifndef NO_XWAYLAND
    if (c->xsurface || p->xsurface) return c->xsurface && p->xsurface && c->xsurface->parent == p->xsurface;
#endif
    return c->toplevel->parent == p->toplevel;
}

bool view_fixed_width(const struct view *v) {
#ifndef NO_XWAYLAND
    if (v->xsurface) {
        const xcb_size_hints_t *h = v->xsurface->size_hints;
        return h && (h->flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE) && (h->flags & XCB_ICCCM_SIZE_HINT_P_MAX_SIZE) &&
               h->min_width > 0 && h->min_width == h->max_width;
    }
#endif
    return v->toplevel->current.min_width > 0 && v->toplevel->current.min_width == v->toplevel->current.max_width;
}

bool view_fixed_height(const struct view *v) {
#ifndef NO_XWAYLAND
    if (v->xsurface) {
        const xcb_size_hints_t *h = v->xsurface->size_hints;
        return h && (h->flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE) && (h->flags & XCB_ICCCM_SIZE_HINT_P_MAX_SIZE) &&
               h->min_height > 0 && h->min_height == h->max_height;
    }
#endif
    return v->toplevel->current.min_height > 0 && v->toplevel->current.min_height == v->toplevel->current.max_height;
}

/* Do two windows belong to one program? Wayland windows share a connection; X11 windows all share
 * Xwayland's, so their process tells. */
static bool same_client(const struct view *a, const struct view *b) {
#ifndef NO_XWAYLAND
    if (a->xsurface || b->xsurface)
        return a->xsurface && b->xsurface && a->xsurface->pid > 0 && a->xsurface->pid == b->xsurface->pid;
#endif
    return wl_resource_get_client(a->toplevel->base->resource) == wl_resource_get_client(b->toplevel->base->resource);
}

bool view_visible(const struct view *v) {
    return v->mapped && v->out && (v->out->shown & v->ws);
}

bool view_tiled(const struct view *v) {
    return view_visible(v) && !v->floating && !v->fullscreen && v->out->layout != LAYOUT_FLOATING;
}

bool view_wants_bar(const struct view *v) {
    if (v->bar_rule >= 0) return v->bar_rule;
    return v->ssd || srv.config.bars_always;
}

int view_bar_height(const struct view *v) {
    if (!view_wants_bar(v) || !srv.config.window_bars || v->fullscreen) return 0;
    return bar_height_for_scale(srv.config.text_scale);
}

static enum layer view_layer(const struct view *v) {
    return v->fullscreen ? LYR_FULLSCREEN : (v->floating || (v->out && v->out->layout == LAYOUT_FLOATING)) ? LYR_FLOAT : LYR_TILE;
}

void view_update_layer(struct view *v) {
    struct wlr_scene_tree *want = srv.layer[view_layer(v)];
    if (v->scene->node.parent != want) wlr_scene_node_reparent(&v->scene->node, want);
    update_outline(v);
}

/* ---- modal windows ---- */

/* A window is modal if it has a parent and says so (xdg-dialog), or always with `children_modal`. */
static bool modal_declared(const struct view *c) {
    if (!c->mapped || !has_parent(c)) return false;
    if (srv.config.children_modal) return true;
#ifndef NO_XWAYLAND
    if (c->xsurface) return c->xsurface->modal;
#endif
    struct wlr_xdg_dialog_v1 *d = wlr_xdg_dialog_v1_try_from_wlr_xdg_toplevel(c->toplevel);
    return d && d->modal;
}

/* The modal window that holds v (the latest one, and the one that holds it in turn), or NULL. A
 * modal window that is not shown does not hold anything. */
struct view *view_blocker(const struct view *v) {
    struct view *top = NULL;
    for (int depth = 0; depth < 16; depth++) {
        struct view *next = NULL, *c;
        wl_list_for_each(c, &srv.fstack, flink)
            if (is_child_of(c, v) && modal_declared(c) && view_visible(c)) { next = c; break; }
        if (!next) break;
        top = next;
        v = next;
    }
    return top;
}

/* Call fn(child, v) for every modal window whose parent is v. */
static void each_modal_child(struct view *v, void (*fn)(struct view *c, struct view *parent)) {
    struct view *c;
    wl_list_for_each(c, &srv.fstack, flink)
        if (is_child_of(c, v) && modal_declared(c)) fn(c, v);
}

void view_raise(struct view *v) {
    view_update_layer(v);
    wlr_scene_node_raise_to_top(&v->scene->node);
    struct view *c;
    wl_list_for_each(c, &srv.fstack, flink)          /* a modal window stays above its parent */
        if (is_child_of(c, v) && modal_declared(c)) view_raise(c);
}

struct view *view_top_visible(struct output *o) {
    struct view *v;
    wl_list_for_each(v, &srv.fstack, flink)
        if (v->out == o && view_visible(v)) return v;
    return NULL;
}

/* ---- colors and geometry of the decorations ---- */

int view_group(const struct view *v) {
    if (!v->mapped || !v->group) return 0;
    int n = 0;
    struct view *o;
    wl_list_for_each(o, &srv.fstack, flink) if (o->mapped && o->group == v->group) n++;
    return n > 1 ? v->group : 0;
}

/* A window of a client that has others: they all take (or give up) the color of their group. */
static void refresh_group_colors(int group) {
    struct view *o;
    if (group) wl_list_for_each(o, &srv.fstack, flink) if (o->group == group) view_refresh_colors(o);
}

/* Shade every window that a modal window holds, and only those: the user can see which one to answer. */
void view_refresh_dim(void) {
    float a = srv.config.contrast == CONTRAST_HIGH || srv.config.resources != RESOURCES_NORMAL ? 0 : DIM_PERCENT / 100.f;
    float col[4] = { 0, 0, 0, a };                 /* premultiplied: black stays black */
    struct view *v;
    wl_list_for_each(v, &srv.fstack, flink) {
        bool on = a > 0 && v->mapped && view_blocker(v) != NULL;
        wlr_scene_node_set_enabled(&v->dim->node, on);
        if (!on) continue;
        wlr_scene_rect_set_size(v->dim, v->box.width, v->box.height);
        wlr_scene_rect_set_color(v->dim, col);
    }
}

void view_refresh_colors(struct view *v) {
    struct theme_color c;
    int group = view_group(v);
    if (v->urgent) theme_urgent(&c);
    else if (srv.focused == v) theme_focus(&c, group);
    else theme_neutral(&c, group);
    float col[4] = { c.r, c.g, c.b, 1 };
    for (int i = 0; i < 4; i++)
        if (memcmp(v->border[i]->color, col, sizeof col)) wlr_scene_rect_set_color(v->border[i], col);
    bar_update(v);
}

/* The content area inside a box: the border and the bar taken off. */
static void content_size(const struct view *v, struct wlr_box box, int *cw, int *ch) {
    int bw = v->fullscreen ? 0 : theme_border_width(), barh = view_bar_height(v);
    if (2 * bw >= box.width || 2 * bw >= box.height) bw = 0;
    int w = box.width - 2 * bw, h = box.height - 2 * bw - barh;
    *cw = w < 1 ? 1 : w;
    *ch = h < 1 ? 1 : h;
}

/* A floating window gets a thin dark line just outside its border, so that it stands out from what is
 * behind it even when the colors are close. */
static void update_outline(struct view *v) {
    bool on = (v->floating || (v->out && v->out->layout == LAYOUT_FLOATING)) && !v->fullscreen;
    int w = v->box.width, h = v->box.height, t = OUTLINE_WIDTH;
    struct theme_color c;
    theme_outline(&c);
    float col[4] = { c.r, c.g, c.b, 1 };
    /* An unchanged outline is left alone: this runs for every window on every arrange, and each
     * of the four scene calls costs a damage check. */
    if (on == v->outline_on && w == v->outline_w && h == v->outline_h && !memcmp(col, v->outline_col, sizeof col)) return;
    v->outline_on = on;
    v->outline_w = w;
    v->outline_h = h;
    memcpy(v->outline_col, col, sizeof col);
    struct wlr_box edges[4] = { { -t, -t, w + 2 * t, t }, { -t, h, w + 2 * t, t }, { -t, 0, t, h }, { w, 0, t, h } };
    for (int i = 0; i < 4; i++) {
        wlr_scene_node_set_enabled(&v->outline[i]->node, on);
        wlr_scene_node_set_position(&v->outline[i]->node, edges[i].x, edges[i].y);
        wlr_scene_rect_set_size(v->outline[i], edges[i].width, edges[i].height);
        wlr_scene_rect_set_color(v->outline[i], col);
    }
}

/* Place the borders, bar and content inside v->box. */
void view_apply_decorations(struct view *v) {
    update_outline(v);
    int bw = v->fullscreen ? 0 : theme_border_width(), barh = view_bar_height(v);
    v->deco_bw = bw;
    v->deco_barh = barh;
    v->deco_fs = v->fullscreen;
    v->deco_scale = v->out ? v->out->wlr->scale : 1;
    int w = v->box.width, h = v->box.height;
    if (2 * bw >= w || 2 * bw >= h) bw = 0;
    struct wlr_box edges[4] = { { 0, 0, w, bw }, { 0, h - bw, w, bw }, { 0, bw, bw, h - 2 * bw }, { w - bw, bw, bw, h - 2 * bw } };
    for (int i = 0; i < 4; i++) {
        wlr_scene_node_set_enabled(&v->border[i]->node, bw > 0);
        wlr_scene_node_set_position(&v->border[i]->node, edges[i].x, edges[i].y);
        wlr_scene_rect_set_size(v->border[i], edges[i].width > 0 ? edges[i].width : 0, edges[i].height > 0 ? edges[i].height : 0);
    }
    int cw, ch;
    content_size(v, v->box, &cw, &ch);
    struct wlr_box g = { 0 };
    if (v->toplevel && (v->toplevel->base->surface->mapped || v->toplevel->base->initialized)) g = v->toplevel->base->geometry;
    /* the xdg scene tree already puts the surface at -geometry; popups sit in a tree of their own at
     * the same spot, since the clip of the window would cut them */
    wlr_scene_node_set_position(&v->popups->node, bw, bw + barh);
    if (v->surface_tree) {
        struct wlr_box clip = { g.x, g.y, cw, ch };
        wlr_scene_node_set_position(&v->surface_tree->node, bw, bw + barh);
        wlr_scene_subsurface_tree_set_clip(&v->surface_tree->node, &clip);
    }

    if (v->fs_bg) {
        wlr_scene_node_set_enabled(&v->fs_bg->node, v->fullscreen);
        wlr_scene_rect_set_size(v->fs_bg, w, h);
    }
    wlr_scene_rect_set_size(v->dim, w, h);
    v->content_w = cw;
    v->content_h = ch;
    label_place(v);
    view_refresh_colors(v);
}

void view_content_pos(const struct view *v, int *x, int *y) {
    int cw, ch;
    int bw = v->fullscreen ? 0 : theme_border_width();
    content_size(v, v->box, &cw, &ch);
    if (2 * bw >= v->box.width || 2 * bw >= v->box.height) bw = 0;
    *x = v->box.x + bw;
    *y = v->box.y + bw + view_bar_height(v);
}

static void view_place(struct view *v, struct wlr_box box) {
    /* Moving a window does not change anything inside it: the borders, the bar and the clip stay
     * where they are, relative to the window. Only a new size, or a new border or bar height, has
     * to be laid out again. */
    int bw = v->fullscreen ? 0 : theme_border_width(), barh = view_bar_height(v);
    double scale = v->out ? v->out->wlr->scale : 1;
    bool relayout = !v->placed || box.width != v->box.width || box.height != v->box.height ||
                    bw != v->deco_bw || barh != v->deco_barh || v->fullscreen != v->deco_fs ||
                    scale != v->deco_scale;
    v->box = box;
    wlr_scene_node_set_position(&v->scene->node, box.x, box.y);
    if (relayout) view_apply_decorations(v);
#ifndef NO_XWAYLAND
    if (v->xsurface) xwayland_configure(v);
#endif
    if (!v->placed) {                       /* first time at its place: now it can be seen */
        v->placed = true;
        wlr_scene_node_set_enabled(&v->scene->node, view_visible(v));
    }
}

/* Ask the client for the content size of want_box; the window stays where it is until it answers. */
static void view_send_wanted(struct view *v) {
    int cw, ch;
    content_size(v, v->want_box, &cw, &ch);
    v->sent_box = v->want_box;
    /* the size the client is asked for is decided in tiling.c, which also waits for the answer */
    view_send_size(v, cw, ch);
}

/* Put the box the layout wants on the screen and ask the client for its content size. */
void view_apply_wanted_box(struct view *v) {
    view_place(v, v->want_box);
    view_send_wanted(v);
}

/* The client has committed the size of sent_box: show that box, then ask for the latest one. The
 * window is never drawn at a size the client has not committed, not even for one frame. */
void view_commit_box(struct view *v) {
    view_place(v, v->sent_box);
    if (v->want_box.x != v->sent_box.x || v->want_box.y != v->sent_box.y ||
        v->want_box.width != v->sent_box.width || v->want_box.height != v->sent_box.height)
        view_send_wanted(v);
}

/* Has the client acknowledged a configure yet? Until it has, the window has nothing on screen
 * and can be placed where it will be drawn. */
static bool view_configured(const struct view *v) {
    if (!v->toplevel) return false;                 /* an X11 window has nothing to answer: placed at once */
    return v->toplevel->base->current.configure_serial != 0;
}

void view_set_box(struct view *v, struct wlr_box box) {
    if (box.width < 1) box.width = 1;
    if (box.height < 1) box.height = 1;
    v->want_box = box;
    int cw, ch;
    content_size(v, box, &cw, &ch);
    /* A window that only moves, one that floats, and one that has not drawn anything yet are
     * placed at once. A tiled window whose content size changes keeps its old box until its
     * client has answered: the frame on screen stays complete, and the output keeps drawing
     * meanwhile (section 8). */
    if (!view_tiled(v) || !view_configured(v) || (cw == v->content_w && ch == v->content_h)) {
        view_apply_wanted_box(v);
        return;
    }
    if (v->pending_serial) return;          /* the client is answering the last size */
    view_send_wanted(v);                    /* ask for the new size; place it when the answer is in */
    if (!v->placed && !v->pending_serial) view_place(v, v->want_box);   /* no answer to wait for */
}

void view_clamp_floating(struct view *v) {
    if (!v->out) return;
    struct wlr_box o = v->out->full;
    int strip = view_bar_height(v) ? view_bar_height(v) + theme_border_width() : MIN_REACHABLE;
    if (v->box.y < o.y) v->box.y = o.y;
    if (v->box.y > o.y + o.height - strip) v->box.y = o.y + o.height - strip;
    if (v->box.x + v->box.width < o.x + MIN_REACHABLE) v->box.x = o.x + MIN_REACHABLE - v->box.width;
    if (v->box.x > o.x + o.width - MIN_REACHABLE) v->box.x = o.x + o.width - MIN_REACHABLE;
}

/* ---- state changes ---- */

void view_set_urgent(struct view *v, bool urgent) {
    if (v->urgent == urgent) return;
    v->urgent = urgent;
    view_refresh_colors(v);
    if (v->out) ws_update(v->out);
}

static void follow_ws(struct view *c, struct view *parent) { view_set_ws(c, parent->ws); }
static void follow_output(struct view *c, struct view *parent) { view_move_to_output(c, parent->out); view_set_ws(c, parent->ws); }

void view_set_ws(struct view *v, unsigned ws) {
    v->ws = ws & WS_ALL_MASK ? ws & WS_ALL_MASK : 1;
    each_modal_child(v, follow_ws);              /* a modal window goes where its parent goes */
    winws_refresh(v);
}

void view_set_floating(struct view *v, bool floating) {
    if (v->floating == floating || v->fullscreen) return;
    if (floating) v->float_box = v->box;     /* where it is, with the size it had */
    v->floating = floating;
    if (v->toplevel) wlr_xdg_toplevel_set_tiled(v->toplevel, floating ? 0 : WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
    view_update_layer(v);
    if (floating) wlr_scene_node_raise_to_top(&v->scene->node);
    if (v->out) arrange(v->out);
}

void view_set_fullscreen(struct view *v, bool fs) {
    if (v->fullscreen == fs) return;
    v->fullscreen = fs;
    if (v->toplevel) wlr_xdg_toplevel_set_fullscreen(v->toplevel, fs);
#ifndef NO_XWAYLAND
    if (v->xsurface) wlr_xwayland_surface_set_fullscreen(v->xsurface, fs);
#endif
    if (v->mapped) {
        view_update_layer(v);
        if (fs) wlr_scene_node_raise_to_top(&v->scene->node);
        if (v->out) arrange(v->out);
        toplevel_handle_update(v);
    }
}

void view_close(struct view *v) {
    if (v->toplevel) wlr_xdg_toplevel_send_close(v->toplevel);
#ifndef NO_XWAYLAND
    if (v->xsurface) wlr_xwayland_surface_close(v->xsurface);
#endif
}

void view_move_to_output(struct view *v, struct output *o) {
    if (!o || v->out == o) return;
    struct output *old = v->out;
    v->out = o;
    v->ws = o->shown;
    if (v->floating || (old && old->layout == LAYOUT_FLOATING) || o->layout == LAYOUT_FLOATING) {
        /* keep the position relative to the output it left */
        if (old) {
            v->float_box.x += o->full.x - old->full.x;
            v->float_box.y += o->full.y - old->full.y;
        }
    }
    each_modal_child(v, follow_output);
    if (old) arrange(old);
    arrange(o);
    toplevel_handle_update(v);
}

/* ---- focus ---- */

static void deactivate(struct view *v) {
    if (!v) return;
    if (v->toplevel) wlr_xdg_toplevel_set_activated(v->toplevel, false);
#ifndef NO_XWAYLAND
    if (v->xsurface) wlr_xwayland_surface_activate(v->xsurface, false);
#endif
    view_refresh_colors(v);
    if (v->handle) wlr_foreign_toplevel_handle_v1_set_activated(v->handle, false);
}

/* The keyboard goes to the lock screen, a layer surface that asked for it, or the focused window. */
void focus_update_keyboard(void) {
    struct wlr_keyboard *kb = wlr_seat_get_keyboard(srv.seat);
    struct wlr_surface *target = NULL;
    if (srv.locked) {
        struct output *o;
        wl_list_for_each(o, &srv.outputs, link)
            if (o->lock_surface) { target = o->lock_surface->surface; if (o == srv.focus_output) break; }
    } else {
        struct layer_surface *ls = layer_exclusive_focus();
        if (ls) target = ls->wlr->surface;
        else if (srv.focused) target = view_surface(srv.focused);
    }
    if (!target) { wlr_seat_keyboard_notify_clear_focus(srv.seat); return; }
    if (srv.seat->keyboard_state.focused_surface == target) return;
    if (kb) wlr_seat_keyboard_notify_enter(srv.seat, target, kb->keycodes, kb->num_keycodes, &kb->modifiers);
    else wlr_seat_keyboard_notify_enter(srv.seat, target, NULL, 0, NULL);
}

void view_unfocus_all(void) {
    struct view *prev = srv.focused;
    srv.focused = NULL;
    deactivate(prev);
    focus_update_keyboard();
}

void view_focus(struct view *v, bool raise) {
    if (!v) { view_unfocus_all(); return; }
    if (!v->mapped) return;
    layer_focus_return();   /* focusing a window by any means (key, new window, pointer) takes the keyboard back from an on-demand layer surface */
    struct view *modal = view_blocker(v);          /* a window with a modal window cannot take focus */
    if (modal) v = modal;
    struct view *prev = srv.focused;
    if (prev != v) {
        wl_list_remove(&v->flink);
        wl_list_insert(&srv.fstack, &v->flink);
        srv.focused = v;
        deactivate(prev);
    }
    if (v->out) srv.focus_output = v->out;
    if (v->urgent) view_set_urgent(v, false);
    if (raise) view_raise(v);
    if (v->toplevel) wlr_xdg_toplevel_set_activated(v->toplevel, true);
#ifndef NO_XWAYLAND
    if (v->xsurface) wlr_xwayland_surface_activate(v->xsurface, true);
#endif
    view_refresh_colors(v);
    if (v->handle) wlr_foreign_toplevel_handle_v1_set_activated(v->handle, true);
    focus_update_keyboard();
    if (prev != v) toplevel_handle_update(v);
    server_status();
}

/* ---- listeners ---- */

static void on_commit(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, commit);
    struct wlr_xdg_surface *base = v->toplevel->base;
    if (base->initial_commit) {
        if (v->decoration) wlr_xdg_toplevel_decoration_v1_set_mode(v->decoration, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
        wlr_xdg_toplevel_set_wm_capabilities(v->toplevel, WLR_XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN);
        wlr_xdg_toplevel_set_size(v->toplevel, 0, 0);
        return;
    }
    if (!v->mapped) return;
    view_commit_ack(v);
    /* the geometry of the window may have changed (client-side shadows) */
    if (memcmp(&base->geometry, &v->geometry, sizeof v->geometry)) {
        v->geometry = base->geometry;
        view_apply_decorations(v);
    }
}

static struct output *output_for_new_window(struct view *v, struct view *p) {
    struct output *o = srv.focus_output;
    if (p && p->out) { o = p->out; v->ws = p->ws; }
    return o;
}

static bool contains(const char *hay, const char *needle) {
    return hay && needle && *needle && strstr(hay, needle);
}

static void apply_rules(struct view *v, int *out_index) {
    for (size_t i = 0; i < srv.config.n_rules; i++) {
        struct window_rule *r = &srv.config.rules[i];
        if (r->id && !contains(view_app_id(v), r->id)) continue;
        if (r->title && !contains(view_title(v), r->title)) continue;
        if (r->floating >= 0) v->wants_float = r->floating;
        if (r->bar >= 0) v->bar_rule = r->bar;
        if (r->workspaces) v->ws = r->workspaces;
        if (r->output != -2) *out_index = r->output;
    }
}

static void center_box(struct view *v, struct wlr_box *around) {
    v->float_box.x = around->x + (around->width - v->float_box.width) / 2;
    v->float_box.y = around->y + (around->height - v->float_box.height) / 2;
}

#define PLACE_MAX_OTHERS 64

/* A new floating window (not a dialog, which sits on its parent) goes where it covers no other floating
 * window of the same workspaces on its output; see layout_place_floating. */
static void place_new_floating(struct view *v, struct output *o) {
    struct box others[PLACE_MAX_OTHERS];
    int n = 0;
    struct view *other;
    wl_list_for_each(other, &srv.fstack, flink) {          /* the most recently used first */
        if (n == PLACE_MAX_OTHERS) break;
        if (other == v || !other->mapped || other->out != o || other->fullscreen || !(other->ws & v->ws)) continue;
        if (!other->floating && o->layout != LAYOUT_FLOATING) continue;
        others[n++] = (struct box){ other->box.x, other->box.y, other->box.width, other->box.height };
    }
    int bw = theme_border_width();
    int offset = view_bar_height(v) + 2 * bw;              /* enough to see the title bar of the one behind */
    if (offset < MOVE_STEP) offset = MOVE_STEP;
    struct box area = { o->usable.x, o->usable.y, o->usable.width, o->usable.height };
    struct box p = layout_place_floating(area, v->float_box.width, v->float_box.height, others, n, srv.config.gap, offset);
    v->float_box.x = p.x;
    v->float_box.y = p.y;
}

/* A modal window closes the menus and tooltips its parents have open. */
static void close_parent_popups(const struct view *modal) {
    const struct view *v = modal;
    for (int depth = 0; depth < 16 && has_parent(v); depth++) {
        v = view_parent(v);
        if (!v) return;
        if (!v->toplevel) continue;                 /* an X11 menu is not ours to close */
        struct wlr_xdg_popup *popup, *tmp;
        wl_list_for_each_safe(popup, tmp, &v->toplevel->base->popups, link) wlr_xdg_popup_destroy(popup);
    }
}

/* A window that gets a parent or becomes modal after it was shown: it becomes a floating dialog on
 * its parent's workspaces and output, centered on it, and a modal one takes the focus. */
void view_adopt_parent(struct view *v) {
    if (!v->mapped || !has_parent(v)) return;
    struct view *p = view_parent(v);
    if (!p || !p->mapped || !p->out) return;
    if (v->out != p->out) view_move_to_output(v, p->out);
    view_set_ws(v, p->ws);
    if (!v->floating && !v->fullscreen) {
        view_set_floating(v, true);
        struct wlr_box around = p->box;
        center_box(v, &around);
        arrange(v->out);
    }
    if (modal_declared(v)) { close_parent_popups(v); view_focus(v, true); }
    view_refresh_dim();
}

static void on_set_parent(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, set_parent);
    view_adopt_parent(v);
}

struct dialog_watch { struct wlr_xdg_dialog_v1 *dialog; struct wl_listener set_modal, destroy; };

static void on_dialog_modal(struct wl_listener *l, void *data) {
    (void)data;
    struct dialog_watch *w = wl_container_of(l, w, set_modal);
    struct view *v = view_from_toplevel(w->dialog->xdg_toplevel);
    if (v) view_adopt_parent(v);
}

static void on_dialog_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct dialog_watch *w = wl_container_of(l, w, destroy);
    wl_list_remove(&w->set_modal.link);
    wl_list_remove(&w->destroy.link);
    free(w);
}

static void on_new_dialog(struct wl_listener *l, void *data) {
    (void)l;
    struct dialog_watch *w = calloc(1, sizeof *w);
    if (!w) return;
    w->dialog = data;
    w->set_modal.notify = on_dialog_modal;      wl_signal_add(&w->dialog->events.set_modal, &w->set_modal);
    w->destroy.notify = on_dialog_destroy;      wl_signal_add(&w->dialog->events.destroy, &w->destroy);
}

void view_map(struct view *v) {
    struct view *parent = view_parent(v);
    v->mapped = true;
    v->ssd = v->decoration != NULL;
#ifndef NO_XWAYLAND
    /* an X11 window has no negotiation: it gets our bar unless it says it wants no frame */
    if (v->xsurface) v->ssd = v->xsurface->decorations == WLR_XWAYLAND_SURFACE_DECORATIONS_ALL;
#endif

    struct output *o = srv.focus_output;
    if (!o && !wl_list_empty(&srv.outputs)) o = wl_container_of(srv.outputs.next, o, link);
    v->ws = 0;   /* a parent or a rule may give the workspaces; else those shown on the output it ends up on, below */
    if (parent) { struct output *po = output_for_new_window(v, parent); if (po) o = po; }
    v->wants_float = has_parent(v) || (view_fixed_width(v) && view_fixed_height(v));
#ifndef NO_XWAYLAND
    if (v->xsurface)
        v->wants_float |= wlr_xwayland_surface_has_window_type(v->xsurface, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_DIALOG) ||
                          wlr_xwayland_surface_has_window_type(v->xsurface, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_UTILITY) ||
                          wlr_xwayland_surface_has_window_type(v->xsurface, WLR_XWAYLAND_NET_WM_WINDOW_TYPE_SPLASH);
#endif
    int out_index = -2;
    v->bar_rule = -1;
    apply_rules(v, &out_index);
    if (out_index == -1) out_index = o ? o->index : 0;
    if (out_index >= 0) { struct output *ro = output_by_index(out_index); if (ro) o = ro; }
    v->out = o;
    if (!(v->ws & WS_ALL_MASK)) v->ws = o ? o->shown : 1;
    v->floating = v->wants_float;

    /* a new window opening on these workspaces takes the others out of fullscreen */
    struct view *other;
    wl_list_for_each(other, &srv.views, link)
        if (other->fullscreen && other->out == o && (other->ws & v->ws)) view_set_fullscreen(other, false);

    /* size it floats at: its own, with the decorations around it */
    struct wlr_box g = { 0 };
    if (v->toplevel) g = v->toplevel->base->geometry;
#ifndef NO_XWAYLAND
    else g = (struct wlr_box){ 0, 0, v->xsurface->width, v->xsurface->height };
#endif
    int bw = theme_border_width(), extra_h = view_bar_height(v);
    int cw = g.width > 0 ? g.width : (o ? o->usable.width / 2 : 640), ch = g.height > 0 ? g.height : (o ? o->usable.height / 2 : 480);
    v->float_box = (struct wlr_box){ 0, 0, cw + 2 * bw, ch + 2 * bw + extra_h };
    struct wlr_box around = o ? o->usable : (struct wlr_box){ 0, 0, 1280, 720 };
    if (parent) around = parent->box;
    center_box(v, &around);
    if (o && !has_parent(v) && (v->floating || o->layout == LAYOUT_FLOATING)) place_new_floating(v, o);
    v->box = v->float_box;
    v->want_box = v->box;
    v->sent_box = v->box;

    /* a window of a client that has another one shares its color group */
    v->group = 0;
    struct view *sib;
    wl_list_for_each(sib, &srv.fstack, flink) {
        if (!same_client(sib, v)) continue;
        if (!sib->group) sib->group = ++srv.n_groups;
        v->group = sib->group;
        break;
    }
    wl_list_insert(&srv.views, &v->link);          /* the front of the tiling order */
    wl_list_insert(&srv.fstack, &v->flink);
    refresh_group_colors(v->group);
    toplevel_handle_create(v);
    if (v->toplevel)
        wlr_xdg_toplevel_set_tiled(v->toplevel, v->floating ? 0 : WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);

    view_update_layer(v);
    v->placed = false;                      /* stays hidden until the layout has given it its box */
    bool wants_fs = v->toplevel ? v->toplevel->requested.fullscreen : false;
#ifndef NO_XWAYLAND
    if (v->xsurface) wants_fs = v->xsurface->fullscreen;
#endif
    if (wants_fs) view_set_fullscreen(v, true);

    if (modal_declared(v)) close_parent_popups(v);
    view_refresh_dim();
    if (o) {
        arrange(o);
        if (view_visible(v)) { view_focus(v, true); layer_empty_menu_window(o); }
        ws_update(o);
        if (srv.fractional && v->toplevel) wlr_fractional_scale_v1_notify_scale(v->toplevel->base->surface, o->wlr->scale);
    }
    server_update_idle_inhibit();
}

static void on_map(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, map);
    view_map(v);
}

void view_unmap(struct view *v) {
    struct output *o = v->out;
    if (srv.grab_view == v) cursor_end_grab();
    v->mapped = false;
    v->pending_serial = v->float_serial = 0;
    v->req_w = v->req_h = -1;   /* the next map starts from the client's own size, so the tile size must be sent again */
    if (o) tiling_forget(o, v);     /* the leaf goes with the window, never by address later */
    wlr_scene_node_set_enabled(&v->scene->node, false);
    label_destroy(v);
    toplevel_handle_destroy(v);
    bool was_focused = srv.focused == v;
    wl_list_remove(&v->link);
    wl_list_remove(&v->flink);
    wl_list_init(&v->link);
    wl_list_init(&v->flink);
    refresh_group_colors(v->group);                 /* the last one left goes back to the accent */
    view_refresh_dim();                             /* its parent is free again */
    if (was_focused) {
        srv.focused = NULL;
        struct view *next = o ? view_top_visible(o) : NULL;
        if (next) view_focus(next, false);
        else focus_update_keyboard();
    }
    if (o) {
        arrange(o);
        ws_update(o);
        layer_empty_menu_last_closed(o);            /* the last window closed: the workspace is empty now */
    }
    cursor_refresh();
    server_update_idle_inhibit();
    server_check_quit();
}

static void on_unmap(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, unmap);
    view_unmap(v);
}

/* The window is gone and its listeners are removed. */
void view_free(struct view *v) {
    if (srv.focused == v) srv.focused = NULL;
    if (srv.grab_view == v) cursor_end_grab();
    input_view_gone(v);
    label_destroy(v);
    if (v->bar) bar_destroy(v->bar);
    wlr_scene_node_destroy(&v->scene->node);
    free(v);
}

static void on_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, destroy);
    wl_list_remove(&v->map.link);
    wl_list_remove(&v->unmap.link);
    wl_list_remove(&v->commit.link);
    wl_list_remove(&v->destroy.link);
    wl_list_remove(&v->request_fullscreen.link);
    wl_list_remove(&v->request_maximize.link);
    wl_list_remove(&v->request_minimize.link);
    wl_list_remove(&v->request_move.link);
    wl_list_remove(&v->request_resize.link);
    wl_list_remove(&v->set_title.link);
    wl_list_remove(&v->set_app_id.link);
    wl_list_remove(&v->set_parent.link);
    if (v->decoration) { wl_list_remove(&v->deco_mode.link); wl_list_remove(&v->deco_destroy.link); }
    view_free(v);
}

static void on_request_fullscreen(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, request_fullscreen);
    if (v->toplevel->base->initialized) {
        if (v->mapped) view_set_fullscreen(v, v->toplevel->requested.fullscreen);
        else wlr_xdg_surface_schedule_configure(v->toplevel->base);
    }
}

/* Windows may not maximize or minimize themselves: answer with the current state. */
static void on_request_state(struct wl_listener *l, void *data) {
    (void)data;
    struct wlr_xdg_toplevel *tl = NULL;
    struct view *v = wl_container_of(l, v, request_maximize);
    tl = v->toplevel;
    if (tl->base->initialized) wlr_xdg_surface_schedule_configure(tl->base);
}

static void on_request_minimize(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, request_minimize);
    if (v->toplevel->base->initialized) wlr_xdg_surface_schedule_configure(v->toplevel->base);
}

/* A window that draws its own title bar asks to be moved or resized when it is dragged there; it is
 * honored only for the button press that is still held (the serial), so it is a plain mouse drag. */
static void on_request_move(struct wl_listener *l, void *data) {
    struct view *v = wl_container_of(l, v, request_move);
    struct wlr_xdg_toplevel_move_event *ev = data;
    if (srv.locked || srv.mode != CUR_NORMAL) return;
    if (!wlr_seat_validate_pointer_grab_serial(srv.seat, v->toplevel->base->surface, ev->serial)) return;
    cursor_begin_move(v, CUR_MOVE);
}

static void on_request_resize(struct wl_listener *l, void *data) {
    struct view *v = wl_container_of(l, v, request_resize);
    struct wlr_xdg_toplevel_resize_event *ev = data;
    if (srv.locked || srv.mode != CUR_NORMAL) return;
    if (!wlr_seat_validate_pointer_grab_serial(srv.seat, v->toplevel->base->surface, ev->serial)) return;
    cursor_begin_move(v, CUR_RESIZE);
}

static void on_set_title(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, set_title);
    if (!v->mapped) return;
    bar_update(v);
    toplevel_handle_update(v);
    if (srv.focused == v) server_status();
}

static void on_set_app_id(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, set_app_id);
    if (!v->mapped) return;
    bar_update(v);
    toplevel_handle_update(v);
}

static void on_deco_mode(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, deco_mode);
    /* server-side wherever the window accepts it */
    if (v->toplevel->base->initialized)
        wlr_xdg_toplevel_decoration_v1_set_mode(v->decoration, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

static void on_deco_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, deco_destroy);
    wl_list_remove(&v->deco_mode.link);
    wl_list_remove(&v->deco_destroy.link);
    v->decoration = NULL;
    v->ssd = false;
    if (v->mapped && v->out) arrange(v->out);
}

static void on_new_decoration(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_xdg_toplevel_decoration_v1 *d = data;
    struct view *v = view_from_toplevel(d->toplevel);
    if (!v) return;
    if (v->decoration) {                    /* a second one: forget the first */
        wl_list_remove(&v->deco_mode.link);
        wl_list_remove(&v->deco_destroy.link);
    }
    v->decoration = d;
    v->deco_mode.notify = on_deco_mode;
    wl_signal_add(&d->events.request_mode, &v->deco_mode);
    v->deco_destroy.notify = on_deco_destroy;
    wl_signal_add(&d->events.destroy, &v->deco_destroy);
    if (d->toplevel->base->initialized)
        wlr_xdg_toplevel_decoration_v1_set_mode(d, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    if (v->mapped) {
        v->ssd = true;
        if (v->out) arrange(v->out);
    }
}

/* A window with its scene tree; tl is its xdg toplevel, NULL for an X11 window (which makes surface_tree when it has
 * a surface, see xwayland.c). NULL when out of memory. */
struct view *view_create(struct wlr_xdg_toplevel *tl) {
    struct view *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->toplevel = tl;
    wl_list_init(&v->link);
    wl_list_init(&v->flink);
    v->req_w = v->req_h = -1;
    v->scene = wlr_scene_tree_create(srv.layer[LYR_TILE]);
    v->scene->node.data = v;
    wlr_scene_node_set_enabled(&v->scene->node, false);
    float black[4] = { 0, 0, 0, 1 };
    v->fs_bg = wlr_scene_rect_create(v->scene, 0, 0, black);
    wlr_scene_node_set_enabled(&v->fs_bg->node, false);
    for (int i = 0; i < 4; i++) {
        v->outline[i] = wlr_scene_rect_create(v->scene, 0, 0, black);
        wlr_scene_node_set_enabled(&v->outline[i]->node, false);
        v->border[i] = wlr_scene_rect_create(v->scene, 0, 0, black);
    }
    if (srv.config.window_bars) v->bar = bar_create(v);
    if (tl) {
        v->surface_tree = wlr_scene_xdg_surface_create(v->scene, tl->base);
        tl->base->data = v->surface_tree;
    }                                       /* (an X11 window gets its tree when it has a surface) */
    v->dim = wlr_scene_rect_create(v->scene, 0, 0, (float[4]){ 0, 0, 0, 0 });   /* above the content, below the popups */
    wlr_scene_node_set_enabled(&v->dim->node, false);
    v->popups = wlr_scene_tree_create(v->scene);
    return v;
}

static void on_new_toplevel(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_xdg_toplevel *tl = data;
    struct view *v = view_create(tl);
    if (!v) { wl_resource_post_no_memory(tl->resource); return; }

    v->map.notify = on_map;                 wl_signal_add(&tl->base->surface->events.map, &v->map);
    v->unmap.notify = on_unmap;             wl_signal_add(&tl->base->surface->events.unmap, &v->unmap);
    v->commit.notify = on_commit;           wl_signal_add(&tl->base->surface->events.commit, &v->commit);
    v->destroy.notify = on_destroy;         wl_signal_add(&tl->events.destroy, &v->destroy);
    v->request_fullscreen.notify = on_request_fullscreen; wl_signal_add(&tl->events.request_fullscreen, &v->request_fullscreen);
    v->request_maximize.notify = on_request_state;        wl_signal_add(&tl->events.request_maximize, &v->request_maximize);
    v->request_minimize.notify = on_request_minimize;     wl_signal_add(&tl->events.request_minimize, &v->request_minimize);
    v->request_move.notify = on_request_move;            wl_signal_add(&tl->events.request_move, &v->request_move);
    v->request_resize.notify = on_request_resize;            wl_signal_add(&tl->events.request_resize, &v->request_resize);
    v->set_title.notify = on_set_title;     wl_signal_add(&tl->events.set_title, &v->set_title);
    v->set_app_id.notify = on_set_app_id;   wl_signal_add(&tl->events.set_app_id, &v->set_app_id);
    v->set_parent.notify = on_set_parent;   wl_signal_add(&tl->events.set_parent, &v->set_parent);
}

/* ---- popups ---- */

/* A popup can only be repositioned once its client did the initial commit, so the unconstraining
 * waits for it. The box is relative to the parent's position. */
struct popup_watch {
    struct wlr_xdg_popup *popup;
    struct wlr_scene_tree *parent;
    struct output *fallback;
    struct wl_listener commit, destroy;
};

static void popup_watch_free(struct popup_watch *w) {
    wl_list_remove(&w->commit.link);
    wl_list_remove(&w->destroy.link);
    free(w);
}

static void on_popup_commit(struct wl_listener *l, void *data) {
    (void)data;
    struct popup_watch *w = wl_container_of(l, w, commit);
    if (!w->popup->base->initial_commit) return;
    int lx, ly;
    wlr_scene_node_coords(&w->parent->node, &lx, &ly);
    struct output *o = output_at(lx, ly);
    if (!o) o = w->fallback ? w->fallback : srv.focus_output;
    if (o) {
        /* wlroots wants the box in the coordinates of the root toplevel's surface; (lx, ly) is the origin of
         * the parent's geometry, which for a menu inside a menu is not the toplevel's. */
        int tx = 0, ty = 0;
        wlr_xdg_popup_get_toplevel_coords(w->popup, 0, 0, &tx, &ty);
        struct wlr_box box = { o->full.x - lx + tx, o->full.y - ly + ty, o->full.width, o->full.height };
        wlr_xdg_popup_unconstrain_from_box(w->popup, &box);
    }
    popup_watch_free(w);
}

static void on_popup_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct popup_watch *w = wl_container_of(l, w, destroy);
    popup_watch_free(w);
}

static void popup_cursor_watch(struct wlr_xdg_popup *popup);

void popup_keep_on_screen(struct wlr_xdg_popup *popup, struct wlr_scene_tree *parent, struct output *fallback) {
    popup_cursor_watch(popup);
    struct popup_watch *w = calloc(1, sizeof *w);
    if (!w) return;
    w->popup = popup; w->parent = parent; w->fallback = fallback;
    w->commit.notify = on_popup_commit;
    wl_signal_add(&popup->base->surface->events.commit, &w->commit);
    w->destroy.notify = on_popup_destroy;
    wl_signal_add(&popup->events.destroy, &w->destroy);
}

/* A popup that opens or closes changes what is under a pointer that did not move: the client must get
 * the pointer (and choose the image) again, or the old image stays. Deferred: the scene is still
 * being torn down while the signal runs. */
struct popup_cursor {
    struct wl_listener map, unmap, destroy;
};

static void popup_cursor_idle(void *data) {
    (void)data;
    cursor_refresh();
}

static void popup_cursor_changed(struct wl_listener *l, void *data) {
    (void)l; (void)data;
    wl_event_loop_add_idle(wl_display_get_event_loop(srv.display), popup_cursor_idle, NULL);
}

static void on_popup_cursor_destroy(struct wl_listener *l, void *data) {
    struct popup_cursor *pc = wl_container_of(l, pc, destroy);
    popup_cursor_changed(l, data);
    wl_list_remove(&pc->map.link);
    wl_list_remove(&pc->unmap.link);
    wl_list_remove(&pc->destroy.link);
    free(pc);
}

static void popup_cursor_watch(struct wlr_xdg_popup *popup) {
    struct popup_cursor *pc = calloc(1, sizeof *pc);
    if (!pc) return;
    pc->map.notify = popup_cursor_changed;
    wl_signal_add(&popup->base->surface->events.map, &pc->map);
    pc->unmap.notify = popup_cursor_changed;
    wl_signal_add(&popup->base->surface->events.unmap, &pc->unmap);
    pc->destroy.notify = on_popup_cursor_destroy;
    wl_signal_add(&popup->events.destroy, &pc->destroy);
}

static void on_new_popup(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_xdg_popup *popup = data;
    struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(popup->parent);
    if (!parent) return;
    struct wlr_scene_tree *parent_tree = parent->data;
    if (parent->role == WLR_XDG_SURFACE_ROLE_TOPLEVEL) {
        struct view *pv = view_from_toplevel(parent->toplevel);
        parent_tree = pv ? pv->popups : NULL;
    }
    if (!parent_tree) return;
    popup->base->data = wlr_scene_xdg_surface_create(parent_tree, popup->base);
    popup_keep_on_screen(popup, parent_tree, NULL);
}

/* ---- activation (urgent) ---- */

static void on_activate(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_xdg_activation_v1_request_activate_event *ev = data;
    struct wlr_xdg_surface *xs = wlr_xdg_surface_try_from_wlr_surface(ev->surface);
    if (!xs || xs->role != WLR_XDG_SURFACE_ROLE_TOPLEVEL) return;
    struct view *v = view_from_toplevel(xs->toplevel);
    if (!v || !v->mapped) return;
    if (srv.focused != v) view_set_urgent(v, true);
}

void view_init_listeners(void) {
    srv.new_xdg_toplevel.notify = on_new_toplevel;
    wl_signal_add(&srv.xdg_shell->events.new_toplevel, &srv.new_xdg_toplevel);
    srv.new_xdg_popup.notify = on_new_popup;
    wl_signal_add(&srv.xdg_shell->events.new_popup, &srv.new_xdg_popup);
    srv.new_decoration.notify = on_new_decoration;
    wl_signal_add(&srv.deco_mgr->events.new_toplevel_decoration, &srv.new_decoration);
    srv.new_dialog.notify = on_new_dialog;
    wl_signal_add(&srv.dialog_mgr->events.new_dialog, &srv.new_dialog);
    srv.activate.notify = on_activate;
    wl_signal_add(&srv.activation->events.request_activate, &srv.activate);
}
