/* Integration with bars and window lists (ext-workspace, wlr-foreign-toplevel-management),
 * and idle inhibition. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>

#include "server.h"

/* ---- workspaces ---- */

void ws_update(struct output *o) {
    if (!o->ws_group) return;
    bool has_window[WS_COUNT] = { false }, urgent[WS_COUNT] = { false };
    struct view *v;
    wl_list_for_each(v, &srv.views, link) {
        if (v->out != o || !v->mapped) continue;
        for (int i = 0; i < WS_COUNT; i++)
            if (v->ws & (1u << i)) { has_window[i] = true; if (v->urgent) urgent[i] = true; }
    }
    for (int i = 0; i < WS_COUNT; i++) {
        bool active = o->shown & (1u << i);
        unsigned f = (active ? WS_F_ACTIVE : 0) | (urgent[i] ? WS_F_URGENT : 0)
                   | (!active && !has_window[i] ? WS_F_HIDDEN : 0);
        /* This runs on every arrange: a handle that did not change is not told again. */
        if (f == o->ws_flags[i]) continue;
        unsigned was = o->ws_flags[i];
        o->ws_flags[i] = f;
        struct wlr_ext_workspace_handle_v1 *w = o->ws[i];
        if ((f ^ was) & WS_F_ACTIVE) wlr_ext_workspace_handle_v1_set_active(w, active);
        if ((f ^ was) & WS_F_URGENT) wlr_ext_workspace_handle_v1_set_urgent(w, urgent[i]);
        if ((f ^ was) & WS_F_HIDDEN) wlr_ext_workspace_handle_v1_set_hidden(w, !active && !has_window[i]);
    }
}

void ws_output_added(struct output *o) {
    o->ws_group = wlr_ext_workspace_group_handle_v1_create(srv.ws_mgr, 0);
    if (!o->ws_group) return;
    wlr_ext_workspace_group_handle_v1_output_enter(o->ws_group, o->wlr);
    for (int i = 0; i < WS_COUNT; i++) {
        char id[96], name[8];
        snprintf(id, sizeof id, "%s-%d", o->wlr->name, i + 1);
        snprintf(name, sizeof name, "%d", i + 1);
        o->ws[i] = wlr_ext_workspace_handle_v1_create(srv.ws_mgr, id,
            EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_ACTIVATE | EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_DEACTIVATE);
        o->ws[i]->data = o;
        wlr_ext_workspace_handle_v1_set_name(o->ws[i], name);
        wlr_ext_workspace_handle_v1_set_group(o->ws[i], o->ws_group);
    }
    ws_update(o);
}

void ws_output_removed(struct output *o) {
    for (int i = 0; i < WS_COUNT; i++)
        if (o->ws[i]) { wlr_ext_workspace_handle_v1_destroy(o->ws[i]); o->ws[i] = NULL; }
    if (o->ws_group) { wlr_ext_workspace_group_handle_v1_destroy(o->ws_group); o->ws_group = NULL; }
}

static void on_ws_commit(struct wl_listener *l, void *data) {
    (void)l;
    if (srv.locked) return;                 /* the lock screen owns the session */
    struct wlr_ext_workspace_v1_commit_event *ev = data;
    struct wlr_ext_workspace_v1_request *req;
    wl_list_for_each(req, ev->requests, link) {
        struct wlr_ext_workspace_handle_v1 *w;
        if (req->type == WLR_EXT_WORKSPACE_V1_REQUEST_ACTIVATE) w = req->activate.workspace;
        else if (req->type == WLR_EXT_WORKSPACE_V1_REQUEST_DEACTIVATE) w = req->deactivate.workspace;
        else continue;
        if (!w || !w->data) continue;
        struct output *o = w->data;
        int idx = -1;
        for (int i = 0; i < WS_COUNT; i++) if (o->ws[i] == w) idx = i;
        if (idx < 0) continue;
        unsigned bit = 1u << idx;
        if (req->type == WLR_EXT_WORKSPACE_V1_REQUEST_ACTIVATE) {
            /* show it alone and focus it */
            srv.focus_output = o;
            if (o->shown == bit) output_refresh_focus(o);
            else output_set_shown(o, bit);
        } else if (o->shown & ~bit) {
            output_set_shown(o, o->shown & ~bit);
        }
    }
}

/* ---- window list ---- */

static void on_fh_activate(struct wl_listener *l, void *data) {
    (void)data;
    if (srv.locked) return;
    struct view *v = wl_container_of(l, v, fh_activate);
    if (!v->mapped || !v->out) return;
    srv.focus_output = v->out;
    if (!view_visible(v)) output_set_shown(v->out, v->ws);     /* show its workspaces */
    view_focus(v, true);
}

static void on_fh_close(struct wl_listener *l, void *data) {
    (void)data;
    if (srv.locked) return;
    struct view *v = wl_container_of(l, v, fh_close);
    view_close(v);
}

static void on_fh_ignore(struct wl_listener *l, void *data) { (void)l; (void)data; }

static void on_fh_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct view *v = wl_container_of(l, v, fh_destroy);
    wl_list_remove(&v->fh_activate.link);
    wl_list_remove(&v->fh_close.link);
    wl_list_remove(&v->fh_fullscreen.link);
    wl_list_remove(&v->fh_destroy.link);
    winws_view_gone(v);
    v->handle = NULL;
}

