/* Shared state of the compositor. One process, one seat: a single global. All of wlroots' types
 * are used in these files only (and in the .c files that include this header). */
#ifndef SERVER_H
#define SERVER_H

#include <stdbool.h>
#include <stdint.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_ext_workspace_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_security_context_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_dialog_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <xkbcommon/xkbcommon.h>
#ifndef NO_XWAYLAND
#include <wlr/xwayland.h>
#endif

#include "config.h"
#include "tree.h"
#include "layout.h"

#define LOG_PREFIX "pacland: "

enum layer {
    LYR_BG, LYR_BOTTOM, LYR_TILE, LYR_FLOAT, LYR_TOP, LYR_FULLSCREEN, LYR_OR, LYR_OVERLAY, LYR_DRAG, LYR_LOCK,
    LYR_COUNT
};

struct bar;      /* bar.c */
struct label;    /* bar.c */

/* What an output's ext-workspace handles were last told (output.ws_flags). */
enum { WS_F_ACTIVE = 1u, WS_F_URGENT = 2u, WS_F_HIDDEN = 4u };

struct output {
    struct wl_list link;
    struct wlr_output *wlr;
    struct wlr_scene_output *scene_output;
    int index;                           /* position in the list, for "output = N" rules */
    struct wlr_box full, usable;         /* in layout coordinates */

    unsigned shown, prev_shown;          /* workspaces, as masks */
    enum layout_kind layout, prev_layout;
    struct tnode *tree;                  /* the tiled windows in rows and columns */
    struct { unsigned mask; struct tnode *tree; } saved[TREE_SAVED]; /* the trees of workspaces left, to come back to as they were */
    int saved_next;

    struct wl_list layer_surfaces[4];    /* per layer-shell layer */
    struct wlr_scene_rect *lock_bg;
    struct wlr_session_lock_surface_v1 *lock_surface;

    /* the clients have 250 ms to answer a resize before the layout is applied anyway (section 8) */
    struct wl_event_source *wait_timer;
    bool waiting;                        /* the timer is armed */

    struct wlr_ext_workspace_group_handle_v1 *ws_group;
    struct wlr_ext_workspace_handle_v1 *ws[WS_COUNT];
    unsigned ws_flags[WS_COUNT];         /* what the handles were last told (WS_F_*), so that only changes are sent */

    float zoom;                          /* the magnifier: 1 is off (magnify.h, output.c) */
    struct wlr_swapchain *mag_chain;     /* where the scene is drawn before it is shown zoomed; only while zoomed */
    bool mag_failed;                     /* it could not be shown zoomed: said once, the screen is shown as it is */

    struct wl_listener frame, request_state, destroy;
};

struct view {
    struct wl_list link;                 /* tiling order, srv.views */
    struct wl_list flink;                /* focus order, srv.fstack, most recent first */
    struct wlr_xdg_toplevel *toplevel;   /* NULL for an X11 window */
#ifndef NO_XWAYLAND
    struct wlr_xwayland_surface *xsurface;   /* the X11 window; NULL for a Wayland one */
#endif
    struct wlr_scene_tree *scene;        /* contains everything below */
    struct wlr_scene_tree *surface_tree;
    struct wlr_scene_tree *popups;       /* its menus and tooltips, outside the clip of the surface */
    struct wlr_scene_rect *border[4];
    struct wlr_scene_rect *outline[4];   /* a thin dark line outside the border of a floating window */
    bool outline_on;                     /* what the outline nodes were last set to, so that an unchanged one is left alone */
    int outline_w, outline_h;
    float outline_col[4];
    struct wlr_scene_rect *fs_bg;
    struct wlr_scene_rect *dim;          /* shades the window while a modal window holds it */
    struct bar *bar;
    struct label *label;                 /* the lines shown for a moment in the middle of it, NULL = none */
    struct wlr_xdg_toplevel_decoration_v1 *decoration;
    struct wlr_foreign_toplevel_handle_v1 *handle;

