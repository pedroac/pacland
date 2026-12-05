/* wlr-layer-shell (panels, launchers, wallpapers) and ext-session-lock. */
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/util/log.h>

#include "server.h"
#include "tunables.h"

static const enum layer layer_map[4] = { LYR_BG, LYR_BOTTOM, LYR_TOP, LYR_OVERLAY };

/* ---- arranging: the reservation of space happens here, on map, commit and removal ---- */

void layer_arrange(struct output *o) {
    struct wlr_box full = o->full, usable = o->full;
    /* Two passes, as sway does: the surfaces that reserve space go first, on every layer, so that
     * the others (an overlay of notifications, say) are placed in what is left, not over a bar. */
    for (int pass = 0; pass < 2; pass++) {
        for (int layer = 3; layer >= 0; layer--) {
            struct layer_surface *s;
            wl_list_for_each(s, &o->layer_surfaces[layer], link) {
                if (!s->wlr->initialized) continue;
                bool reserves = s->wlr->current.exclusive_zone > 0;
                if (reserves != (pass == 0)) continue;
                wlr_scene_layer_surface_v1_configure(s->scene, &full, &usable);
            }
        }
    }
    if (memcmp(&usable, &o->usable, sizeof usable)) {
        o->usable = usable;
        arrange(o);
    }
}

/* ---- the menu of an empty workspace (empty_workspace_menu) ---- */

static pid_t menu_group = -1;     /* the process group of the menu pacland started, -1 = none */
static bool menu_unwanted;        /* the menu is to be closed, but has no surface yet: it is closed when it makes one */
static bool menu_dismissed;       /* the menu went away by itself (Escape) on empty workspaces: do not start it again until a window is shown */
static struct wl_event_source *menu_timer;

static bool output_is_empty(struct output *o) {
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->out == o && view_visible(v)) return false;
    return true;
}

/* A menu that is gone and was not closed by us was dismissed by the person. */
static void menu_check_dismissed(void) {
    if (menu_group > 0 && kill(-menu_group, 0) != 0) {
        menu_group = -1;
        if (!menu_unwanted) menu_dismissed = true;
        menu_unwanted = false;
    }
}

static void menu_start(void) {
    char *cmd = config_empty_workspace_menu(&srv.config);
    if (cmd) menu_group = server_spawn_group(cmd);
    free(cmd);
}

/* The workspace has stayed empty for EMPTY_MENU_DELAY_MS: now start the menu. */
static int on_menu_timer(void *data) {
    (void)data;
    struct output *o = srv.focus_output;
    if (!o || srv.quitting || srv.locked || !output_is_empty(o)) return 0;
    menu_check_dismissed();
    if (menu_group > 0 || menu_dismissed) return 0;
    menu_start();
    return 0;
}

static pid_t surface_group(struct wlr_layer_surface_v1 *ls) {
    pid_t pid;
    wl_client_get_credentials(wl_resource_get_client(ls->resource), &pid, NULL, NULL);
    return getpgid(pid);
}

/* Ask the menu we started to go (a layer surface is told "closed"). The surface is found by its client's
 * process group, so any menu program can be closed, and a program that is not ours never is. A menu that is
 * still starting has no surface: it is closed when it makes one (menu_refuse). */
static void menu_close(void) {
    menu_check_dismissed();
    if (menu_group <= 0) return;
    bool closed = false;
    struct output *out;
    wl_list_for_each(out, &srv.outputs, link)
        for (int layer = 0; layer < 4; layer++) {
            struct layer_surface *s, *tmp;
            wl_list_for_each_safe(s, tmp, &out->layer_surfaces[layer], link) {
                if (surface_group(s->wlr) != menu_group) continue;
                wlr_layer_surface_v1_destroy(s->wlr);
                closed = true;
            }
        }
    menu_unwanted = !closed;
    if (closed) menu_group = -1;
}

/* A new layer surface of a menu that was closed before it had one: it is closed at once. */
static bool menu_refuse(struct wlr_layer_surface_v1 *ls) {
    if (!menu_unwanted || surface_group(ls) != menu_group) return false;
    menu_unwanted = false;
    menu_group = -1;
    wlr_layer_surface_v1_destroy(ls);
    return true;
}

