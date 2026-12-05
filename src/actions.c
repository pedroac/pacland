/* What the bindings do. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/backend/session.h>

#include "server.h"
#include "i18n.h"
#include "tunables.h"


static struct output *cur_output(void) {
    if (srv.focus_output) return srv.focus_output;
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link) return o;
    return NULL;
}

static unsigned single_next(unsigned shown, int dir) {
    int first = __builtin_ctz(shown ? shown : 1);
    return 1u << ((first + dir + WS_COUNT) % WS_COUNT);
}

void action_workspace_next(struct output *o, int dir) {
    output_set_shown(o, single_next(o->shown, dir));
}

static void focus_cycle(int dir);

/* Focus the visible window beside the focused one, by where they are on the screen: the nearest
 * in that direction among those that overlap it across; of equal ones the topmost (or leftmost). */
static void focus_direction(enum direction dir) {
    struct output *o = cur_output();
    struct view *cur = srv.focused;
    if (!o) return;
    if (!cur || cur->out != o || !view_visible(cur)) { focus_cycle(1); return; }
    bool horiz = dir == DIR_LEFT || dir == DIR_RIGHT;
    struct wlr_box c = cur->box;
    struct view *v, *best = NULL;
    long best_gap = 0, best_pos = 0;
    bool best_overlap = false;
    wl_list_for_each(v, &srv.views, link) {
        if (v == cur || v->out != o || !view_visible(v) || !v->mapped || view_blocker(v)) continue;
        struct wlr_box b = v->box;
        long gap;       /* distance across the edge facing the current window; < 0 means wrong side */
        bool overlap;
        long pos;       /* the tie-break: top-most for left/right, left-most for up/down */
        if (horiz) {
            long ccx = c.x + c.width / 2, bcx = b.x + b.width / 2;
            if (dir == DIR_RIGHT ? bcx <= ccx : bcx >= ccx) continue;
            gap = dir == DIR_RIGHT ? b.x - (c.x + c.width) : c.x - (b.x + b.width);
            overlap = b.y < c.y + c.height && c.y < b.y + b.height;
            pos = b.y;
        } else {
            long ccy = c.y + c.height / 2, bcy = b.y + b.height / 2;
            if (dir == DIR_DOWN ? bcy <= ccy : bcy >= ccy) continue;
            gap = dir == DIR_DOWN ? b.y - (c.y + c.height) : c.y - (b.y + b.height);
            overlap = b.x < c.x + c.width && c.x < b.x + b.width;
            pos = b.x;
        }
        if (gap < 0) gap = 0;
        bool better = !best || (overlap && !best_overlap) ||
            (overlap == best_overlap && (gap < best_gap || (gap == best_gap && pos < best_pos)));
        if (better) { best = v; best_gap = gap; best_pos = pos; best_overlap = overlap; }
    }
    if (!best) return;
    view_focus(best, true);
    if (srv.config.focus_follows_mouse)
        wlr_cursor_warp_closest(srv.cursor, NULL, best->box.x + best->box.width / 2.0, best->box.y + best->box.height / 2.0);
}

static void focus_cycle(int dir) {
    struct output *o = cur_output();
    if (!o) return;
    int n = 0;
    struct view *v, *found = NULL;
    wl_list_for_each(v, &srv.views, link) if (v->out == o && view_visible(v)) n++;
    if (n == 0) return;
    if (!srv.focused || srv.focused->out != o || !view_visible(srv.focused)) {
        wl_list_for_each(v, &srv.views, link) if (v->out == o && view_visible(v)) { view_focus(v, true); return; }
    }
    /* step through the tiling order, wrapping */
    struct wl_list *p = &srv.focused->link;
    for (int i = 0; i < wl_list_length(&srv.views) && !found; i++) {
        p = dir > 0 ? p->next : p->prev;
        if (p == &srv.views) continue;
        v = wl_container_of(p, v, link);
        if (v->out == o && view_visible(v) && !view_blocker(v)) found = v;
    }
    if (found) {
        view_focus(found, true);
        /* the pointer stays where it is; warp it so focus-follows-mouse does not undo this */
        if (srv.config.focus_follows_mouse)
            wlr_cursor_warp_closest(srv.cursor, NULL, found->box.x + found->box.width / 2.0, found->box.y + found->box.height / 2.0);
    }
}

static void spawn_keys(void) {
    char *term = config_terminal(&srv.config);
    if (!term) { server_notify("pacland", _("No terminal found to show the shortcuts; run \"pacland --keys\"")); return; }
    char cmd[2048];
    snprintf(cmd, sizeof cmd, "%s -e sh -c '\"$0\" --keys | ${PAGER:-less}' '%s'", term, srv.self_path ? srv.self_path : "pacland");
    free(term);
    server_spawn(cmd);
}