void toplevel_handle_create(struct view *v) {
    if (v->handle) return;
    v->handle = wlr_foreign_toplevel_handle_v1_create(srv.toplevel_mgr);
    if (!v->handle) return;
    v->fh_activate.notify = on_fh_activate;
    wl_signal_add(&v->handle->events.request_activate, &v->fh_activate);
    v->fh_close.notify = on_fh_close;
    wl_signal_add(&v->handle->events.request_close, &v->fh_close);
    v->fh_fullscreen.notify = on_fh_ignore;     /* other requests are ignored */
    wl_signal_add(&v->handle->events.request_fullscreen, &v->fh_fullscreen);
    v->fh_destroy.notify = on_fh_destroy;
    wl_signal_add(&v->handle->events.destroy, &v->fh_destroy);
    toplevel_handle_update(v);
}

void toplevel_handle_update(struct view *v) {
    struct wlr_foreign_toplevel_handle_v1 *h = v->handle;
    if (!h) return;
    winws_refresh(v);
    wlr_foreign_toplevel_handle_v1_set_title(h, view_title(v));
    wlr_foreign_toplevel_handle_v1_set_app_id(h, view_app_id(v));
    wlr_foreign_toplevel_handle_v1_set_activated(h, srv.focused == v);
    wlr_foreign_toplevel_handle_v1_set_fullscreen(h, v->fullscreen);
    struct wlr_output *want = v->out ? v->out->wlr : NULL;
    bool found = false;
    struct wlr_foreign_toplevel_handle_v1_output *e, *tmp;
    wl_list_for_each_safe(e, tmp, &h->outputs, link) {
        if (e->output == want) found = true;
        else wlr_foreign_toplevel_handle_v1_output_leave(h, e->output);
    }
    if (want && !found) wlr_foreign_toplevel_handle_v1_output_enter(h, want);
}

void toplevel_handle_destroy(struct view *v) {
    if (v->handle) wlr_foreign_toplevel_handle_v1_destroy(v->handle);
}

/* ---- idle inhibit: an inhibitor counts only while its surface is visible ---- */

struct inhibitor {
    struct wl_list link;
    struct wlr_idle_inhibitor_v1 *wlr;
    struct wl_listener destroy;
};

void server_update_idle_inhibit(void) {
    if (!srv.idle) return;
    bool inhibit = false;
    struct inhibitor *i;
    wl_list_for_each(i, &srv.inhibitors, link) {
        struct wlr_surface *s = i->wlr->surface;
        struct view *v = view_from_surface(s);
        if (v) { inhibit |= view_visible(v); continue; }
        struct wlr_surface *root = wlr_surface_get_root_surface(s);
        struct wlr_layer_surface_v1 *ls = root ? wlr_layer_surface_v1_try_from_wlr_surface(root) : NULL;
        if (ls) inhibit |= ls->surface->mapped;
    }
    wlr_idle_notifier_v1_set_inhibited(srv.idle, inhibit);
}

static void on_inhibitor_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct inhibitor *i = wl_container_of(l, i, destroy);
    wl_list_remove(&i->destroy.link);
    wl_list_remove(&i->link);
    free(i);
    server_update_idle_inhibit();
}

static void on_new_inhibitor(struct wl_listener *l, void *data) {
    (void)l;
    struct inhibitor *i = calloc(1, sizeof *i);
    if (!i) return;
    i->wlr = data;
    i->destroy.notify = on_inhibitor_destroy;
    wl_signal_add(&i->wlr->events.destroy, &i->destroy);
    wl_list_insert(&srv.inhibitors, &i->link);
    server_update_idle_inhibit();
}

/* ---- sandboxed clients: they do not see the protocols that watch or drive the desktop ---- */

/* A client that connected through a wp-security-context socket (Flatpak and the like) is sandboxed.
 * These globals let a client capture the screen, read the clipboard, type, run the window and
 * workspace lists, change the outputs or take over the panels and the lock. */
static const char *const privileged[] = {
    "zwlr_screencopy_manager_v1", "ext_image_copy_capture_manager_v1", "zwlr_export_dmabuf_manager_v1",
    "zwlr_data_control_manager_v1", "ext_data_control_manager_v1",
    "zwp_virtual_keyboard_manager_v1", "zwlr_virtual_pointer_manager_v1",
    "zwlr_gamma_control_manager_v1", "zwlr_output_manager_v1", "zwlr_output_power_manager_v1",
    "zwlr_foreign_toplevel_manager_v1", "ext_foreign_toplevel_list_v1", "ext_workspace_manager_v1",
    "zwlr_layer_shell_v1", "ext_session_lock_manager_v1", "wp_security_context_manager_v1",
    "zwp_input_method_manager_v2", "ext_idle_notifier_v1", "pac_drop_zones_v1", "pac_window_workspaces_v1",
};

static bool global_visible(const struct wl_client *client, const struct wl_global *global, void *data) {
    (void)data;
    if (!srv.security_mgr || !wlr_security_context_manager_v1_lookup_client(srv.security_mgr, client)) return true;
    const char *name = wl_global_get_interface(global)->name;
    for (size_t i = 0; i < sizeof privileged / sizeof *privileged; i++)
        if (!strcmp(name, privileged[i])) return false;
    return true;
}

void protocols_init(void) {
    srv.security_mgr = wlr_security_context_manager_v1_create(srv.display);
    wl_display_set_global_filter(srv.display, global_visible, NULL);
    wl_list_init(&srv.inhibitors);
    srv.ws_commit.notify = on_ws_commit;
    wl_signal_add(&srv.ws_mgr->events.commit, &srv.ws_commit);
    srv.new_idle_inhibitor.notify = on_new_inhibitor;
    wl_signal_add(&srv.idle_inhibit->events.new_inhibitor, &srv.new_idle_inhibitor);
}