static void menu_wait(int ms) {
    if (!menu_timer) menu_timer = wl_event_loop_add_timer(srv.loop, on_menu_timer, NULL);
    if (menu_timer) wl_event_source_timer_update(menu_timer, ms);      /* every call restarts the wait */
}

/* A window opened: the person got what they wanted, so the menu goes, and the next empty workspace may
 * show it again. */
void layer_empty_menu_window(struct output *o) {
    if (o != srv.focus_output) return;
    if (menu_timer) wl_event_source_timer_update(menu_timer, 0);
    menu_close();                   /* first: a menu that started the window and exited is not a dismissal */
    menu_dismissed = false;
}

/* Shown a workspace without windows, or its last window closed: start the menu after a wait, so that
 * passing through empty workspaces, or a program replacing its window, opens nothing; one with windows:
 * close it at once. */
static void empty_menu_update(struct output *o, int wait_ms) {
    if (o != srv.focus_output) return;
    if (srv.quitting) return;
    if (output_is_empty(o)) {
        menu_check_dismissed();
        menu_unwanted = false;      /* one still starting is wanted again */
        menu_wait(wait_ms);
        return;
    }
    if (menu_timer) wl_event_source_timer_update(menu_timer, 0);
    menu_close();
    menu_dismissed = false;
}

void layer_empty_menu(struct output *o) { empty_menu_update(o, EMPTY_MENU_DELAY_MS); }
void layer_empty_menu_last_closed(struct output *o) { empty_menu_update(o, EMPTY_MENU_CLOSE_DELAY_MS); }

struct layer_surface *layer_exclusive_focus(void) {
    struct layer_surface *s = srv.layer_kb;
    if (s && s->mapped && s->wlr->current.keyboard_interactive != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) return s;
    return NULL;
}

void layer_focus_return(void) {
    struct layer_surface *s = srv.layer_kb;
    if (s && s->wlr->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
        srv.layer_kb = NULL;
        focus_update_keyboard();
    }
}

void layer_click(struct wlr_surface *surface) {
    struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(surface);
    if (!ls || !ls->data) return;
    struct layer_surface *s = ls->data;
    if (s->mapped && ls->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
        srv.layer_kb = s;
        focus_update_keyboard();
    }
}

static void take_focus_if_wanted(struct layer_surface *s) {
    enum zwlr_layer_shell_v1_layer l = s->wlr->current.layer;
    if (s->mapped && s->wlr->current.keyboard_interactive == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
        (l == ZWLR_LAYER_SHELL_V1_LAYER_TOP || l == ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY)) {
        srv.layer_kb = s;
        focus_update_keyboard();
    }
}

/* ---- listeners ---- */

static void on_map(struct wl_listener *l, void *data) {
    (void)data;
    struct layer_surface *s = wl_container_of(l, s, map);
    s->mapped = true;
    if (s->out) {
        layer_arrange(s->out);
        if (srv.fractional) wlr_fractional_scale_v1_notify_scale(s->wlr->surface, s->out->wlr->scale);
    }
    take_focus_if_wanted(s);
    server_update_idle_inhibit();
}

static void on_unmap(struct wl_listener *l, void *data) {
    (void)data;
    struct layer_surface *s = wl_container_of(l, s, unmap);
    s->mapped = false;
    if (srv.layer_kb == s) {
        srv.layer_kb = NULL;
        focus_update_keyboard();
    }
    if (s->out) layer_arrange(s->out);
    cursor_refresh();
    server_update_idle_inhibit();
}

static void on_commit(struct wl_listener *l, void *data) {
    (void)data;
    struct layer_surface *s = wl_container_of(l, s, commit);
    if (!s->out || !s->wlr->initialized) return;
    /* the layer may have changed */
    struct wlr_scene_tree *want = srv.layer[layer_map[s->wlr->current.layer]];
    if (s->scene->tree->node.parent != want) {
        wlr_scene_node_reparent(&s->scene->tree->node, want);
        wl_list_remove(&s->link);
        wl_list_insert(&s->out->layer_surfaces[s->wlr->current.layer], &s->link);
    }
    /* A plain buffer commit (a clock redrawing, say) changes nothing about the layout. Arranging
     * reconfigures every layer surface on the output, so doing it here made each frame of one
     * surface (pacpeek) wake the others (pacbar) with a configure. */
    if (s->wlr->initial_commit || s->wlr->current.committed) layer_arrange(s->out);
    if (s->mapped) take_focus_if_wanted(s);
}