static void move_floating(struct view *v, enum direction d, bool resize) {
    if (!v || !v->out || v->fullscreen) return;
    int dx = d == DIR_LEFT ? -MOVE_STEP : d == DIR_RIGHT ? MOVE_STEP : 0;
    int dy = d == DIR_UP ? -MOVE_STEP : d == DIR_DOWN ? MOVE_STEP : 0;
    if (!v->floating && v->out->layout != LAYOUT_FLOATING) {
        if (resize) { if (dx) tile_resize(v->out, v, true, dx); else tile_resize(v->out, v, false, dy); }
        else tiling_move(v, d);
        return;
    }
    struct wlr_box b = v->float_box;
    if (!b.width) b = v->box;
    if (resize) {
        b.width += dx;
        b.height += dy;
        if (b.width < 120) b.width = 120;
        if (b.height < 80) b.height = 80;
    } else {
        b.x += dx;
        b.y += dy;
    }
    v->float_box = b;
    arrange(v->out);
}

/* The next of size_presets for a floating window. The size is that of the whole window, border and bar
 * included, in the pixels of the screen: what a recording of the window's rectangle gets. */
static void size_preset(struct view *v) {
    if (!v || !v->out || v->fullscreen || !srv.config.n_presets) return;
    if (!v->floating && v->out->layout != LAYOUT_FLOATING) return;
    size_t i = v->preset_next % srv.config.n_presets;
    const struct size_preset *p = &srv.config.presets[i];
    struct wlr_box u = v->out->usable, now = v->float_box.width ? v->float_box : v->box;
    double scale = v->out->wlr->scale;
    bool shrunk;
    struct box b = layout_preset((struct box){ u.x, u.y, u.width, u.height }, (struct box){ now.x, now.y, now.width, now.height },
                                 p->w, p->h, p->ratio, scale, &shrunk);
    v->preset_next = i + 1;
    v->float_box = (struct wlr_box){ b.x, b.y, b.w, b.h };
    arrange(v->out);
    char size[128];
    snprintf(size, sizeof size, shrunk ? _("%d×%d (made smaller to fit the screen)") : "%d×%d",
             (int)(b.w * scale + .5), (int)(b.h * scale + .5));
    label_show(v, p->builtin ? _(p->name) : p->name, size);
}

static void focus_output_dir(enum direction d, bool move_window) {
    struct output *from = cur_output(), *to = output_in_direction(from, d);
    if (!to) return;
    if (move_window) {
        struct view *v = srv.focused;
        if (!v) return;
        view_move_to_output(v, to);
        srv.focus_output = to;
        view_focus(v, true);
    } else {
        srv.focus_output = to;
        struct view *top = view_top_visible(to);
        if (top) view_focus(top, false); else view_unfocus_all();
    }
    wlr_cursor_warp_closest(srv.cursor, NULL, to->full.x + to->full.width / 2.0, to->full.y + to->full.height / 2.0);
}

