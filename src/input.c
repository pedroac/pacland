/* Keyboard, pointer, bindings, and the pointer grabs (move, resize, rearrange, edge resize). */
#include <linux/input-event-codes.h>
#include <libinput.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wlr/backend/libinput.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/wlr_tablet_tool.h>
#include "tablet.h"
#include <wlr/types/wlr_tablet_v2.h>
#include <wlr/types/wlr_tablet_pad.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/util/log.h>

#include "server.h"
#include "i18n.h"
#include "keyfilter.h"
#include "tunables.h"

#define MIN_RESIZE_H 80
#define BORDER_GRAB_OUT 8        /* the border of a floating window can be grabbed this far outside it */
#define BORDER_GRAB_IN 6         /* and at least this far inside it */
#define BORDER_CORNER 16         /* and this far along it from a corner, to resize both ways */

static struct view *hover_view;            /* the view whose bar the pointer is over */
static struct view *press_close;           /* a press on a close button, waiting for the release */
static struct view *last_click_view;
static uint32_t last_click_time;
static uint32_t consumed_keys[32];
static int n_consumed;
static struct keyfilter kfilter;           /* slow, bounce and sticky keys; all off unless the configuration says */
static struct keyboard *filter_kb;         /* the keyboard that last had a key: where a key that waited is acted on */
static bool mod_alone;                     /* the modifier key went down with nothing else held, and nothing since */

/* ---- modifiers ---- */

/* The keyboard of the seat, as ours: with its own state of the keys that count, if the filter is on. */
static struct keyboard *seat_keyboard(void) {
    struct wlr_keyboard *wk = wlr_seat_get_keyboard(srv.seat);
    struct keyboard *kb;
    wl_list_for_each(kb, &srv.keyboards, link)
        if (kb->wlr == wk) return kb;
    return NULL;
}