    struct output *out;
    unsigned ws;                         /* workspaces it belongs to */
    bool mapped, floating, fullscreen, urgent, ssd;
    int group;                           /* the windows of one client share it (0 = not yet shared), see view_group */
    int bar_rule;               /* from a window rule: -1 none, 0 no bar, 1 a bar */
    bool wants_float;                    /* set at map (dialog, fixed size, rule) */
    struct wlr_box box;                  /* outer box in layout coordinates (border, bar and content) */
    struct wlr_box want_box;             /* the box the layout wants; box follows once the client answers */
    struct wlr_box sent_box;             /* the box whose content size the client was last asked for */
    struct wlr_box geometry;             /* the last geometry the client committed */
    struct wlr_box float_box;            /* where it floats */
    size_t preset_next;                  /* which of size_presets the next "size-preset" gives it */
    bool placed;                         /* put at its box once since it was mapped; not drawn before */
    int deco_bw, deco_barh;              /* the border width and bar height the decorations were laid out with */
    bool deco_fs;                        /* and whether it was fullscreen then */
    double deco_scale;                   /* and the output scale the bar was drawn at */
    uint32_t pending_serial;             /* a configure not acknowledged yet, 0 = none */
    int content_w, content_h;            /* the content area inside box */
    int req_w, req_h;                    /* last size asked of the client */
    uint32_t float_serial;               /* a configure of a floating window not acknowledged yet, 0 = none */
    int want_w, want_h;                  /* the size to ask once float_serial is acknowledged */

    struct wl_listener map, unmap, commit, destroy, request_fullscreen, request_maximize,
        request_minimize, request_move, request_resize, set_title, set_app_id, set_parent,
        deco_mode, deco_destroy, fh_activate, fh_close, fh_fullscreen, fh_destroy;
#ifndef NO_XWAYLAND
    struct wl_listener x_associate, x_dissociate, x_surface_destroy, x_request_configure, x_request_activate;
#endif
};

struct layer_surface {
    struct wl_list link;                 /* output.layer_surfaces[layer] */
    struct wlr_layer_surface_v1 *wlr;
    struct wlr_scene_layer_surface_v1 *scene;
    struct wlr_scene_tree *popups;
    struct output *out;
    bool mapped;
    struct box zones[WS_COUNT];          /* where its workspace buttons are (dropzones.c), surface coordinates */
    struct wl_resource *zones_res;       /* the client's pac_drop_zones_surface_v1, NULL = none */
    struct wl_listener map, unmap, commit, destroy, new_popup;
};

struct keyboard {
    struct wl_list link;
    struct wlr_keyboard *wlr;
    struct wl_listener modifiers, key, destroy;
    struct xkb_state *fstate;               /* the keys that count (keyfilter.h), while slow, bounce or sticky keys are on */
    struct wlr_keyboard_modifiers sent;     /* what the clients were last told of its modifiers, then */
};

enum cursor_mode { CUR_NORMAL, CUR_MOVE, CUR_RESIZE, CUR_REARRANGE, CUR_EDGE };

struct server {
    struct wl_display *display;
    struct wl_event_loop *loop;
    struct wlr_backend *backend;
    struct wlr_session *session;
    struct wlr_renderer *renderer;
    struct wlr_allocator *allocator;
    struct wlr_compositor *compositor;
    struct wlr_scene *scene;
    struct wlr_scene_output_layout *scene_layout;
    struct wlr_output_layout *output_layout;
    struct wlr_scene_tree *layer[LYR_COUNT];
    struct wlr_xdg_shell *xdg_shell;
#ifndef NO_XWAYLAND
    struct wlr_xwayland *xwayland;       /* started when the first X11 program connects */
#endif
    struct wlr_layer_shell_v1 *layer_shell;
    struct wlr_xdg_decoration_manager_v1 *deco_mgr;
    struct wlr_idle_notifier_v1 *idle;
    struct wlr_idle_inhibit_manager_v1 *idle_inhibit;
    struct wlr_xdg_activation_v1 *activation;
    struct wlr_session_lock_manager_v1 *lock_mgr;
    struct wlr_session_lock_v1 *lock;
    struct wlr_output_manager_v1 *output_mgr;
    struct wlr_foreign_toplevel_manager_v1 *toplevel_mgr;
    struct wlr_ext_workspace_manager_v1 *ws_mgr;
    struct wlr_cursor_shape_manager_v1 *cursor_shape;
    struct wlr_fractional_scale_manager_v1 *fractional;
    struct wlr_xdg_wm_dialog_v1 *dialog_mgr;
    struct wlr_security_context_manager_v1 *security_mgr;
    struct wlr_virtual_keyboard_manager_v1 *vkbd_mgr;
    struct wlr_virtual_pointer_manager_v1 *vptr_mgr;
    struct wlr_tablet_manager_v2 *tablet_mgr;
    struct wlr_xdg_output_manager_v1 *xdg_output;

