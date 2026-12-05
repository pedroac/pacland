/* X11 programs, through Xwayland (compiled out with XWAYLAND=0). Xwayland is started by wlroots when the
 * first X11 program connects; its windows become views like the others (view.c), only drawn and
 * moved by their X11 position and size instead of by xdg configures. Windows that ask for no
 * management (override-redirect: menus, tooltips) are shown where they say, above the others. */
#ifndef NO_XWAYLAND
#include <stdlib.h>
#include <wlr/util/log.h>

#include "server.h"

/* ---- windows with a frame of ours ---- */

static void on_x_map(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, map);
    view_map(v);
}

static void on_x_unmap(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, unmap);
    view_unmap(v);
}

/* The surface goes before the window does (its tree goes with it, listening to the same signal before us). */
static void on_x_surface_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, x_surface_destroy);
    wl_list_remove(&v->x_surface_destroy.link);
    wl_list_init(&v->x_surface_destroy.link);
    v->surface_tree = NULL;
}

/* The window has a surface: put it in the window, and hear when it is shown. */
static void on_x_associate(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, x_associate);
    v->surface_tree = wlr_scene_subsurface_tree_create(v->scene, v->xsurface->surface);
    wlr_scene_node_place_below(&v->surface_tree->node, &v->dim->node);     /* where an xdg window has it */
    v->x_surface_destroy.notify = on_x_surface_destroy;
    wl_signal_add(&v->xsurface->surface->events.destroy, &v->x_surface_destroy);
    v->map.notify = on_x_map;       wl_signal_add(&v->xsurface->surface->events.map, &v->map);
    v->unmap.notify = on_x_unmap;   wl_signal_add(&v->xsurface->surface->events.unmap, &v->unmap);
}

static void on_x_dissociate(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, x_dissociate);
    if (v->mapped) view_unmap(v);
    wl_list_remove(&v->map.link);
    wl_list_remove(&v->unmap.link);
    wl_list_remove(&v->x_surface_destroy.link);
    if (v->surface_tree) wlr_scene_node_destroy(&v->surface_tree->node);
    v->surface_tree = NULL;
}

static void on_x_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, destroy);
    wl_list_remove(&v->x_associate.link);
    wl_list_remove(&v->x_dissociate.link);
    wl_list_remove(&v->destroy.link);
    wl_list_remove(&v->x_request_configure.link);
    wl_list_remove(&v->x_request_activate.link);
    wl_list_remove(&v->request_fullscreen.link);
    wl_list_remove(&v->set_title.link);
    wl_list_remove(&v->set_app_id.link);
    wl_list_remove(&v->set_parent.link);
    v->xsurface->data = NULL;
    view_free(v);
}

/* Tell the window where its content is and how big: X11 windows know their place, and a menu they
 * open is put relative to it. */
void xwayland_configure(struct view *v) {
    struct wlr_xwayland_surface *xs = v->xsurface;
    int x, y;
    view_content_pos(v, &x, &y);
    if (xs->x == x && xs->y == y && xs->width == v->content_w && xs->height == v->content_h) return;
    wlr_xwayland_surface_configure(xs, (int16_t)x, (int16_t)y, (uint16_t)v->content_w, (uint16_t)v->content_h);
}

/* A window that is not shown yet is placed as it asks; a floating one may choose its size; a tiled one is told
 * where it is. */
static void on_x_request_configure(struct wl_listener *l, void *data) {
    struct wlr_xwayland_surface_configure_event *ev = data;
    struct view *v = wl_container_of(l, v, x_request_configure);
    if (!v->mapped) {
        wlr_xwayland_surface_configure(ev->surface, ev->x, ev->y, ev->width, ev->height);
        return;
    }
    if (v->floating && !v->fullscreen && v->out && ev->width > 0 && ev->height > 0) {
        int dw = v->box.width - v->content_w, dh = v->box.height - v->content_h;
        v->float_box = v->box;
        v->float_box.width = ev->width + dw;
        v->float_box.height = ev->height + dh;
        arrange(v->out);
        return;
    }
    int x, y;
    view_content_pos(v, &x, &y);
    wlr_xwayland_surface_configure(ev->surface, (int16_t)x, (int16_t)y, (uint16_t)v->content_w, (uint16_t)v->content_h);
}

static void on_x_request_activate(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, x_request_activate);
    if (v->mapped && srv.focused != v) view_set_urgent(v, true);
}

static void on_x_request_fullscreen(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, request_fullscreen);
    if (v->mapped) view_set_fullscreen(v, v->xsurface->fullscreen);
}

static void on_x_set_title(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, set_title);
    if (!v->mapped) return;
    bar_update(v);
    toplevel_handle_update(v);
    if (srv.focused == v) server_status();
}

static void on_x_set_parent(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, set_parent);
    view_adopt_parent(v);
}

static void new_managed(struct wlr_xwayland_surface *xs) {
    struct view *v = view_create(NULL);
    if (!v) return;
    v->xsurface = xs;
    xs->data = v;
    v->x_associate.notify = on_x_associate;     wl_signal_add(&xs->events.associate, &v->x_associate);
    v->x_dissociate.notify = on_x_dissociate;   wl_signal_add(&xs->events.dissociate, &v->x_dissociate);
    v->destroy.notify = on_x_destroy;           wl_signal_add(&xs->events.destroy, &v->destroy);
    v->x_request_configure.notify = on_x_request_configure; wl_signal_add(&xs->events.request_configure, &v->x_request_configure);
    v->x_request_activate.notify = on_x_request_activate;   wl_signal_add(&xs->events.request_activate, &v->x_request_activate);
    v->request_fullscreen.notify = on_x_request_fullscreen; wl_signal_add(&xs->events.request_fullscreen, &v->request_fullscreen);
    v->set_title.notify = on_x_set_title;       wl_signal_add(&xs->events.set_title, &v->set_title);
    v->set_app_id.notify = on_x_set_title;      wl_signal_add(&xs->events.set_class, &v->set_app_id);
    v->set_parent.notify = on_x_set_parent;     wl_signal_add(&xs->events.set_parent, &v->set_parent);
}