static void on_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct layer_surface *s = wl_container_of(l, s, destroy);
    struct output *o = s->out;
    wl_list_remove(&s->map.link);
    wl_list_remove(&s->unmap.link);
    wl_list_remove(&s->commit.link);
    wl_list_remove(&s->destroy.link);
    wl_list_remove(&s->new_popup.link);
    wl_list_remove(&s->link);
    dropzones_surface_destroyed(s);
    if (srv.layer_kb == s) {
        srv.layer_kb = NULL;
        focus_update_keyboard();
    }
    wlr_scene_node_destroy(&s->popups->node);
    free(s);
    if (o) layer_arrange(o);       /* the space it reserved is free again */
}

static void on_new_popup(struct wl_listener *l, void *data) {
    struct layer_surface *s = wl_container_of(l, s, new_popup);
    struct wlr_xdg_popup *popup = data;
    popup->base->data = wlr_scene_xdg_surface_create(s->popups, popup->base);
    popup_keep_on_screen(popup, s->scene->tree, s->out);
}

static void on_new_layer_surface(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_layer_surface_v1 *ls = data;
    if (!ls->output) ls->output = srv.focus_output ? srv.focus_output->wlr : NULL;
    if (!ls->output) {
        wlr_layer_surface_v1_destroy(ls);
        return;
    }
    if (menu_refuse(ls)) return;
    struct layer_surface *s = calloc(1, sizeof *s);
    if (!s) { wlr_layer_surface_v1_destroy(ls); return; }
    s->wlr = ls;
    s->out = ls->output->data;
    if (!s->out) { free(s); wlr_layer_surface_v1_destroy(ls); return; }
    ls->data = s;
    int layer = ls->pending.layer;
    s->scene = wlr_scene_layer_surface_v1_create(srv.layer[layer_map[layer]], ls);
    s->popups = wlr_scene_tree_create(srv.layer[LYR_OVERLAY]);
    wl_list_insert(s->out->layer_surfaces[layer].prev, &s->link);

    s->map.notify = on_map;         wl_signal_add(&ls->surface->events.map, &s->map);
    s->unmap.notify = on_unmap;     wl_signal_add(&ls->surface->events.unmap, &s->unmap);
    s->commit.notify = on_commit;   wl_signal_add(&ls->surface->events.commit, &s->commit);
    s->destroy.notify = on_destroy; wl_signal_add(&ls->events.destroy, &s->destroy);
    s->new_popup.notify = on_new_popup; wl_signal_add(&ls->events.new_popup, &s->new_popup);
}

void layer_init(void) {
    srv.new_layer_surface.notify = on_new_layer_surface;
    wl_signal_add(&srv.layer_shell->events.new_surface, &srv.new_layer_surface);
}

/* ---- session lock: while locked, only the lock surfaces see input and the windows are hidden ---- */

static struct wl_listener lock_new_surface, lock_unlock, lock_destroy;

static void lock_set_visible(bool locked) {
    for (int i = 0; i < LYR_LOCK; i++) wlr_scene_node_set_enabled(&srv.layer[i]->node, !locked);
    wlr_scene_node_set_enabled(&srv.layer[LYR_LOCK]->node, locked);
}

static bool lock_sent;   /* "locked" went out for this lock: it is said once */

/* The locker is told the screen is locked once every output shows a lock surface. */
static void lock_check_done(void) {
    if (!srv.lock || lock_sent) return;
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link) if (!o->lock_surface || !o->lock_surface->surface->mapped) return;
    lock_sent = true;
    wlr_session_lock_v1_send_locked(srv.lock);
}

void lock_output_added(struct output *o) {
    if (!srv.locked || o->lock_bg) return;
    float black[4] = { 0, 0, 0, 1 };
    o->lock_bg = wlr_scene_rect_create(srv.layer[LYR_LOCK], o->full.width, o->full.height, black);
    wlr_scene_node_set_position(&o->lock_bg->node, o->full.x, o->full.y);
}