static unsigned current_mods(void) {
    struct wlr_keyboard *kb = wlr_seat_get_keyboard(srv.seat);
    if (!kb) return 0;
    struct keyboard *ours = kf_active(&kfilter) ? seat_keyboard() : NULL;
    if (ours && ours->fstate) {                 /* what counts, with the held modifiers of sticky keys */
        struct xkb_state *s = ours->fstate;
        unsigned t = 0;
        if (xkb_state_mod_name_is_active(s, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0) t |= MODB_SHIFT;
        if (xkb_state_mod_name_is_active(s, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0) t |= MODB_CTRL;
        if (xkb_state_mod_name_is_active(s, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0) t |= MODB_ALT;
        if (xkb_state_mod_name_is_active(s, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0) t |= MODB_SUPER;
        return t;
    }
    uint32_t m = wlr_keyboard_get_modifiers(kb), r = 0;
    if (m & WLR_MODIFIER_SHIFT) r |= MODB_SHIFT;
    if (m & WLR_MODIFIER_CTRL) r |= MODB_CTRL;
    if (m & WLR_MODIFIER_ALT) r |= MODB_ALT;
    if (m & WLR_MODIFIER_LOGO) r |= MODB_SUPER;
    return r;
}

/* Is this one of the two keys of the configured modifier? */
static bool is_mod_key(struct wlr_keyboard *kb, uint32_t keycode) {
    xkb_keysym_t s = xkb_state_key_get_one_sym(kb->xkb_state, keycode);
    switch (srv.config.mod) {
    case MOD_SUPER: return s == XKB_KEY_Super_L || s == XKB_KEY_Super_R;
    case MOD_ALT: return s == XKB_KEY_Alt_L || s == XKB_KEY_Alt_R;
    case MOD_CTRL: return s == XKB_KEY_Control_L || s == XKB_KEY_Control_R;
    case MOD_SHIFT: return s == XKB_KEY_Shift_L || s == XKB_KEY_Shift_R;
    }
    return false;
}

/* ---- cursor image ---- */

void cursor_set_name(const char *name) {
    if (srv.cursor_name && !strcmp(srv.cursor_name, name)) return;
    srv.cursor_name = name;
    wlr_cursor_set_xcursor(srv.cursor, srv.xcursor, name);
}

static void cursor_default(void) {
    srv.cursor_name = NULL;      /* force: a client may have set its own image */
    cursor_set_name("default");
}

/* ---- what is under the pointer ---- */

struct hit {
    struct wlr_scene_node *node;
    struct wlr_surface *surface;
    double sx, sy;
    struct view *view;
    int layer;               /* LYR_*, or -1 */
};

static void hit_test(double x, double y, struct hit *h) {
    memset(h, 0, sizeof *h);
    h->layer = -1;
    h->node = wlr_scene_node_at(&srv.scene->tree.node, x, y, &h->sx, &h->sy);
    if (!h->node) return;
    if (h->node->type == WLR_SCENE_NODE_BUFFER) {
        struct wlr_scene_buffer *sb = wlr_scene_buffer_from_node(h->node);
        struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(sb);
        if (ss) h->surface = ss->surface;
    }
    h->view = view_at_node(h->node);
    if (h->surface && h->view && view_blocker(h->view)) h->surface = NULL;     /* its modal window holds it */
    for (struct wlr_scene_node *n = h->node; n && h->layer < 0; n = n->parent ? &n->parent->node : NULL)
        for (int i = 0; i < LYR_COUNT; i++)
            if (n->parent == srv.layer[i]) { h->layer = i; break; }
}

/* ---- grabs ---- */

static void preview_hide(void) {
    if (srv.preview) wlr_scene_node_set_enabled(&srv.preview->node, false);
    srv.drop_ok = false;
}

static void preview_show(struct wlr_box b) {
    if (!srv.preview) {
        float c[4] = { 0, 0, 0, 0 };
        srv.preview = wlr_scene_rect_create(srv.layer[LYR_DRAG], 1, 1, c);
    }
    struct theme_color pc;
    theme_preview(&pc);
    float col[4] = { pc.r, pc.g, pc.b, pc.a };
    wlr_scene_rect_set_color(srv.preview, col);
    wlr_scene_rect_set_size(srv.preview, b.width, b.height);
    wlr_scene_node_set_position(&srv.preview->node, b.x, b.y);
    wlr_scene_node_set_enabled(&srv.preview->node, true);
}

/* Over a workspace button of a panel (dropzones.c) the preview covers the button: releasing moves the window there. */
static bool zone_hover(void) {
    struct output *o;
    int ws;
    struct wlr_box b;
    if (!dropzone_at(srv.cursor->x, srv.cursor->y, &o, &ws, &b)) return false;
    preview_show(b);
    srv.drop_ok = false;
    return true;
}

static void drop_on_workspace(struct view *v, struct output *o, int ws) {
    unsigned bit = 1u << ws;
    if (v->out != o) view_move_to_output(v, o);
    view_set_ws(v, bit);
    srv.focus_output = o;
    if (o->shown == bit) output_refresh_focus(o);
    else output_set_shown(o, bit);
    view_focus(v, true);
}

void cursor_begin_move(struct view *v, enum cursor_mode mode) {
    if (!v || !v->mapped || v->fullscreen) return;
    /* moving a tiled window swaps/rearranges it; it never becomes floating */
    if (mode == CUR_MOVE && view_tiled(v)) mode = CUR_REARRANGE;
    else if (mode == CUR_REARRANGE && !view_tiled(v)) mode = CUR_MOVE;
    if (mode == CUR_MOVE || mode == CUR_RESIZE) {
        /* resizing a tiled window still makes it floating first */
        if (!v->floating && !(v->out && v->out->layout == LAYOUT_FLOATING)) view_set_floating(v, true);
        view_raise(v);
    }
    srv.mode = mode;
    srv.grab_view = v;
    srv.grab_edges = 0;
    srv.grab_x = srv.cursor->x - v->box.x;
    srv.grab_y = srv.cursor->y - v->box.y;
    srv.grab_box = v->box;
    wlr_seat_pointer_notify_clear_focus(srv.seat);
    if (mode == CUR_RESIZE) {
        cursor_set_name("se-resize");
        wlr_cursor_warp_closest(srv.cursor, NULL, v->box.x + v->box.width, v->box.y + v->box.height);
    } else cursor_set_name("grabbing");
}

/* A floating window whose border is under the pointer, and the sides it would resize. A side the client
 * cannot change (minimum size = maximum size) is left out. */
static struct view *border_at(const struct hit *h, double x, double y, unsigned *edges) {
    if (srv.locked || srv.mode != CUR_NORMAL || h->layer > LYR_FLOAT) return NULL;
    struct view *v;
    wl_list_for_each(v, &srv.fstack, flink) {
        if (!view_visible(v) || v->fullscreen || view_tiled(v) || (h->view && h->view != v)) continue;
        int bw = theme_border_width();
        if (bw < BORDER_GRAB_IN) bw = BORDER_GRAB_IN;
        struct box b = { v->box.x, v->box.y, v->box.width, v->box.height };
        unsigned m = box_border_edges(&b, bw, BORDER_GRAB_OUT, BORDER_CORNER, (int)x, (int)y);
        if (view_fixed_width(v)) m &= ~(EDGE_L | EDGE_R);
        if (view_fixed_height(v)) m &= ~(EDGE_T | EDGE_B);
        if (!m) continue;
        *edges = m;
        return v;
    }
    return NULL;
}

static const char *border_cursor(unsigned e) {
    static const char *names[16] = {   /* every combination of the four edges: two opposite ones can be set on a small window */
        [EDGE_L] = "w-resize", [EDGE_R] = "e-resize", [EDGE_T] = "n-resize", [EDGE_B] = "s-resize",
        [EDGE_L | EDGE_T] = "nw-resize", [EDGE_R | EDGE_T] = "ne-resize",
        [EDGE_L | EDGE_B] = "sw-resize", [EDGE_R | EDGE_B] = "se-resize",
    };
    return names[e & 15] ? names[e & 15] : "default";
}

static void begin_border_resize(struct view *v, unsigned edges) {
    view_focus(v, true);
    view_raise(v);
    srv.mode = CUR_RESIZE;
    srv.grab_view = v;
    srv.grab_edges = edges;
    srv.grab_x = srv.cursor->x - v->box.x;
    srv.grab_y = srv.cursor->y - v->box.y;
    srv.grab_box = v->box;
    wlr_seat_pointer_notify_clear_focus(srv.seat);
    cursor_set_name(border_cursor(edges));
}

static const char *edge_cursor(const struct tedge *e, int n) {
    if (n > 1) return "move";
    return e[0].cols ? "col-resize" : "row-resize";
}

static void begin_edge(const struct tedge *hit, int n, struct output *o) {
    srv.mode = CUR_EDGE;
    srv.n_tedge = n;
    for (int i = 0; i < n; i++) srv.tedge[i] = hit[i];
    srv.tedge_out = o;
    wlr_seat_pointer_notify_clear_focus(srv.seat);
}

void cursor_end_grab(void) {
    enum cursor_mode mode = srv.mode;
    struct view *v = srv.grab_view;
    srv.mode = CUR_NORMAL;
    srv.grab_view = NULL;
    bar_settle();
    struct output *zo;
    int zws;
    struct wlr_box zb;
    if ((mode == CUR_MOVE || mode == CUR_REARRANGE) && v && v->mapped && v->out && !srv.locked &&
        dropzone_at(srv.cursor->x, srv.cursor->y, &zo, &zws, &zb)) {
        preview_hide();
        drop_on_workspace(v, zo, zws);
        srv.tedge_out = NULL;
        cursor_refresh();
        return;
    }
    if (mode == CUR_REARRANGE && v && v->mapped && srv.drop_ok && v->out) {
        int x = (int)srv.cursor->x, y = (int)srv.cursor->y;
        preview_hide();
        tiling_apply_drop(v->out, v, x, y);
    } else preview_hide();
    if ((mode == CUR_MOVE || mode == CUR_RESIZE) && v && v->mapped) {
        /* it belongs to the output where its middle is */
        struct output *o = output_at(v->box.x + v->box.width / 2, v->box.y + v->box.height / 2);
        if (o && o != v->out) view_move_to_output(v, o);
        else if (v->out) arrange(v->out);
    }
    srv.tedge_out = NULL;
    cursor_refresh();
}

static void grab_motion(void) {
    double x = srv.cursor->x, y = srv.cursor->y;
    struct view *v = srv.grab_view;
    switch (srv.mode) {
    case CUR_MOVE:
        if (!v) return;
        v->float_box.x = (int)(x - srv.grab_x);
        v->float_box.y = (int)(y - srv.grab_y);
        v->float_box.width = v->box.width;
        v->float_box.height = v->box.height;
        v->box = v->float_box;
        view_clamp_floating(v);
        v->float_box = v->box;
        view_set_box(v, v->float_box);
        if (!zone_hover()) preview_hide();
        break;
    case CUR_RESIZE: {
        if (!v) return;
        if (srv.grab_edges) {
            struct box r = box_drag_edges((struct box){ srv.grab_box.x, srv.grab_box.y, srv.grab_box.width, srv.grab_box.height },
                srv.grab_edges, (int)(x - srv.grab_box.x - srv.grab_x), (int)(y - srv.grab_box.y - srv.grab_y), MIN_RESIZE_W, MIN_RESIZE_H);
            v->float_box = (struct wlr_box){ r.x, r.y, r.w, r.h };
            view_set_box(v, v->float_box);
            break;
        }
        int w = (int)x - v->box.x, h = (int)y - v->box.y;
        v->float_box = v->box;
        v->float_box.width = w < MIN_RESIZE_W ? MIN_RESIZE_W : w;
        v->float_box.height = h < MIN_RESIZE_H ? MIN_RESIZE_H : h;
        view_set_box(v, v->float_box);
        break;
    }
    case CUR_REARRANGE: {
        /* the layout the drop at the pointer would make; the preview is where the window would be */
        struct box pv;
        if (zone_hover()) break;
        if (!v || !v->out || !view_tiled(v) || !tiling_drop_preview(v->out, v, (int)x, (int)y, &pv)) { preview_hide(); break; }
        srv.drop_ok = true;
        preview_show((struct wlr_box){ pv.x, pv.y, pv.w, pv.h });
        break;
    }
    case CUR_EDGE: {
        struct output *o = srv.tedge_out;
        if (!o) return;
        for (int i = 0; i < srv.n_tedge; i++) if (!tree_contains(o->tree, srv.tedge[i].c)) return;   /* the layout changed under the grab */
        for (int i = 0; i < srv.n_tedge; i++) tree_set_edge(&srv.tedge[i], srv.tedge[i].cols ? (int)x : (int)y);
        arrange(o);
        break;
    }
    default:
        break;
    }
}

/* ---- pointer motion in normal mode ---- */

static void clear_hover(void) {
    if (hover_view) bar_set_hover(hover_view, false);
    hover_view = NULL;
}

static void pointer_notify(struct hit *h, uint32_t time) {
    if (h->surface) {
        wlr_seat_pointer_notify_enter(srv.seat, h->surface, h->sx, h->sy);
        if (time) wlr_seat_pointer_notify_motion(srv.seat, time, h->sx, h->sy);
    } else {
        wlr_seat_pointer_notify_clear_focus(srv.seat);
    }
}

static void normal_motion(uint32_t time, bool follow) {
    double x = srv.cursor->x, y = srv.cursor->y;
    struct hit h;
    hit_test(x, y, &h);

    /* dragging the edges between tiled windows: only if nothing is on top of them */
    bool blocked = h.layer >= LYR_FLOAT || srv.locked;
    struct output *o = output_at(x, y);
    struct tedge eh[2];
    int neh;
    if (!blocked && o && (neh = tile_edge_find(o, x, y, eh)) > 0) {
        clear_hover();
        wlr_seat_pointer_notify_clear_focus(srv.seat);
        cursor_set_name(edge_cursor(eh, neh));
        return;
    }

    /* the border of a floating window */
    unsigned edges;
    if (border_at(&h, x, y, &edges)) {
        clear_hover();
        wlr_seat_pointer_notify_clear_focus(srv.seat);
        cursor_set_name(border_cursor(edges));
        return;
    }

    if (follow && o && o != srv.focus_output && !srv.locked) {
        srv.focus_output = o;
        struct view *top = view_top_visible(o);
        if (top) view_focus(top, false); else view_unfocus_all();
    }

    if (follow && h.view && !srv.locked && srv.config.focus_follows_mouse && h.view != srv.focused && h.view->mapped)
        view_focus(h.view, false);

    if (h.view && h.node && h.view->bar && !h.surface) {
        /* on a bar or a border */
        wlr_seat_pointer_notify_clear_focus(srv.seat);
        cursor_default();
        int region = bar_hit(h.view, x, y);
        if (hover_view != h.view) clear_hover();
        hover_view = h.view;
        bar_set_hover(h.view, region == 2);
        return;
    }
    clear_hover();
    if (h.surface) {
        /* the client chooses the image when it gets the pointer */
        pointer_notify(&h, time);
    } else {
        wlr_seat_pointer_notify_clear_focus(srv.seat);
        cursor_default();
    }
}

static struct wlr_scene_tree *drag_icon_tree;      /* the picture a client drags along, while a drag runs */

static void drag_icon_follow(void) {
    if (drag_icon_tree) wlr_scene_node_set_position(&drag_icon_tree->node, (int)srv.cursor->x, (int)srv.cursor->y);
}

static void process_motion(uint32_t time) {
    magnifier_follow();
    drag_icon_follow();             /* a magnified screen shows the part around the pointer */
    if (srv.mode != CUR_NORMAL) { grab_motion(); return; }
    normal_motion(time, true);
}


static struct wlr_tablet_v2_tablet_tool *last_tool;      /* the tool that last moved: it may hold a surface */
static struct wl_listener last_tool_gone;
static bool pen_drag;   /* a drag the pen started: the pen acts as the mouse until it ends */

static void on_last_tool_gone(struct wl_listener *l, void *data) {
    (void)data;
    wl_list_remove(&l->link);
    wl_list_init(&l->link);
    last_tool = NULL;
}

static void track_tool(struct wlr_tablet_v2_tablet_tool *tool) {
    if (last_tool == tool) return;
    if (last_tool_gone.notify) { wl_list_remove(&last_tool_gone.link); wl_list_init(&last_tool_gone.link); }
    last_tool = tool;
    last_tool_gone.notify = on_last_tool_gone;
    wl_signal_add(&tool->wlr_tool->events.destroy, &last_tool_gone);
}

/* A real mouse took over: the pen leaves the window, so that it comes in again, and works, at its next move. */
static void pen_step_aside(void) {
    if (last_tool && last_tool->focused_surface && !last_tool->is_down)
        wlr_tablet_v2_tablet_tool_notify_proximity_out(last_tool);
}

void cursor_refresh(void) {
    if (srv.mode != CUR_NORMAL || !srv.cursor) return;
    /* The windows changed under the pen (another workspace, a new layout): the tool leaves, and the next move
     * brings it in again. A client may have dropped its tablet state on the change and then ignores the pen
     * until it is told again. A pen that is down keeps its stroke. */
    if (last_tool && last_tool->focused_surface && !last_tool->is_down)
        wlr_tablet_v2_tablet_tool_notify_proximity_out(last_tool);
    normal_motion(0, false);
}

static void on_motion(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_pointer_motion_event *ev = data;
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    pen_step_aside();
    wlr_cursor_move(srv.cursor, &ev->pointer->base, ev->delta_x, ev->delta_y);
    process_motion(ev->time_msec);
}

static void on_motion_abs(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_pointer_motion_absolute_event *ev = data;
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    pen_step_aside();
    wlr_cursor_warp_absolute(srv.cursor, &ev->pointer->base, ev->x, ev->y);
    process_motion(ev->time_msec);
}

static void on_axis(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_pointer_axis_event *ev = data;
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    wlr_seat_pointer_notify_axis(srv.seat, ev->time_msec, ev->orientation, ev->delta, ev->delta_discrete,
        ev->source, ev->relative_direction);
}

static void on_frame(struct wl_listener *l, void *data) {
    (void)l; (void)data;
    wlr_seat_pointer_notify_frame(srv.seat);
}

/* ---- buttons ---- */

static const struct binding *find_mousebind(unsigned mods, uint32_t button) {
    for (size_t i = 0; i < srv.config.n_mbinds; i++) {
        const struct binding *b = &srv.config.mbinds[i];
        if (b->keysym == button && config_resolve_mods(&srv.config, b->mods) == mods) return &srv.config.mbinds[i];
    }
    return NULL;
}

static bool is_drag(enum action_type t) {
    return t == ACT_DRAG_MOVE || t == ACT_DRAG_RESIZE || t == ACT_DRAG_REARRANGE;
}

static void filter_used_by_button(void);

static void handle_button(struct wlr_pointer_button_event *ev) {
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    mod_alone = false;                       /* Mod+click is a shortcut, not a tap on Mod */

    if (ev->state == WL_POINTER_BUTTON_STATE_RELEASED) {
        if (srv.mode != CUR_NORMAL) { cursor_end_grab(); return; }
        if (press_close) {
            struct view *v = press_close;
            press_close = NULL;
            struct hit h;
            hit_test(srv.cursor->x, srv.cursor->y, &h);
            if (h.view == v && bar_hit(v, srv.cursor->x, srv.cursor->y) == 2) view_close(v);
            return;
        }
        wlr_seat_pointer_notify_button(srv.seat, ev->time_msec, ev->button, ev->state);
        return;
    }

    struct hit h;
    hit_test(srv.cursor->x, srv.cursor->y, &h);
    unsigned mods = current_mods();

    if (!srv.locked && mods) {
        const struct binding *b = find_mousebind(mods, ev->button);
        if (b && h.view) {
            view_focus(h.view, true);
            switch (b->act.type) {
            case ACT_DRAG_MOVE: cursor_begin_move(h.view, CUR_MOVE); return;
            case ACT_DRAG_RESIZE: cursor_begin_move(h.view, CUR_RESIZE); return;
            case ACT_DRAG_REARRANGE: cursor_begin_move(h.view, CUR_REARRANGE); return;
            default: action_run(&b->act); return;
            }
        }
        if (b && !is_drag(b->act.type)) {
            action_run(&b->act);
            return;
        }
    }

    if (ev->button == BTN_LEFT) {
        unsigned edges;
        struct view *bv = border_at(&h, srv.cursor->x, srv.cursor->y, &edges);
        if (bv) { begin_border_resize(bv, edges); return; }
    }

    if (!srv.locked && ev->button == BTN_LEFT) {
        /* the edge between tiled windows */
        struct output *o = output_at(srv.cursor->x, srv.cursor->y);
        struct tedge eh[2];
        int neh;
        if (h.layer < LYR_FLOAT && o && (neh = tile_edge_find(o, srv.cursor->x, srv.cursor->y, eh)) > 0) {
            begin_edge(eh, neh, o);
            return;
        }
    }

    if (h.view && !srv.locked) {
        layer_focus_return();   /* a click on a window hands the keyboard back from a layer surface that took it on demand */
        view_focus(h.view, true);
        if (!h.surface && h.view->bar && ev->button == BTN_LEFT) {
            int region = bar_hit(h.view, srv.cursor->x, srv.cursor->y);
            if (region == 2) { press_close = h.view; return; }
            if (region == 1) {
                if (last_click_view == h.view && ev->time_msec - last_click_time < DOUBLE_CLICK_MS) {
                    last_click_view = NULL;
                    view_set_floating(h.view, !h.view->floating);
                    return;
                }
                last_click_view = h.view;
                last_click_time = ev->time_msec;
                cursor_begin_move(h.view, h.view->floating || (h.view->out && h.view->out->layout == LAYOUT_FLOATING) ? CUR_MOVE : CUR_REARRANGE);
                return;
            }
        }
        if (!h.surface) return;
    } else if (!h.view && h.layer >= 0 && h.layer != LYR_LOCK) {
        if (h.surface) layer_click(h.surface);
        else layer_focus_return();   /* a click elsewhere hands the keyboard back */
    }
    wlr_seat_pointer_notify_button(srv.seat, ev->time_msec, ev->button, ev->state);
}

static void on_button(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_pointer_button_event *ev = data;
    handle_button(ev);
    if (ev->state == WL_POINTER_BUTTON_STATE_PRESSED) filter_used_by_button();   /* a click uses what sticky keys hold */
}

/* ---- graphics tablets ---- */

/* A tool talks to the client under it through the tablet protocol when that client bound it; for any
 * other client the pen acts as a mouse (the tip is the left button). */

/* The output a tablet is mapped to (the settings name, or part of its name), NULL for all of them. */
static struct wlr_output *tablet_output(struct wlr_tablet *tab) {
    (void)tab;
    const char *want = srv.config.tablet_output;
    if (!want || !*want) return NULL;
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link)
        if (o->wlr->name && strstr(o->wlr->name, want)) return o->wlr;
    return NULL;
}

/* The image a client gives to the tool over its window; the pen has no pointer focus, so the seat request
 * does not carry it. */
struct tool_cursor {
    struct wl_listener set_cursor, destroy;
    struct wlr_tablet_v2_tablet_tool *tool;
};

static bool tool_client_is(struct wlr_tablet_v2_tablet_tool *tool, struct wlr_seat_client *client) {
    if (!tool || !tool->focused_surface || !client || srv.mode != CUR_NORMAL) return false;
    return client->client == wl_resource_get_client(tool->focused_surface->resource);
}

static void on_tool_set_cursor(struct wl_listener *l, void *data) {
    struct tool_cursor *tc = wl_container_of(l, tc, set_cursor);
    struct wlr_tablet_v2_event_cursor *ev = data;
    if (!tool_client_is(tc->tool, ev->seat_client)) return;
    srv.cursor_name = NULL;
    wlr_cursor_set_surface(srv.cursor, ev->surface, ev->hotspot_x, ev->hotspot_y);
}

static void on_tool_cursor_gone(struct wl_listener *l, void *data) {
    (void)data;
    struct tool_cursor *tc = wl_container_of(l, tc, destroy);
    wl_list_remove(&tc->set_cursor.link);
    wl_list_remove(&tc->destroy.link);
    free(tc);
}

static struct wlr_tablet_v2_tablet_tool *tool_v2(struct wlr_tablet_tool *t) {
    if (!t->data) {
        struct wlr_tablet_v2_tablet_tool *tool = wlr_tablet_tool_create(srv.tablet_mgr, srv.seat, t);
        t->data = tool;
        struct tool_cursor *tc = tool ? calloc(1, sizeof *tc) : NULL;
        if (tc) {
            tc->tool = tool;
            tc->set_cursor.notify = on_tool_set_cursor;
            wl_signal_add(&tool->events.set_cursor, &tc->set_cursor);
            tc->destroy.notify = on_tool_cursor_gone;
            wl_signal_add(&t->events.destroy, &tc->destroy);
        }
    }
    return t->data;
}

static void tool_leave(struct wlr_tablet_v2_tablet_tool *tool) {
    if (tool && tool->focused_surface) wlr_tablet_v2_tablet_tool_notify_proximity_out(tool);
}

/* Moves the cursor to the tool and tells what is under it. True when the tablet protocol carries the
 * tool, false when it acts as a mouse. */
static bool tablet_move(struct wlr_tablet *tab, struct wlr_tablet_tool *t, double x, double y, uint32_t time) {
    if (srv.config.tablet_keep_ratio) {   /* only the part of the tablet with the shape of the screen it is on is used */
        struct wlr_box box;
        struct wlr_output *mapped = tablet_output(tab);
        if (mapped) wlr_output_layout_get_box(srv.output_layout, mapped, &box);
        else wlr_output_layout_get_box(srv.output_layout, NULL, &box);
        tablet_crop(tab->width_mm, tab->height_mm, box.width, box.height, &x, &y);
    }
    wlr_cursor_warp_absolute(srv.cursor, &tab->base, x, y);
    struct wlr_tablet_v2_tablet_tool *tool = tool_v2(t);
    struct wlr_tablet_v2_tablet *tablet = tab->data;
    if (tool) track_tool(tool);
    if (!tool || !tablet) return false;
    if (srv.mode != CUR_NORMAL) { tool_leave(tool); grab_motion(); return false; }
    struct hit h;
    hit_test(srv.cursor->x, srv.cursor->y, &h);
    if (pen_drag) {   /* the drag follows the pen as it would the mouse; the client gets no tablet events meanwhile */
        tool_leave(tool);
        magnifier_follow();
        drag_icon_follow();
        normal_motion(time, true);
        return false;
    }
    if (!h.surface) { tool_leave(tool); normal_motion(time, true); return false; }
    bool changed = tool->focused_surface != h.surface;
    if (changed) {
        tool_leave(tool);
        cursor_default();   /* the image of a border or a bar must not stay: the client sets its own */
    }
    /* The pen is the pointer here: the client under it gets the pointer enter and motion, as it would
     * from the mouse. Clearing the pointer focus instead sends it a leave, and a client that starts a
     * stroke only for a canvas the cursor has entered, as Krita does (KisShortcutMatcher), then does
     * not draw until the mouse brings the cursor back. The tablet enter comes after, so that the image
     * a client sets for the pen wins over the one it sets for the pointer. */
    /* While the tip is down on the same surface the tablet events carry the stroke alone: a client that makes mouse
     * events from them (Qt) would get pointer motion without a button between its own, and a slider or a drag then
     * stutters or never starts. */
    if (changed || !tool->is_down || srv.seat->pointer_state.focused_surface != h.surface) {
        pointer_notify(&h, time);
        wlr_seat_pointer_notify_frame(srv.seat);   /* a tablet sends no pointer frame of its own */
    }
    if (changed) wlr_tablet_v2_tablet_tool_notify_proximity_in(tool, tablet, h.surface);
    if (tool->focused_surface != h.surface) { normal_motion(time, true); return false; }     /* the client has no tablet */
    wlr_tablet_v2_tablet_tool_notify_motion(tool, h.sx, h.sy);
    return true;
}

static void on_tablet_axis(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_tablet_tool_axis_event *ev = data;
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    double x = (ev->updated_axes & WLR_TABLET_TOOL_AXIS_X) ? ev->x : NAN;
    double y = (ev->updated_axes & WLR_TABLET_TOOL_AXIS_Y) ? ev->y : NAN;
    if (!tablet_move(ev->tablet, ev->tool, x, y, ev->time_msec)) return;
    struct wlr_tablet_v2_tablet_tool *tool = tool_v2(ev->tool);
    if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_PRESSURE) wlr_tablet_v2_tablet_tool_notify_pressure(tool, tablet_pressure(ev->pressure, srv.config.tablet_pressure));
    if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_DISTANCE) wlr_tablet_v2_tablet_tool_notify_distance(tool, ev->distance);
    if (ev->updated_axes & (WLR_TABLET_TOOL_AXIS_TILT_X | WLR_TABLET_TOOL_AXIS_TILT_Y))
        wlr_tablet_v2_tablet_tool_notify_tilt(tool, ev->tilt_x, ev->tilt_y);
    if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_ROTATION) wlr_tablet_v2_tablet_tool_notify_rotation(tool, ev->rotation);
    if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_SLIDER) wlr_tablet_v2_tablet_tool_notify_slider(tool, ev->slider);
    if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_WHEEL)
        wlr_tablet_v2_tablet_tool_notify_wheel(tool, ev->wheel_delta, 0);
}

