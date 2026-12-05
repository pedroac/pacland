/* pac-window-workspaces-v1: tells a panel which workspaces a window belongs to (beside what the foreign
 * toplevel handle says) and lets it move the window to another one. */
#include <stdlib.h>
#include <sys/types.h>
#include <wlr/util/log.h>

#include "pac-window-workspaces-v1-protocol.h"
#include "server.h"

/* One per object a client made. `v` is NULL once the window's handle is gone. */
struct winws {
    struct wl_list link;
    struct wl_resource *res;
    struct wl_client *client;
    struct view *v;
    unsigned sent;                       /* the mask the client has */
};

static struct wl_list objects;           /* of winws */

static void window_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void window_move(struct wl_client *c, struct wl_resource *r, uint32_t ws) {
    (void)c;
    if (ws < 1 || ws > WS_COUNT) {
        wl_resource_post_error(r, PAC_WINDOW_WORKSPACES_WINDOW_V1_ERROR_INVALID_WORKSPACE, "workspace %u", ws);
        return;
    }
    struct winws *w = wl_resource_get_user_data(r);
    if (!w->v || !w->v->mapped || !w->v->out || srv.locked) return;
    view_set_ws(w->v, 1u << (ws - 1));
    output_refresh_focus(w->v->out);
}

/* How many shown windows are drawn above v: the layers from the top (fullscreen, floating, tiled), and in each the windows from the top. */
static unsigned stack_of(const struct view *v) {
    static const int order[] = { LYR_FULLSCREEN, LYR_FLOAT, LYR_TILE };
    unsigned above = 0;
    for (size_t i = 0; i < sizeof order / sizeof order[0]; i++) {
        struct wlr_scene_node *node;
        wl_list_for_each_reverse(node, &srv.layer[order[i]]->children, link) {
            struct view *o;
            wl_list_for_each(o, &srv.views, link) {
                if (&o->scene->node != node) continue;
                if (o == v) return above;
                if (view_visible(o)) above++;
            }
        }
    }
    return above;
}

static void window_get_geometry(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    struct winws *w = wl_resource_get_user_data(r);
    if (!w->v || !view_visible(w->v) || w->v->box.width <= 0 || w->v->box.height <= 0) {
        pac_window_workspaces_window_v1_send_geometry(r, 0, 0, 0, 0, 0);
        return;
    }
    const struct wlr_box *b = &w->v->box;
    pac_window_workspaces_window_v1_send_geometry(r, b->x, b->y, (uint32_t)b->width, (uint32_t)b->height, stack_of(w->v));
}

static const struct pac_window_workspaces_window_v1_interface window_impl = {
    .destroy = window_destroy, .move = window_move, .get_geometry = window_get_geometry,
};

static void window_resource_destroyed(struct wl_resource *r) {
    struct winws *w = wl_resource_get_user_data(r);
    wl_list_remove(&w->link);
    free(w);
}

static void send_mask(struct winws *w) {
    if (!w->v || w->sent == w->v->ws) return;
    w->sent = w->v->ws;
    pac_window_workspaces_window_v1_send_workspaces(w->res, w->sent);
}

/* The process that owns the window, or 0 when it is not known. */
static pid_t view_pid(const struct view *v) {
#ifndef NO_XWAYLAND
    if (v->xsurface) return v->xsurface->pid > 0 ? v->xsurface->pid : 0;
#endif
    pid_t pid = 0;
    if (v->toplevel && v->toplevel->base && v->toplevel->base->client)
        wl_client_get_credentials(v->toplevel->base->client->client, &pid, NULL, NULL);
    return pid > 0 ? pid : 0;
}

/* The window that a client's foreign toplevel handle is. */
static struct view *view_of_handle(struct wl_resource *handle) {
    struct view *v;
    wl_list_for_each(v, &srv.views, link) {
        if (!v->handle) continue;
        struct wl_resource *r;
        wl_resource_for_each(r, &v->handle->resources)
            if (r == handle) return v;
    }
    return NULL;
}

static void get_window(struct wl_client *client, struct wl_resource *r, uint32_t id, struct wl_resource *handle) {
    struct view *v = view_of_handle(handle);
    int n = 0;
    struct winws *o;
    wl_list_for_each(o, &objects, link) if (o->v == v && o->client == client) n++;     /* v NULL: a closed window */
    if (n >= WINDOW_WS_MAX) {
        wl_resource_post_error(r, PAC_WINDOW_WORKSPACES_V1_ERROR_TOO_MANY, "too many objects for one window");
        return;
    }
    struct winws *w = calloc(1, sizeof *w);
    struct wl_resource *res = w ? wl_resource_create(client, &pac_window_workspaces_window_v1_interface,
                                                     wl_resource_get_version(r), id) : NULL;
    if (!res) { free(w); wl_client_post_no_memory(client); return; }
    w->res = res;
    w->client = client;
    w->v = v;
    wl_list_insert(&objects, &w->link);
    wl_resource_set_implementation(res, &window_impl, w, window_resource_destroyed);
    send_mask(w);
    if (v && wl_resource_get_version(res) >= PAC_WINDOW_WORKSPACES_WINDOW_V1_PID_SINCE_VERSION && view_pid(v))
        pac_window_workspaces_window_v1_send_pid(res, (uint32_t)view_pid(v));
}

static void manager_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static const struct pac_window_workspaces_v1_interface manager_impl = {
    .destroy = manager_destroy, .get_window = get_window,
};

static void bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    (void)data;
    struct wl_resource *r = wl_resource_create(client, &pac_window_workspaces_v1_interface, version, id);
    if (!r) { wl_client_post_no_memory(client); return; }
    wl_resource_set_implementation(r, &manager_impl, NULL, NULL);
}

/* The window's workspaces may have changed: tell those that have an object for it. */
void winws_refresh(struct view *v) {
    struct winws *w;
    wl_list_for_each(w, &objects, link) if (w->v == v) send_mask(w);
}

/* The window's handle is gone: the objects stay, silent. */
void winws_view_gone(struct view *v) {
    struct winws *w;
    wl_list_for_each(w, &objects, link) if (w->v == v) w->v = NULL;
}

void winws_init(void) {
    wl_list_init(&objects);
    if (!wl_global_create(srv.display, &pac_window_workspaces_v1_interface, 3, NULL, bind))
        wlr_log(WLR_ERROR, "pac-window-workspaces: no global");
}