void action_run(const struct action *a) {
    struct output *o = cur_output();
    struct view *v = srv.focused;
    switch (a->type) {
    case ACT_EXEC: server_spawn(a->s); break;
    case ACT_KEY: input_send_key(config_resolve_mods(&srv.config, a->key_mods), a->key_sym); break;
    case ACT_TERMINAL: {
        char *t = config_terminal(&srv.config);
        if (t) { server_spawn(t); free(t); }
        else server_notify("pacland", _("No terminal found; set \"terminal\" in the configuration"));
        break;
    }
    case ACT_LAUNCHER: {
        char *t = config_launcher(&srv.config);
        if (t) { server_spawn(t); free(t); }
        else server_notify("pacland", _("No launcher found; set \"launcher\" in the configuration"));
        break;
    }
    case ACT_BROWSER: {
        char *t = config_browser(&srv.config);
        if (t) { server_spawn(t); free(t); }
        else server_notify("pacland", _("No browser found; set \"browser\" in the configuration"));
        break;
    }
    case ACT_FILEMANAGER: {
        char *t = config_filemanager(&srv.config);
        if (t) {
            char cmd[2048];
            snprintf(cmd, sizeof cmd, "%s \"$HOME\"", t);      /* spawned through sh */
            server_spawn(cmd);
            free(t);
        } else server_notify("pacland", _("No file manager found; set \"filemanager\" in the configuration"));
        break;
    }
    case ACT_LOCKER: {
        char *t = config_locker(&srv.config);
        if (t) { server_spawn(t); free(t); }
        else server_notify("pacland", _("No screen locker found; set \"locker\" in the configuration"));
        break;
    }
    case ACT_LOGOUT: {
        char *t = config_logout(&srv.config);
        if (t) { server_spawn(t); free(t); }
        else server_quit();            /* pacland is the session: closes the windows, then exits */
        break;
    }
    case ACT_SHUTDOWN: {
        char *t = config_shutdown(&srv.config);
        if (t) { server_spawn(t); free(t); }
        else server_notify("pacland", _("No way to shut down found; set \"shutdown\" in the configuration"));
        break;
    }
    case ACT_RESTART: {
        char *t = config_restart(&srv.config);
        if (t) { server_spawn(t); free(t); }
        else server_notify("pacland", _("No way to restart found; set \"restart\" in the configuration"));
        break;
    }
    case ACT_NOTIFICATIONS_HISTORY: {
        char *t = config_notifications_history(&srv.config);
        if (t) { server_spawn(t); free(t); }
        else server_notify("pacland", _("No notification history found; set \"notifications_history\" in the configuration"));
        break;
    }
    case ACT_KEYS: spawn_keys(); break;
    case ACT_FOCUS:
        if (a->absolute) focus_direction((enum direction)a->i);
        else focus_cycle(a->i);
        break;
    case ACT_SWAP: tiling_swap(v, a->i); break;
    case ACT_PROMOTE: tiling_promote(v); break;
    case ACT_WORKSPACE:
        if (!o) break;
        if (a->i == WSARG_ALL) output_set_shown(o, WS_ALL_MASK);
        else if (a->i == WSARG_NEXT) action_workspace_next(o, 1);
        else if (a->i == WSARG_PREV) action_workspace_next(o, -1);
        else if (a->i == WSARG_PREVIOUS) output_set_shown(o, o->prev_shown);
        else output_set_shown(o, 1u << (a->i - 1));
        break;
    case ACT_WORKSPACE_TOGGLE:
        if (o) output_set_shown(o, o->shown ^ (1u << (a->i - 1)));
        break;
    case ACT_MOVE_TO_WORKSPACE:
        if (!v || !v->out) break;
        o = v->out;
        if (a->i == WSARG_ALL) view_set_ws(v, WS_ALL_MASK);
        else if (a->i == WSARG_NEXT || a->i == WSARG_PREV) {
            unsigned target = single_next(o->shown, a->i == WSARG_NEXT ? 1 : -1);
            view_set_ws(v, target);
            output_set_shown(o, target);                 /* and show it */
            break;
        } else {
            unsigned target = 1u << (a->i - 1);
            view_set_ws(v, target);
            output_set_shown(o, target);                 /* follow the window */
            if (o->shown == target) view_focus(v, false);
            break;
        }
        output_refresh_focus(o);
        break;
    case ACT_WINDOW_WORKSPACE_TOGGLE:
        if (!v || !v->out) break;
        {
            unsigned ws = v->ws ^ (1u << (a->i - 1));
            if (ws & WS_ALL_MASK) view_set_ws(v, ws);       /* never leave none */
        }
        output_refresh_focus(v->out);
        break;
    case ACT_CLOSE: if (v) view_close(v); break;
    case ACT_MAGNIFY: if (o) output_magnify(o, a->i); break;
    case ACT_LAYOUT:
        if (!o) break;
        {
            enum layout_kind before = o->layout;
            output_set_layout(o, (enum layout_kind)a->i);
            if (o->layout == before) break;
            /* the key shows nothing by itself, so say what it did */
            server_notify_low("pacland", o->layout == LAYOUT_FLOATING ? _("Layout: floating windows")
                                       : o->layout == LAYOUT_MONOCLE ? _("Layout: one window at a time")
                                       : _("Layout: tiled windows"));
        }
        break;
    case ACT_FLOAT: if (v && !v->fullscreen) view_set_floating(v, !v->floating); break;
    case ACT_FULLSCREEN: if (v) view_set_fullscreen(v, !v->fullscreen); break;
    case ACT_SIZE_PRESET: size_preset(v); break;
    case ACT_MOVE: move_floating(v, (enum direction)a->i, false); break;
    case ACT_RESIZE: move_floating(v, (enum direction)a->i, true); break;
    case ACT_FOCUS_OUTPUT: focus_output_dir((enum direction)a->i, false); break;
    case ACT_MOVE_TO_OUTPUT: focus_output_dir((enum direction)a->i, true); break;
    case ACT_RELOAD: server_reload(); break;
    case ACT_QUIT: server_quit(); break;
    case ACT_VT: if (srv.session) wlr_session_change_vt(srv.session, (unsigned)a->i); break;
    default: break;
    }
}