static void on_tablet_proximity(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_tablet_tool_proximity_event *ev = data;
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    if (ev->state == WLR_TABLET_TOOL_PROXIMITY_IN) tablet_move(ev->tablet, ev->tool, ev->x, ev->y, ev->time_msec);
    else tool_leave(tool_v2(ev->tool));
}

static void tablet_click(uint32_t time, uint32_t button, enum wl_pointer_button_state state) {
    struct wlr_pointer_button_event ev = { .time_msec = time, .button = button, .state = state };
    on_button(NULL, &ev);
}

static void on_tablet_tip(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_tablet_tool_tip_event *ev = data;
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    bool carried = tablet_move(ev->tablet, ev->tool, ev->x, ev->y, ev->time_msec);
    struct wlr_tablet_v2_tablet_tool *tool = tool_v2(ev->tool);
    if (ev->state == WLR_TABLET_TOOL_TIP_DOWN) {
        if (!carried) { tablet_click(ev->time_msec, BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED); return; }
        struct hit h;
        hit_test(srv.cursor->x, srv.cursor->y, &h);
        if (h.view && !srv.locked) view_focus(h.view, true);
        else if (!h.view && h.layer >= 0 && h.layer != LYR_LOCK) layer_click(h.surface);
        wlr_tablet_v2_tablet_tool_notify_down(tool);
    } else if (pen_drag) {
        /* The client has the tool out meanwhile and the button is what drops. The tool still counts as down, though
         * (wlroots keeps that across a proximity out), and a tool that is down ignores the next tip down. */
        tablet_click(ev->time_msec, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED);
        if (tool && tool->is_down) wlr_tablet_v2_tablet_tool_notify_up(tool);
    } else if (tool && tool->is_down) wlr_tablet_v2_tablet_tool_notify_up(tool);
    else tablet_click(ev->time_msec, BTN_LEFT, WL_POINTER_BUTTON_STATE_RELEASED);
}