    struct wl_list views, fstack, outputs, keyboards, inhibitors;
    int n_groups;                        /* the color groups given out so far (view_group) */
    struct output *focus_output;
    struct view *focused;
    bool locked;

    struct wlr_seat *seat;
    struct wlr_cursor *cursor;
    struct wlr_xcursor_manager *xcursor;

    /* pointer grabs */
    enum cursor_mode mode;
    struct view *grab_view;
    double grab_x, grab_y;               /* pointer offset into the window */
    struct wlr_box grab_box;
    unsigned grab_edges;                 /* the sides of a border drag (EDGE_*); 0 = the corner, from the pointer */
    struct tedge tedge[2];               /* the boundaries being dragged: 2 at a crossing (diagonal) */
    int n_tedge;
    struct output *tedge_out;
    struct wlr_scene_rect *preview;
    bool drop_ok;                           /* a drop would change the layout */
    const char *cursor_name;

    /* key repeat of our own (for "focus") */
    struct wl_event_source *repeat_timer;
    struct wl_event_source *filter_timer;   /* slow keys: when the next waiting key has been held long enough */
    struct binding *repeat_binding;
    uint32_t repeat_key;

    struct config config;
    char *config_path;                   /* --config FILE, or NULL */
    bool nested;                         /* started inside another Wayland session */
    bool quitting;
    struct wl_event_source *quit_timer;
    struct startup_proc { pid_t pid; int in; } *procs;   /* the startup commands, each fed the status lines */
    size_t n_procs;
    char *self_path;
    char *state_path;                    /* the file with the current layout, shown workspaces and focus; NULL = none */

    struct layer_surface *layer_kb;      /* a layer surface holding the keyboard */

    struct wl_listener new_output, new_xdg_toplevel, new_xdg_popup, new_input, new_layer_surface,
        new_decoration, activate, new_lock, new_idle_inhibitor, request_set_cursor,
        request_set_selection, request_set_primary_selection, request_start_drag, start_drag, cursor_motion,
        cursor_motion_abs, cursor_button, cursor_axis, cursor_frame, tablet_axis, tablet_proximity, tablet_tip, tablet_button, request_cursor_shape,
        output_manager_apply, output_manager_test, ws_commit, new_vkbd, new_vptr, output_layout_change,
        new_server_decoration, new_dialog, output_capture;
#ifndef NO_XWAYLAND
    struct wl_listener new_xwayland_surface, xwayland_ready;
#endif
};

extern struct server srv;

/* server.c */
void server_notify(const char *summary, const char *body);
void server_notify_low(const char *summary, const char *body);   /* same, low urgency */
void server_spawn(const char *command);
pid_t server_spawn_group(const char *command);   /* same; returns the process group of the command, -1 if it did not start */
void server_reload(void);
void server_quit(void);
void server_update_idle_inhibit(void);
void server_check_quit(void);
void server_status(void);
int server_run(const char *startup_command);   /* startup_command: -s, run besides the configured ones */
void server_set_cli_mod(enum modifier m);
void server_apply_mod_defaults(struct config *c, bool cli_mod_set, enum modifier cli_mod);
void server_collect_problems(struct config_diag *d);