struct lock_surface {
    struct wlr_session_lock_surface_v1 *wlr;
    struct wlr_scene_tree *tree;
    struct wl_listener destroy, map;
};

/* The output a lock surface is on, NULL if it was unplugged (its struct output is gone, so it is not kept). */
static struct output *lock_surface_output(const struct wlr_session_lock_surface_v1 *ws) {
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link) if (o->lock_surface == ws) return o;
    return NULL;
}

static void on_lock_surface_map(struct wl_listener *l, void *data) {
    (void)data;
    struct lock_surface *ls = wl_container_of(l, ls, map);
    struct output *out = lock_surface_output(ls->wlr);
    srv.focus_output = out ? out : srv.focus_output;
    focus_update_keyboard();
    lock_check_done();
}

static void on_lock_surface_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct lock_surface *ls = wl_container_of(l, ls, destroy);
    struct output *out = lock_surface_output(ls->wlr);
    if (out) out->lock_surface = NULL;
    wl_list_remove(&ls->destroy.link);
    wl_list_remove(&ls->map.link);
    free(ls);
    focus_update_keyboard();
}

static void on_lock_new_surface(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_session_lock_surface_v1 *ws = data;
    struct output *o = ws->output ? ws->output->data : NULL;
    if (!o) return;
    struct lock_surface *ls = calloc(1, sizeof *ls);
    if (!ls) return;
    ls->wlr = ws;
    o->lock_surface = ws;
    ls->tree = wlr_scene_subsurface_tree_create(srv.layer[LYR_LOCK], ws->surface);
    wlr_scene_node_set_position(&ls->tree->node, o->full.x, o->full.y);
    wlr_session_lock_surface_v1_configure(ws, o->full.width, o->full.height);
    ls->destroy.notify = on_lock_surface_destroy;
    wl_signal_add(&ws->events.destroy, &ls->destroy);
    ls->map.notify = on_lock_surface_map;
    wl_signal_add(&ws->surface->events.map, &ls->map);
}

static void lock_end(bool unlocked) {
    wl_list_remove(&lock_new_surface.link);
    wl_list_remove(&lock_unlock.link);
    wl_list_remove(&lock_destroy.link);
    srv.lock = NULL;
    if (!unlocked) return;     /* the locker died: the screen stays locked until another one takes over */
    srv.locked = false;
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link) {
        if (o->lock_bg) { wlr_scene_node_destroy(&o->lock_bg->node); o->lock_bg = NULL; }
        o->lock_surface = NULL;
    }
    lock_set_visible(false);
    struct view *v = srv.focus_output ? view_top_visible(srv.focus_output) : NULL;
    if (v) view_focus(v, false); else focus_update_keyboard();
    cursor_refresh();
}

static void on_lock_unlock(struct wl_listener *l, void *data) { (void)l; (void)data; lock_end(true); }
static void on_lock_destroy(struct wl_listener *l, void *data) { (void)l; (void)data; lock_end(false); }

static void on_new_lock(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_session_lock_v1 *lock = data;
    if (srv.lock) {
        wlr_session_lock_v1_destroy(lock);
        return;
    }
    srv.lock = lock;
    lock_sent = false;
    srv.locked = true;
    if (srv.mode != CUR_NORMAL) cursor_end_grab();
    lock_set_visible(true);
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link) lock_output_added(o);
    wlr_seat_pointer_notify_clear_focus(srv.seat);
    wl_signal_add(&lock->events.new_surface, &lock_new_surface);
    lock_new_surface.notify = on_lock_new_surface;
    lock_unlock.notify = on_lock_unlock;
    wl_signal_add(&lock->events.unlock, &lock_unlock);
    lock_destroy.notify = on_lock_destroy;
    wl_signal_add(&lock->events.destroy, &lock_destroy);
    focus_update_keyboard();
    lock_check_done();
}

void lock_init(void) {
    srv.new_lock.notify = on_new_lock;
    wl_signal_add(&srv.lock_mgr->events.new_lock, &srv.new_lock);
    wlr_scene_node_set_enabled(&srv.layer[LYR_LOCK]->node, false);
}