/* The buttons on the pen mean something to a client that knows tablets; to any other they are the mouse buttons the
 * settings pen_button_lower and pen_button_upper name (the lower one, BTN_STYLUS, is a right click by default). */
static void on_tablet_button(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_tablet_tool_button_event *ev = data;
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    struct wlr_tablet_v2_tablet_tool *tool = tool_v2(ev->tool);
    if (tool && tool->focused_surface) {
        wlr_tablet_v2_tablet_tool_notify_button(tool, ev->button,
            ev->state == WLR_BUTTON_PRESSED ? ZWP_TABLET_PAD_V2_BUTTON_STATE_PRESSED : ZWP_TABLET_PAD_V2_BUTTON_STATE_RELEASED);
        return;
    }
    int what = ev->button == BTN_STYLUS ? srv.config.pen_button_lower : ev->button == BTN_STYLUS2 ? srv.config.pen_button_upper : PEN_NONE;
    unsigned code = tablet_pen_button_code(what);
    if (code)
        tablet_click(ev->time_msec, code, ev->state == WLR_BUTTON_PRESSED ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
}

static struct wlr_tablet_v2_tablet *pad_tablet;   /* the tablet the pads are said to belong to: the last one */

/* The tablets that are there, to set them up again when the configuration is read again. */
struct tablet_dev {
    struct wl_list link;
    struct wlr_tablet *tab;
    struct wl_listener destroy;
};
static struct wl_list tablet_devs;   /* set up in input_init */

/* Turned 180 degrees if left handed (libinput does it: the pen's position and tilt follow), and mapped to its output. */
static void configure_tablet(struct wlr_tablet *tab) {
    struct wlr_input_device *dev = &tab->base;
    if (wlr_input_device_is_libinput(dev)) {
        struct libinput_device *ld = wlr_libinput_get_device_handle(dev);
        if (ld && libinput_device_config_left_handed_is_available(ld))
            libinput_device_config_left_handed_set(ld, srv.config.tablet_left_handed);
    }
    wlr_cursor_map_input_to_output(srv.cursor, dev, tablet_output(tab));
}

static void on_tablet_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct tablet_dev *t = wl_container_of(l, t, destroy);
    if (pad_tablet == t->tab->data) pad_tablet = NULL;
    wl_list_remove(&t->destroy.link);
    wl_list_remove(&t->link);
    free(t);
}