/* view.c */
void input_view_gone(struct view *v);
void input_output_gone(struct output *o);
void view_init_listeners(void);
void popup_keep_on_screen(struct wlr_xdg_popup *popup, struct wlr_scene_tree *parent, struct output *fallback);
struct view *view_at_node(struct wlr_scene_node *node);
bool view_visible(const struct view *v);
bool view_tiled(const struct view *v);
void view_focus(struct view *v, bool raise);
void view_unfocus_all(void);
void view_close(struct view *v);
void view_set_floating(struct view *v, bool floating);
void view_set_fullscreen(struct view *v, bool fullscreen);
void view_set_urgent(struct view *v, bool urgent);
void view_move_to_output(struct view *v, struct output *o);
void view_apply_decorations(struct view *v);
void view_set_box(struct view *v, struct wlr_box box);
void view_apply_wanted_box(struct view *v);
void view_commit_box(struct view *v);
void view_clamp_floating(struct view *v);
void view_set_ws(struct view *v, unsigned ws);
int view_bar_height(const struct view *v);
bool view_wants_bar(const struct view *v);   /* we draw its bar: a rule says so, or it accepted server-side decorations, or bars_always */
void view_refresh_colors(struct view *v);
void view_refresh_dim(void);
int view_group(const struct view *v);          /* the color group: 0 for a window alone, the same number for the mapped windows of one client */
void view_raise(struct view *v);
void view_update_layer(struct view *v);
void focus_update_keyboard(void);
struct view *view_top_visible(struct output *o);
struct view *view_blocker(const struct view *v);
struct view *view_from_surface(struct wlr_surface *s);
const char *view_title(const struct view *v);      /* never NULL */
const char *view_app_id(const struct view *v);     /* the class of an X11 window; never NULL */
struct wlr_surface *view_surface(const struct view *v);   /* NULL for an X11 window that has none yet */
bool view_fixed_width(const struct view *v);       /* the client cannot change the width / height */
bool view_fixed_height(const struct view *v);
void view_content_pos(const struct view *v, int *x, int *y);   /* the top left of the content, in layout coordinates */
void view_map(struct view *v);                     /* the window has something to show / has not */
void view_unmap(struct view *v);
struct view *view_create(struct wlr_xdg_toplevel *tl);   /* NULL for an X11 window */
void view_free(struct view *v);                    /* the window is gone: its listeners are already removed */
void view_adopt_parent(struct view *v);            /* it has a new parent or became modal */
void tiling_wait_expired(struct output *o);
void output_refresh_focus(struct output *o);

/* xwayland.c: X11 programs (compiled out with XWAYLAND=0) */
#ifndef NO_XWAYLAND
void xwayland_init(void);
void xwayland_finish(void);
void xwayland_configure(struct view *v);   /* tell an X11 window where its content is and how big */
#endif

/* tiling.c */
void arrange(struct output *o);
void arrange_all(void);
int tiled_count(struct output *o);
struct view *tiled_nth(struct output *o, int n);
int tiled_index(struct output *o, struct view *v);
void tiling_swap(struct view *v, int dir);
bool tiling_move(struct view *v, enum direction d);
void tiling_promote(struct view *v);
void output_set_shown(struct output *o, unsigned mask);
void output_set_layout(struct output *o, enum layout_kind k);
/* The magnifier: direction 0 in, 1 out, 2 off (the numbers of the "magnify" action). */
void output_magnify(struct output *o, int direction);
/* The pointer moved: a magnified screen shows another part of itself. */
void magnifier_follow(void);
bool tile_resize(struct output *o, struct view *v, bool cols, int delta);
int tile_edge_find(struct output *o, double x, double y, struct tedge hit[2]);
/* The window under (x, y) once `from` is gone, and the space it would then fill. */
/* What dropping `from` at (x, y) would do: where it would be, and doing it. */
bool tiling_drop_preview(struct output *o, struct view *from, int x, int y, struct box *out);
void tiling_apply_drop(struct output *o, struct view *from, int x, int y);
void view_send_size(struct view *v, int w, int h);
void view_commit_ack(struct view *v);
bool outputs_waiting(struct output *o);