/* ---- windows that manage themselves (menus, tooltips, drop-downs) ---- */

struct unmanaged {
    struct wlr_xwayland_surface *xs;
    struct wlr_scene_tree *tree;         /* only while it is shown */
    struct wl_listener associate, dissociate, map, unmap, destroy, request_configure, set_geometry;
};

static void unmanaged_hide(struct unmanaged *u) {
    if (!u->tree) return;
    wlr_scene_node_destroy(&u->tree->node);
    u->tree = NULL;
}

static void on_u_map(struct wl_listener *l, void *data) {
    (void)data;
    struct unmanaged *u = wl_container_of(l, u, map);
    unmanaged_hide(u);
    u->tree = wlr_scene_tree_create(srv.layer[LYR_OR]);
    wlr_scene_surface_create(u->tree, u->xs->surface);
    wlr_scene_node_set_position(&u->tree->node, u->xs->x, u->xs->y);
}

static void on_u_unmap(struct wl_listener *l, void *data) {
    (void)data;
    struct unmanaged *u = wl_container_of(l, u, unmap);
    unmanaged_hide(u);
}

static void on_u_associate(struct wl_listener *l, void *data) {
    (void)data;
    struct unmanaged *u = wl_container_of(l, u, associate);
    u->map.notify = on_u_map;       wl_signal_add(&u->xs->surface->events.map, &u->map);
    u->unmap.notify = on_u_unmap;   wl_signal_add(&u->xs->surface->events.unmap, &u->unmap);
}

static void on_u_dissociate(struct wl_listener *l, void *data) {
    (void)data;
    struct unmanaged *u = wl_container_of(l, u, dissociate);
    unmanaged_hide(u);
    wl_list_remove(&u->map.link);
    wl_list_remove(&u->unmap.link);
}

static void on_u_request_configure(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_xwayland_surface_configure_event *ev = data;
    wlr_xwayland_surface_configure(ev->surface, ev->x, ev->y, ev->width, ev->height);
}

static void on_u_set_geometry(struct wl_listener *l, void *data) {
    (void)data;
    struct unmanaged *u = wl_container_of(l, u, set_geometry);
    if (u->tree) wlr_scene_node_set_position(&u->tree->node, u->xs->x, u->xs->y);
}

static void on_u_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct unmanaged *u = wl_container_of(l, u, destroy);
    unmanaged_hide(u);
    wl_list_remove(&u->associate.link);
    wl_list_remove(&u->dissociate.link);
    wl_list_remove(&u->destroy.link);
    wl_list_remove(&u->request_configure.link);
    wl_list_remove(&u->set_geometry.link);
    free(u);
}

static void new_unmanaged(struct wlr_xwayland_surface *xs) {
    struct unmanaged *u = calloc(1, sizeof *u);
    if (!u) return;
    u->xs = xs;
    u->associate.notify = on_u_associate;       wl_signal_add(&xs->events.associate, &u->associate);
    u->dissociate.notify = on_u_dissociate;     wl_signal_add(&xs->events.dissociate, &u->dissociate);
    u->destroy.notify = on_u_destroy;           wl_signal_add(&xs->events.destroy, &u->destroy);
    u->request_configure.notify = on_u_request_configure; wl_signal_add(&xs->events.request_configure, &u->request_configure);
    u->set_geometry.notify = on_u_set_geometry; wl_signal_add(&xs->events.set_geometry, &u->set_geometry);
}

/* ---- Xwayland itself ---- */

static void on_new_xwayland_surface(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_xwayland_surface *xs = data;
    if (xs->override_redirect) new_unmanaged(xs);
    else new_managed(xs);
}

static void on_xwayland_ready(struct wl_listener *l, void *data) {
    (void)l; (void)data;
    wlr_log(WLR_INFO, "Xwayland is running on DISPLAY=%s", srv.xwayland->display_name);
}

void xwayland_init(void) {
    /* lazy: the X server is started only when a program asks for it, so a session without X11 programs pays nothing */
    srv.xwayland = wlr_xwayland_create(srv.display, srv.compositor, true);
    if (!srv.xwayland) { wlr_log(WLR_ERROR, "cannot set up Xwayland: X11 programs will not run"); return; }
    srv.new_xwayland_surface.notify = on_new_xwayland_surface;
    wl_signal_add(&srv.xwayland->events.new_surface, &srv.new_xwayland_surface);
    srv.xwayland_ready.notify = on_xwayland_ready;
    wl_signal_add(&srv.xwayland->events.ready, &srv.xwayland_ready);
    wlr_xwayland_set_seat(srv.xwayland, srv.seat);
}

void xwayland_finish(void) {
    if (!srv.xwayland) return;
    wl_list_remove(&srv.new_xwayland_surface.link);
    wl_list_remove(&srv.xwayland_ready.link);
    wlr_xwayland_destroy(srv.xwayland);
    srv.xwayland = NULL;
}

#endif