void input_remap_tablets(void) {
    struct tablet_dev *t;
    wl_list_for_each(t, &tablet_devs, link) configure_tablet(t->tab);
}

static void add_tablet(struct wlr_input_device *dev) {
    struct wlr_tablet *tab = wlr_tablet_from_input_device(dev);
    tab->data = wlr_tablet_create(srv.tablet_mgr, srv.seat, dev);
    wlr_cursor_attach_input_device(srv.cursor, dev);
    pad_tablet = tab->data;
    struct tablet_dev *t = calloc(1, sizeof *t);
    if (t) {
        t->tab = tab;
        t->destroy.notify = on_tablet_destroy;
        wl_signal_add(&dev->events.destroy, &t->destroy);
        wl_list_insert(&tablet_devs, &t->link);
    }
    configure_tablet(tab);
}

static uint32_t now_ms(void);

/* ---- the pad of a tablet: its buttons, rings and strips ---- */

/* A client that asked for the tablet pad gets the buttons, rings and strips itself, while it has the keyboard (that
 * is the window being worked in). For any other, the buttons are the ones the padbind settings name; rings and strips
 * do nothing. */

struct pad_dev {
    struct wl_list link;
    struct wlr_tablet_pad *pad;
    struct wlr_tablet_v2_tablet_pad *v2;
    struct wlr_surface *entered;        /* the surface that has the pad, NULL for none */
    unsigned mode[PAD_GROUPS_MAX];      /* the mode each group is in, as the last event said */
    struct wl_listener button, ring, strip, destroy, surface_gone;
};
static struct wl_list pad_devs;   /* set up in input_init */
static void pad_leave(struct pad_dev *pd) {
    if (!pd->entered) return;
    wl_list_remove(&pd->surface_gone.link);
    wlr_tablet_v2_tablet_pad_notify_leave(pd->v2, pd->entered);
    pd->entered = NULL;
}

static void on_pad_surface_gone(struct wl_listener *l, void *data) {
    (void)data;
    struct pad_dev *pd = wl_container_of(l, pd, surface_gone);
    wl_list_remove(&pd->surface_gone.link);
    pd->entered = NULL;
}

/* The tablet a pad is part of: the one libinput puts in the same device group (a Wacom's pad and pen are one
 * group), else the last tablet that came. With two tablets the pad must go with its own, or its client gets
 * the keys of one and the pen of the other. */
static struct wlr_tablet_v2_tablet *tablet_of_pad(struct wlr_tablet_pad *pad) {
    if (wlr_input_device_is_libinput(&pad->base)) {
        struct libinput_device *pd = wlr_libinput_get_device_handle(&pad->base);
        struct tablet_dev *t;
        wl_list_for_each(t, &tablet_devs, link) {
            if (!pd || !wlr_input_device_is_libinput(&t->tab->base)) continue;
            struct libinput_device *td = wlr_libinput_get_device_handle(&t->tab->base);
            if (td && libinput_device_get_device_group(td) == libinput_device_get_device_group(pd)) return t->tab->data;
        }
    }
    return pad_tablet;
}

/* The pad belongs to the window that has the keyboard: entered when that changes. True if a client has it. */
static bool pad_focus(struct pad_dev *pd) {
    struct wlr_surface *want = srv.seat->keyboard_state.focused_surface;
    if (pd->entered != want) {
        pad_leave(pd);
        struct wlr_tablet_v2_tablet *tablet = tablet_of_pad(pd->pad);
        if (want && tablet && wlr_tablet_v2_tablet_pad_notify_enter(pd->v2, tablet, want)) {
            pd->entered = want;
            pd->surface_gone.notify = on_pad_surface_gone;
            wl_signal_add(&want->events.destroy, &pd->surface_gone);
            for (size_t g = 0; g < pd->v2->group_count && g < PAD_GROUPS_MAX; g++)   /* a client is told the mode it enters in */
                wlr_tablet_v2_tablet_pad_notify_mode(pd->v2, g, pd->mode[g], now_ms());
        }
    }
    return pd->entered != NULL;
}

/* The mode a group of the pad is in (the ring's button switches it: libinput puts the mode in each event). A client
 * is told when it changes, before the event that shows it. */
static void pad_mode(struct pad_dev *pd, int group, unsigned mode, uint32_t time) {
    if (group < 0 || group >= PAD_GROUPS_MAX || pd->mode[group] == mode) return;
    pd->mode[group] = mode;
    if (pd->entered) wlr_tablet_v2_tablet_pad_notify_mode(pd->v2, (size_t)group, mode, time);
}

/* The group a ring (or a strip) is in, -1 if none. */
static int pad_group_of(struct wlr_tablet_pad *pad, bool ring, uint32_t index) {
    int g = 0;
    struct wlr_tablet_pad_group *grp;
    wl_list_for_each(grp, &pad->groups, link) {
        size_t n = ring ? grp->ring_count : grp->strip_count;
        const unsigned *a = ring ? grp->rings : grp->strips;
        for (size_t i = 0; i < n && a; i++) if (a[i] == index) return g;
        g++;
    }
    return -1;
}

static void on_pad_button(struct wl_listener *l, void *data) {
    struct pad_dev *pd = wl_container_of(l, pd, button);
    struct wlr_tablet_pad_button_event *ev = data;
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    bool has = pad_focus(pd);
    pad_mode(pd, (int)ev->group, ev->mode, ev->time_msec);
    if (has) {
        wlr_tablet_v2_tablet_pad_notify_button(pd->v2, ev->button, ev->time_msec,
            ev->state == WLR_BUTTON_PRESSED ? ZWP_TABLET_PAD_V2_BUTTON_STATE_PRESSED : ZWP_TABLET_PAD_V2_BUTTON_STATE_RELEASED);
        return;
    }
    if (ev->state != WLR_BUTTON_PRESSED || srv.locked) return;
    for (size_t i = 0; i < srv.config.n_pbinds; i++)
        if (srv.config.pbinds[i].keysym == ev->button + 1) { action_run(&srv.config.pbinds[i].act); return; }
}

static void on_pad_ring(struct wl_listener *l, void *data) {
    struct pad_dev *pd = wl_container_of(l, pd, ring);
    struct wlr_tablet_pad_ring_event *ev = data;
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    bool has = pad_focus(pd);
    pad_mode(pd, pad_group_of(pd->pad, true, ev->ring), ev->mode, ev->time_msec);
    if (has)
        wlr_tablet_v2_tablet_pad_notify_ring(pd->v2, ev->ring, ev->position, ev->source == WLR_TABLET_PAD_RING_SOURCE_FINGER, ev->time_msec);
}

static void on_pad_strip(struct wl_listener *l, void *data) {
    struct pad_dev *pd = wl_container_of(l, pd, strip);
    struct wlr_tablet_pad_strip_event *ev = data;
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    bool has = pad_focus(pd);
    pad_mode(pd, pad_group_of(pd->pad, false, ev->strip), ev->mode, ev->time_msec);
    if (has)
        wlr_tablet_v2_tablet_pad_notify_strip(pd->v2, ev->strip, ev->position, ev->source == WLR_TABLET_PAD_STRIP_SOURCE_FINGER, ev->time_msec);
}

static void on_pad_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct pad_dev *pd = wl_container_of(l, pd, destroy);
    if (pd->entered) wl_list_remove(&pd->surface_gone.link);
    wl_list_remove(&pd->button.link);
    wl_list_remove(&pd->ring.link);
    wl_list_remove(&pd->strip.link);
    wl_list_remove(&pd->destroy.link);
    wl_list_remove(&pd->link);
    free(pd);
}

static void add_pad(struct wlr_input_device *dev) {
    struct pad_dev *pd = calloc(1, sizeof *pd);
    if (!pd) return;
    pd->pad = wlr_tablet_pad_from_input_device(dev);
    pd->v2 = wlr_tablet_pad_create(srv.tablet_mgr, srv.seat, dev);
    if (!pd->v2) { free(pd); return; }
    pd->button.notify = on_pad_button;
    wl_signal_add(&pd->pad->events.button, &pd->button);
    pd->ring.notify = on_pad_ring;
    wl_signal_add(&pd->pad->events.ring, &pd->ring);
    pd->strip.notify = on_pad_strip;
    wl_signal_add(&pd->pad->events.strip, &pd->strip);
    pd->destroy.notify = on_pad_destroy;
    wl_signal_add(&dev->events.destroy, &pd->destroy);
    wl_list_insert(&pad_devs, &pd->link);
}