/* output.c */
void output_init(void);
struct output *output_at(double x, double y);
struct output *output_in_direction(struct output *from, enum direction dir);
void output_update_usable(struct output *o);
struct output *output_by_index(int i);

/* input.c */
void input_init(void);
void input_apply_config(void);
void input_remap_tablets(void);   /* an output came or went: the tablet is mapped to its output again */
void cursor_set_name(const char *name);
void cursor_end_grab(void);
void cursor_begin_move(struct view *v, enum cursor_mode mode);
void cursor_refresh(void);

/* actions.c */
void action_run(const struct action *a);
/* Sends a key (with the modifiers, MODB_*) to the window that has the keyboard, as if it were pressed and let go. */
void input_send_key(unsigned mods, uint32_t sym);
void action_workspace_next(struct output *o, int dir);
void tiling_forget(struct output *o, void *view);   /* take a window out of every tree of the output */
void tiling_free_trees(struct output *o);

/* layer.c */
void layer_init(void);
void layer_arrange(struct output *o);
void layer_focus_return(void);
void layer_click(struct wlr_surface *surface);

/* winws.c: the workspaces of a window for panels, and moving it (pac-window-workspaces-v1) */
void winws_init(void);
void winws_refresh(struct view *v);
void winws_view_gone(struct view *v);

/* dropzones.c: the workspace buttons of a panel, as drop targets while a window is dragged */
void dropzones_init(void);
void dropzones_surface_destroyed(struct layer_surface *s);
/* The workspace button (index 0 to WS_COUNT - 1) under (x, y), with its output and its box in layout coordinates. */
bool dropzone_at(double x, double y, struct output **out, int *ws, struct wlr_box *where);
struct layer_surface *layer_exclusive_focus(void);
void layer_empty_menu_window(struct output *o);   /* a window opened on o: the menu is closed, and may come back later */
void layer_empty_menu_last_closed(struct output *o);   /* a window of o is gone: as layer_empty_menu, with a longer wait */
void layer_empty_menu(struct output *o);   /* after the workspaces shown changed: open or close the empty-workspace menu */
void lock_init(void);
void lock_output_added(struct output *o);

/* protocols.c */
void protocols_init(void);
void ws_output_added(struct output *o);
void ws_output_removed(struct output *o);
void ws_update(struct output *o);
void toplevel_handle_create(struct view *v);
void toplevel_handle_update(struct view *v);
void toplevel_handle_destroy(struct view *v);

/* bar.c, theme.c */
struct bar *bar_create(struct view *v);
void bar_destroy(struct bar *b);
void bar_update(struct view *v);               /* redraw if something changed */
void bar_settle(void);                         /* after a resize drag: draw the stretched bars properly */
void bar_flush(struct output *o);              /* draw the bars that changed; before a frame */
void bar_set_hover(struct view *v, bool over_close);
int bar_hit(struct view *v, double lx, double ly);   /* 0 none, 1 bar, 2 close button */
int bar_height_for_scale(double text_scale);
void bar_theme_changed(void);                  /* drop caches after a reload */
/* Two lines shown for a moment in the middle of a window, the first larger; clicks go through them. */
void label_show(struct view *v, const char *title, const char *detail);
void label_place(struct view *v);              /* keep it in the middle after the window changed size */
void label_destroy(struct view *v);

struct theme_color { float r, g, b, a; };
void theme_focus(struct theme_color *c, int group);     /* group: 0, or the hue of the window group (view_group) */
void theme_neutral(struct theme_color *c, int group);
void theme_urgent(struct theme_color *c);
void theme_outline(struct theme_color *c);
void theme_text_on(const struct theme_color *bg, struct theme_color *text);
void theme_preview(struct theme_color *c);
int theme_border_width(void);

#endif