/* Sends a key chord to the window that has the keyboard: the modifiers, the key down and up, and the modifiers the
 * keyboard really has again. Where the key is in the keymap decides what is sent, and with which modifiers (a
 * "[" may need Shift or AltGr in this layout); a key that is not in the keymap is not sent. */
void input_send_key(unsigned mods, uint32_t sym) {
    struct wlr_keyboard *kb = wlr_seat_get_keyboard(srv.seat);
    if (!kb || !kb->keymap || !srv.seat->keyboard_state.focused_surface) return;
    xkb_layout_index_t layout = xkb_state_serialize_layout(kb->xkb_state, XKB_STATE_LAYOUT_EFFECTIVE);
    xkb_keycode_t code = XKB_KEYCODE_INVALID;
    xkb_mod_mask_t need = 0;   /* what the level of the key needs held */
    for (xkb_keycode_t k = xkb_keymap_min_keycode(kb->keymap); k <= xkb_keymap_max_keycode(kb->keymap) && code == XKB_KEYCODE_INVALID; k++) {
        xkb_level_index_t levels = xkb_keymap_num_levels_for_key(kb->keymap, k, layout);
        for (xkb_level_index_t lv = 0; lv < levels && code == XKB_KEYCODE_INVALID; lv++) {
            const xkb_keysym_t *syms;
            if (xkb_keymap_key_get_syms_by_level(kb->keymap, k, layout, lv, &syms) != 1 || syms[0] != sym) continue;
            xkb_mod_mask_t masks[4];
            size_t n = xkb_keymap_key_get_mods_for_level(kb->keymap, k, layout, lv, masks, 4);
            if (n == 0 && lv > 0) continue;   /* a level no modifier reaches */
            code = k;
            need = n ? masks[0] : 0;
        }
    }
    if (code == XKB_KEYCODE_INVALID) return;
    static const struct { unsigned bit; const char *name; } names[] = {
        { MODB_SHIFT, XKB_MOD_NAME_SHIFT }, { MODB_CTRL, XKB_MOD_NAME_CTRL }, { MODB_ALT, XKB_MOD_NAME_ALT }, { MODB_SUPER, XKB_MOD_NAME_LOGO },
    };
    struct wlr_keyboard_modifiers m = kb->modifiers;
    m.depressed |= need;
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        xkb_mod_index_t idx = xkb_keymap_mod_get_index(kb->keymap, names[i].name);
        if ((mods & names[i].bit) && idx != XKB_MOD_INVALID) m.depressed |= 1u << idx;
    }
    uint32_t time = now_ms();
    wlr_seat_keyboard_notify_modifiers(srv.seat, &m);
    wlr_seat_keyboard_notify_key(srv.seat, time, code - 8, WL_KEYBOARD_KEY_STATE_PRESSED);
    wlr_seat_keyboard_notify_key(srv.seat, time, code - 8, WL_KEYBOARD_KEY_STATE_RELEASED);
    wlr_seat_keyboard_notify_modifiers(srv.seat, &kb->modifiers);
}

/* ---- seat requests ---- */

/* A client may change the image only while it has the pointer and no grab is running. */
static bool may_set_cursor(struct wlr_seat_client *client) {
    if (srv.mode != CUR_NORMAL || srv.seat->pointer_state.focused_client != client) return false;
    srv.cursor_name = NULL;
    return true;
}

static void on_request_set_cursor(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_seat_pointer_request_set_cursor_event *ev = data;
    if (may_set_cursor(ev->seat_client))
        wlr_cursor_set_surface(srv.cursor, ev->surface, ev->hotspot_x, ev->hotspot_y);
}

static void on_request_cursor_shape(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_cursor_shape_manager_v1_request_set_shape_event *ev = data;
    bool ok = ev->device_type == WLR_CURSOR_SHAPE_MANAGER_V1_DEVICE_TYPE_TABLET_TOOL
        ? tool_client_is(ev->tablet_tool, ev->seat_client) && (srv.cursor_name = NULL, true)
        : may_set_cursor(ev->seat_client);
    if (ok)
        wlr_cursor_set_xcursor(srv.cursor, srv.xcursor, wlr_cursor_shape_v1_name(ev->shape));
}

static void on_request_set_selection(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_seat_request_set_selection_event *ev = data;
    wlr_seat_set_selection(srv.seat, ev->source, ev->serial);
}

static void on_request_set_primary(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_seat_request_set_primary_selection_event *ev = data;
    wlr_seat_set_primary_selection(srv.seat, ev->source, ev->serial);
}

static void on_request_start_drag(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_seat_request_start_drag_event *ev = data;
    if (wlr_seat_validate_pointer_grab_serial(srv.seat, ev->origin, ev->serial)) {
        wlr_seat_start_pointer_drag(srv.seat, ev->drag, ev->serial);
        return;
    }
    /* A client such as Krita (Qt) starts the drag with the serial of the pen's tip, which is no pointer button
     * to the seat. The pen is down on that surface: it presses the left button for the drag, and the tip going
     * up releases it. */
    struct wlr_tablet_v2_tablet_tool *t = last_tool;
    if (t && t->is_down && t->focused_surface == ev->origin && srv.seat->pointer_state.focused_surface == ev->origin) {
        tool_leave(t);   /* the pen is up for the client, and in again after the drag */
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint32_t serial = wlr_seat_pointer_notify_button(srv.seat, (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000),
                                                         BTN_LEFT, WL_POINTER_BUTTON_STATE_PRESSED);
        wlr_seat_pointer_notify_frame(srv.seat);
        if (wlr_seat_validate_pointer_grab_serial(srv.seat, ev->origin, serial)) {
            pen_drag = true;
            wlr_seat_start_pointer_drag(srv.seat, ev->drag, serial);
            return;
        }
    }
    wlr_data_source_destroy(ev->drag->source);
}

/* The drag-and-drop picture is drawn by us, above the windows, and the pointer shows a grab while it runs. */
static struct wl_listener drag_destroy;

static void on_drag_destroy(struct wl_listener *l, void *data) {
    (void)data;
    wl_list_remove(&l->link);
    drag_icon_tree = NULL;
    pen_drag = false;
    cursor_default();
}

static void on_start_drag(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_drag *drag = data;
    if (drag->icon) {
        drag_icon_tree = wlr_scene_drag_icon_create(srv.layer[LYR_DRAG], drag->icon);
        drag_icon_follow();
    }
    drag_destroy.notify = on_drag_destroy;
    wl_signal_add(&drag->events.destroy, &drag_destroy);
    srv.cursor_name = NULL;
    cursor_set_name("grabbing");
}

/* ---- key bindings ---- */

static void stop_repeat(void) {
    if (srv.repeat_timer) wl_event_source_timer_update(srv.repeat_timer, 0);
    srv.repeat_binding = NULL;
}

static bool repeatable(enum action_type t) {
    return t == ACT_FOCUS;
}

static int on_repeat(void *data) {
    (void)data;
    if (!srv.repeat_binding) return 0;
    action_run(&srv.repeat_binding->act);
    wl_event_source_timer_update(srv.repeat_timer, 1000 / (srv.config.repeat_rate > 0 ? srv.config.repeat_rate : 25));
    return 0;
}

static bool handle_binding(struct wlr_keyboard *kb, struct xkb_state *state, uint32_t keycode, uint32_t evkey) {
    unsigned mods = current_mods();
    const xkb_keysym_t *syms;
    int n = xkb_state_key_get_syms(state, keycode, &syms);
    xkb_layout_index_t layout = xkb_state_key_get_layout(state, keycode);
    const xkb_keysym_t *base;
    int nb = xkb_keymap_key_get_syms_by_level(kb->keymap, keycode, layout, 0, &base);
    for (size_t i = 0; i < srv.config.n_binds; i++) {
        const struct binding *b = &srv.config.binds[i];
        if (config_resolve_mods(&srv.config, b->mods) != mods) continue;
        bool match = false;
        for (int s = 0; s < n && !match; s++) match = syms[s] == b->keysym || xkb_keysym_to_lower(syms[s]) == xkb_keysym_to_lower(b->keysym);
        for (int s = 0; s < nb && !match; s++) match = xkb_keysym_to_lower(base[s]) == xkb_keysym_to_lower(b->keysym);
        if (!match) continue;
        if (srv.locked && b->act.type != ACT_VT && !b->locked) continue;     /* a locked screen takes only VT switches and the hardware keys */
        enum action_type type = b->act.type;
        struct binding *bp = (struct binding *)b;
        action_run(&b->act);
        if (type == ACT_RELOAD) return true;   /* the bindings it ran from are freed: nothing of them is read after */
        if (repeatable(type) && srv.repeat_timer) {
            srv.repeat_binding = bp;
            srv.repeat_key = evkey;
            wl_event_source_timer_update(srv.repeat_timer, srv.config.repeat_delay);
        }
        return true;
    }
    /* the keysyms xkb produces for ctrl+alt+Fn when that option is set */
    for (int s = 0; s < n; s++)
        if (syms[s] >= XKB_KEY_XF86Switch_VT_1 && syms[s] <= XKB_KEY_XF86Switch_VT_12) {
            if (srv.session) wlr_session_change_vt(srv.session, syms[s] - XKB_KEY_XF86Switch_VT_1 + 1);
            return true;
        }
    return false;
}

static void on_kb_modifiers(struct wl_listener *l, void *data) {
    (void)data;
    struct keyboard *kb = wl_container_of(l, kb, modifiers);
    if (kf_active(&kfilter)) return;            /* the clients are told of the keys that count, in sync_modifiers */
    wlr_seat_set_keyboard(srv.seat, kb->wlr);
    wlr_seat_keyboard_notify_modifiers(srv.seat, &kb->wlr->modifiers);
}

/* ---- slow, bounce and sticky keys ---- */

static uint32_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000);
}

/* Which modifier a key is, by what it types (so the same on every layout), as keyfilter.h names them. */
static uint8_t key_mod(struct wlr_keyboard *wk, uint32_t keycode) {
    switch (xkb_state_key_get_one_sym(wk->xkb_state, keycode)) {
    case XKB_KEY_Shift_L: case XKB_KEY_Shift_R: return KF_SHIFT;
    case XKB_KEY_Control_L: case XKB_KEY_Control_R: return KF_CTRL;
    case XKB_KEY_Alt_L: case XKB_KEY_Alt_R: return KF_ALT;
    case XKB_KEY_Super_L: case XKB_KEY_Super_R: return KF_SUPER;
    }
    return 0;
}

/* The state of the keys that count. A new keymap (a virtual keyboard sends its own) makes a new one. */
static struct xkb_state *filtered_state(struct keyboard *kb) {
    if (kb->fstate && xkb_state_get_keymap(kb->fstate) != kb->wlr->keymap) {
        xkb_state_unref(kb->fstate);
        kb->fstate = NULL;
    }
    if (!kb->fstate && kb->wlr->keymap) kb->fstate = xkb_state_new(kb->wlr->keymap);
    return kb->fstate;
}

/* Tells the clients the modifiers of the keys that count, if they changed. */
static void sync_modifiers(struct keyboard *kb) {
    if (!kb->fstate) return;
    struct wlr_keyboard_modifiers m = {
        .depressed = xkb_state_serialize_mods(kb->fstate, XKB_STATE_MODS_DEPRESSED),
        .latched = xkb_state_serialize_mods(kb->fstate, XKB_STATE_MODS_LATCHED),
        .locked = xkb_state_serialize_mods(kb->fstate, XKB_STATE_MODS_LOCKED),
        .group = xkb_state_serialize_layout(kb->fstate, XKB_STATE_LAYOUT_EFFECTIVE),
    };
    if (!memcmp(&m, &kb->sent, sizeof m)) return;
    kb->sent = m;
    wlr_seat_set_keyboard(srv.seat, kb->wlr);
    wlr_seat_keyboard_notify_modifiers(srv.seat, &m);
}

/* A key that counts, acted on: a binding, or the client that has the focus. `fe` is the filter's event for it, NULL
 * when the filter is off (then the keys are as wlroots counted them). `time` is when the client is told. */
static void handle_key(struct keyboard *kb, uint32_t evkey, bool pressed, uint32_t time, struct kf_event *fe) {
    struct xkb_state *state = kb->wlr->xkb_state;
    uint32_t keycode = evkey + 8;
    if (fe && filtered_state(kb)) {
        state = kb->fstate;
        xkb_state_update_key(state, keycode, pressed ? XKB_KEY_DOWN : XKB_KEY_UP);
    } else {
        fe = NULL;
    }
    bool handled = false;
    bool is_mod = is_mod_key(kb->wlr, keycode);
    if (pressed) {
        /* wlroots has already counted this key among the held ones */
        mod_alone = is_mod && kb->wlr->num_keycodes == 1 && !srv.locked;
        handled = handle_binding(kb->wlr, state, keycode, evkey);
        if (handled && n_consumed < 32) consumed_keys[n_consumed++] = evkey;
    } else {
        if (mod_alone && is_mod && srv.config.mod_opens_launcher) {
            action_run(&(struct action){ .type = ACT_LAUNCHER });
            if (fe) fe->tap = false;            /* that was what the tap was for: it holds nothing for sticky keys */
        }
        mod_alone = false;
        for (int i = 0; i < n_consumed; i++)
            if (consumed_keys[i] == evkey) {
                consumed_keys[i] = consumed_keys[--n_consumed];
                handled = true;
                break;
            }
        if (srv.repeat_binding && srv.repeat_key == evkey) stop_repeat();
    }
    if (!handled) {
        wlr_seat_set_keyboard(srv.seat, kb->wlr);
        wlr_seat_keyboard_notify_key(srv.seat, time, evkey, pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
    }
    if (fe) {
        kf_accepted(&kfilter, fe);
        if (pressed && !fe->mod) kf_used(&kfilter);     /* held for one key: that was it */
        kf_apply(&kfilter, kb->fstate);
        sync_modifiers(kb);
    }
}

/* Waits for the next key that is being held long enough (slow keys). */
static void filter_rearm(void) {
    if (!srv.filter_timer) return;
    int wait = kf_wait(&kfilter, now_ms());
    wl_event_source_timer_update(srv.filter_timer, wait < 0 ? 0 : wait ? wait : 1);
}

static int on_filter_timer(void *data) {
    (void)data;
    struct kf_event out[8];
    unsigned n = kf_tick(&kfilter, now_ms(), out, 8);
    for (unsigned i = 0; i < n; i++)
        if (filter_kb) handle_key(filter_kb, out[i].key, true, out[i].time, &out[i]);
    filter_rearm();
    return 0;
}

/* A button went down and was acted on: the modifiers sticky keys held for one key are let go. */
static void filter_used_by_button(void) {
    struct keyboard *kb = kf_active(&kfilter) ? seat_keyboard() : NULL;
    if (!kb || !kb->fstate || !kf_used(&kfilter)) return;
    kf_apply(&kfilter, kb->fstate);
    sync_modifiers(kb);
}

static void on_kb_key(struct wl_listener *l, void *data) {
    struct keyboard *kb = wl_container_of(l, kb, key);
    struct wlr_keyboard_key_event *ev = data;
    wlr_idle_notifier_v1_notify_activity(srv.idle, srv.seat);
    bool pressed = ev->state == WL_KEYBOARD_KEY_STATE_PRESSED;
    if (!kf_active(&kfilter)) {
        handle_key(kb, ev->keycode, pressed, ev->time_msec, NULL);
        return;
    }
    struct kf_event fe;
    filter_kb = kb;
    if (kf_feed(&kfilter, ev->keycode, pressed, key_mod(kb->wlr, ev->keycode + 8), now_ms(), &fe))
        handle_key(kb, ev->keycode, pressed, ev->time_msec, &fe);
    filter_rearm();
}

static void on_kb_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct keyboard *kb = wl_container_of(l, kb, destroy);
    if (filter_kb == kb) filter_kb = NULL;
    if (kb->fstate) xkb_state_unref(kb->fstate);
    wl_list_remove(&kb->modifiers.link);
    wl_list_remove(&kb->key.link);
    wl_list_remove(&kb->destroy.link);
    wl_list_remove(&kb->link);
    free(kb);
}

static void update_caps(void) {
    uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
    if (!wl_list_empty(&srv.keyboards)) caps |= WL_SEAT_CAPABILITY_KEYBOARD;
    wlr_seat_set_capabilities(srv.seat, caps);
}

static void add_keyboard(struct wlr_keyboard *wk, bool own_keymap) {
    struct keyboard *kb = calloc(1, sizeof *kb);
    if (!kb) return;
    kb->wlr = wk;
    if (own_keymap) {
        struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
        struct xkb_rule_names names = {
            .layout = *srv.config.xkb_layout ? srv.config.xkb_layout : NULL,
            .variant = *srv.config.xkb_variant ? srv.config.xkb_variant : NULL,
            .options = *srv.config.xkb_options ? srv.config.xkb_options : NULL,
        };
        struct xkb_keymap *km = xkb_keymap_new_from_names(ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
        if (!km) {
            wlr_log(WLR_ERROR, "invalid keyboard layout settings; using the default");
            server_notify("pacland", _("Invalid xkb settings; using the default keyboard layout"));
            km = xkb_keymap_new_from_names(ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
        }
        if (km) { wlr_keyboard_set_keymap(wk, km); xkb_keymap_unref(km); }
        xkb_context_unref(ctx);
    }
    wlr_keyboard_set_repeat_info(wk, srv.config.repeat_rate, srv.config.repeat_delay);
    kb->modifiers.notify = on_kb_modifiers;
    wl_signal_add(&wk->events.modifiers, &kb->modifiers);
    kb->key.notify = on_kb_key;
    wl_signal_add(&wk->events.key, &kb->key);
    kb->destroy.notify = on_kb_destroy;
    wl_signal_add(&wk->base.events.destroy, &kb->destroy);
    wlr_seat_set_keyboard(srv.seat, wk);
    wl_list_insert(&srv.keyboards, &kb->link);
    update_caps();
}

static void configure_pointer(struct wlr_input_device *dev) {
    if (!wlr_input_device_is_libinput(dev)) return;
    struct libinput_device *ld = wlr_libinput_get_device_handle(dev);
    if (!ld) return;
    const struct config *c = &srv.config;
    if (libinput_device_config_tap_get_finger_count(ld) > 0) {    /* a touchpad */
        libinput_device_config_tap_set_enabled(ld, c->tap_to_click ? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
        if (libinput_device_config_scroll_has_natural_scroll(ld))
            libinput_device_config_scroll_set_natural_scroll_enabled(ld, c->natural_scrolling);
        if (libinput_device_config_dwt_is_available(ld))
            libinput_device_config_dwt_set_enabled(ld, c->disable_while_typing ? LIBINPUT_CONFIG_DWT_ENABLED : LIBINPUT_CONFIG_DWT_DISABLED);
    }
    if (libinput_device_config_left_handed_is_available(ld))
        libinput_device_config_left_handed_set(ld, c->left_handed);
    if (libinput_device_config_accel_is_available(ld))
        libinput_device_config_accel_set_speed(ld, c->pointer_speed);
}

static void add_pointer(struct wlr_input_device *dev) {
    wlr_cursor_attach_input_device(srv.cursor, dev);
    configure_pointer(dev);
}

static void on_new_input(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_input_device *dev = data;
    switch (dev->type) {
    case WLR_INPUT_DEVICE_KEYBOARD: add_keyboard(wlr_keyboard_from_input_device(dev), true); break;
    case WLR_INPUT_DEVICE_POINTER: add_pointer(dev); break;
    case WLR_INPUT_DEVICE_TABLET: add_tablet(dev); break;
    case WLR_INPUT_DEVICE_TABLET_PAD: add_pad(dev); break;
    default: break;
    }
}

static void on_new_vkbd(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_virtual_keyboard_v1 *vk = data;
    add_keyboard(&vk->keyboard, false);
}

static void on_new_vptr(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_virtual_pointer_v1_new_pointer_event *ev = data;
    wlr_cursor_attach_input_device(srv.cursor, &ev->new_pointer->pointer.base);
}

/* A window or an output is going away: forget every pointer to it that is kept between events. */
void input_view_gone(struct view *v) {
    if (hover_view == v) hover_view = NULL;
    if (press_close == v) press_close = NULL;
    if (last_click_view == v) last_click_view = NULL;
}

void input_output_gone(struct output *o) {
    if (srv.tedge_out == o) { srv.tedge_out = NULL; if (srv.mode == CUR_EDGE) cursor_end_grab(); }
}

/* The theme and size are for our own cursor and, through the environment, for the programs started
 * from now on. An empty theme keeps the system default (and the environment's). */
static void apply_cursor_theme(void) {
    const struct config *c = &srv.config;
    const char *theme = *c->cursor_theme ? c->cursor_theme : NULL;
    char size[16];
    snprintf(size, sizeof size, "%d", c->cursor_size);
    setenv("XCURSOR_SIZE", size, 1);
    static bool theme_set;   /* only what we put in the environment is taken out: a theme the user's session had stays */
    if (theme) { setenv("XCURSOR_THEME", theme, 1); theme_set = true; }
    else if (theme_set) { unsetenv("XCURSOR_THEME"); theme_set = false; }
    struct wlr_xcursor_manager *fresh = wlr_xcursor_manager_create(theme, c->cursor_size);
    if (!fresh) return;
    struct wlr_xcursor_manager *old = srv.xcursor;
    srv.xcursor = fresh;
    srv.cursor_name = NULL;      /* the image comes from the new theme even under the same name */
    if (srv.cursor) {
        wlr_cursor_unset_image(srv.cursor);
        cursor_refresh();
    }
    if (old) wlr_xcursor_manager_destroy(old);
}

void input_apply_config(void) {
    stop_repeat();       /* the binding being repeated lives in the configuration that is replaced */
    /* Slow, bounce and sticky keys: a new start, with the keys held now not counted as pressed. Turned off, the
     * clients are told the modifiers as they are. */
    kf_init(&kfilter, srv.config.slow_keys, srv.config.bounce_keys, srv.config.sticky_keys);
    if (srv.filter_timer) wl_event_source_timer_update(srv.filter_timer, 0);
    struct keyboard *kb;
    wl_list_for_each(kb, &srv.keyboards, link) {
        if (kb->fstate) { xkb_state_unref(kb->fstate); kb->fstate = NULL; }
        if (!kf_active(&kfilter) && srv.seat) {
            wlr_seat_set_keyboard(srv.seat, kb->wlr);
            wlr_seat_keyboard_notify_modifiers(srv.seat, &kb->wlr->modifiers);
        }
    }
    wl_list_for_each(kb, &srv.keyboards, link)
        wlr_keyboard_set_repeat_info(kb->wlr, srv.config.repeat_rate, srv.config.repeat_delay);
    apply_cursor_theme();
    input_remap_tablets();
}

void input_init(void) {
    wl_list_init(&srv.keyboards);
    wl_list_init(&tablet_devs);
    wl_list_init(&pad_devs);
    srv.cursor = wlr_cursor_create();
    wlr_cursor_attach_output_layout(srv.cursor, srv.output_layout);
    srv.xcursor = NULL;
    srv.seat = wlr_seat_create(srv.display, "seat0");   /* before the theme: applying it refreshes the pointer focus */
    apply_cursor_theme();
    srv.repeat_timer = wl_event_loop_add_timer(srv.loop, on_repeat, NULL);
    srv.filter_timer = wl_event_loop_add_timer(srv.loop, on_filter_timer, NULL);
    kf_init(&kfilter, srv.config.slow_keys, srv.config.bounce_keys, srv.config.sticky_keys);

    srv.cursor_motion.notify = on_motion;
    wl_signal_add(&srv.cursor->events.motion, &srv.cursor_motion);
    srv.cursor_motion_abs.notify = on_motion_abs;
    wl_signal_add(&srv.cursor->events.motion_absolute, &srv.cursor_motion_abs);
    srv.cursor_button.notify = on_button;
    wl_signal_add(&srv.cursor->events.button, &srv.cursor_button);
    srv.cursor_axis.notify = on_axis;
    wl_signal_add(&srv.cursor->events.axis, &srv.cursor_axis);
    srv.cursor_frame.notify = on_frame;
    wl_signal_add(&srv.cursor->events.frame, &srv.cursor_frame);

    srv.tablet_axis.notify = on_tablet_axis;
    wl_signal_add(&srv.cursor->events.tablet_tool_axis, &srv.tablet_axis);
    srv.tablet_proximity.notify = on_tablet_proximity;
    wl_signal_add(&srv.cursor->events.tablet_tool_proximity, &srv.tablet_proximity);
    srv.tablet_tip.notify = on_tablet_tip;
    wl_signal_add(&srv.cursor->events.tablet_tool_tip, &srv.tablet_tip);
    srv.tablet_button.notify = on_tablet_button;
    wl_signal_add(&srv.cursor->events.tablet_tool_button, &srv.tablet_button);

    srv.new_input.notify = on_new_input;
    wl_signal_add(&srv.backend->events.new_input, &srv.new_input);
    srv.request_set_cursor.notify = on_request_set_cursor;
    wl_signal_add(&srv.seat->events.request_set_cursor, &srv.request_set_cursor);
    srv.request_set_selection.notify = on_request_set_selection;
    wl_signal_add(&srv.seat->events.request_set_selection, &srv.request_set_selection);
    srv.request_set_primary_selection.notify = on_request_set_primary;
    wl_signal_add(&srv.seat->events.request_set_primary_selection, &srv.request_set_primary_selection);
    srv.request_start_drag.notify = on_request_start_drag;
    wl_signal_add(&srv.seat->events.request_start_drag, &srv.request_start_drag);
    srv.start_drag.notify = on_start_drag;
    wl_signal_add(&srv.seat->events.start_drag, &srv.start_drag);
    srv.request_cursor_shape.notify = on_request_cursor_shape;
    wl_signal_add(&srv.cursor_shape->events.request_set_shape, &srv.request_cursor_shape);
    srv.new_vkbd.notify = on_new_vkbd;
    wl_signal_add(&srv.vkbd_mgr->events.new_virtual_keyboard, &srv.new_vkbd);
    srv.new_vptr.notify = on_new_vptr;
    wl_signal_add(&srv.vptr_mgr->events.new_virtual_pointer, &srv.new_vptr);
    update_caps();
    cursor_default();
}
