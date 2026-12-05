/* A tablet-v2 client for tests/tablet.sh: one window, and what the tablet protocol says about it.
 *
 * It reads the events the way Qt's Wayland plugin does (qtbase, src/plugins/platforms/wayland/
 * qwaylandtabletv2.cpp): a tool is in proximity only after a proximity_in that named a surface, and
 * a frame that arrives with no proximity surface is a tablet event the client cannot place. Qt logs
 * "Can't send tablet event with no proximity surface, ignoring" and drops it; Krita then does not
 * draw. This client prints "violation" for each such frame, and "enter"/"leave" when the proximity
 * surface changes, so a test can count them.
 *
 *   tabletclient [-t TITLE] [-a APPID] [-c RRGGBB] [-s WxH] [-d]
 * With -d the first tip down starts a drag with its serial and prints "drag-start", then "drag-end" when it ends.
 * Prints "ready" once the window is mapped and a tablet tool has been announced, then one line per
 * event: "ev <name>" for what the compositor sent, "enter", "leave" or "violation" for what the
 * client made of it. */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "tablet-unstable-v2-client-protocol.h"

static struct wl_display *display;
static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wl_seat *seat;
static struct zwp_tablet_manager_v2 *tablet_mgr;
static struct wl_data_device_manager *ddm;
static struct wl_data_device *ddev;
static int dragged, drag_on_down;   /* -d: the tip starts a drag with its serial, as Qt does for a list that is dragged */

static struct wl_surface *surf;
static struct xdg_surface *xs;
static struct xdg_toplevel *tl;
static const char *title = "tabletclient", *appid = "tabletclient";
static int width = 400, height = 300, req_w, req_h, configured, ready, running = 1;
static uint32_t color = 0xffffff;

/* The state Qt keeps for a tool: the surface the last proximity_in named, and whether it is in
 * proximity at all. */
struct state { struct wl_surface *proximity; int entered; int event; };
static struct state pending, applied;
static unsigned violations, enters, leaves;
static int have_tool, have_tablet;

/* Krita starts a stroke only when its shortcut matcher has seen the cursor enter the canvas:
 * KisShortcutMatcher::actionsSuppressed() is "suppressAllActions || !cursorEntered", and cursorEntered
 * is set by QEvent::Enter and cleared by QEvent::Leave. A pointer leave while the pen is over the
 * canvas therefore stops the pen from drawing until a mouse move brings the cursor back. */
static struct wl_pointer *pointer;
static int cursor_entered;
static unsigned draws, no_draws;

static void say(const char *what) { printf("%s\n", what); fflush(stdout); }

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s,
        wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)serial; (void)s; (void)x; (void)y;
    say("pointer-enter");
    cursor_entered = 1;
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
    (void)d; (void)p; (void)serial; (void)s;
    say("pointer-leave");
    cursor_entered = 0;
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)time; (void)x; (void)y;
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t time,
        uint32_t button, uint32_t state) {
    (void)d; (void)p; (void)serial; (void)time; (void)button; (void)state;
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value) {
    (void)d; (void)p; (void)time; (void)axis; (void)value;
}
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t src) { (void)d; (void)p; (void)src; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener pointer_l = {
    .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
    .axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source,
    .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};

static void check_ready(void) {
    if (configured && have_tablet && !ready) { ready = 1; say("ready"); }
}

/* ---- the window ---- */

static void buffer_release(void *d, struct wl_buffer *b) { (void)d; wl_buffer_destroy(b); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void draw(void) {
    int stride = width * 4, size = stride * height;
    int fd = memfd_create("buf", 0);
    if (fd < 0 || ftruncate(fd, size) < 0) exit(1);
    uint32_t *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    for (int i = 0; i < width * height; i++) data[i] = 0xff000000 | color;
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, width, height, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    munmap(data, size);
    wl_buffer_add_listener(buf, &buffer_listener, NULL);
    wl_surface_attach(surf, buf, 0, 0);
    wl_surface_damage_buffer(surf, 0, 0, width, height);
    wl_surface_commit(surf);
}

static void xs_configure(void *d, struct xdg_surface *s, uint32_t serial) {
    (void)d;
    xdg_surface_ack_configure(s, serial);
    if (req_w > 0) { width = req_w; height = req_h; }
    configured = 1;
    draw();
    check_ready();
}
static const struct xdg_surface_listener xs_l = { xs_configure };

static void tl_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
    (void)d; (void)t; (void)s;
    if (w > 0) { req_w = w; req_h = h; }
}
static void tl_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; running = 0; }
static const struct xdg_toplevel_listener tl_l = {
    .configure = tl_configure, .close = tl_close,
};

static void wm_ping(void *d, struct xdg_wm_base *b, uint32_t serial) { (void)d; xdg_wm_base_pong(b, serial); }
static const struct xdg_wm_base_listener wm_l = { wm_ping };

/* ---- the tablet ---- */

static void tool_type(void *d, struct zwp_tablet_tool_v2 *t, uint32_t type) {
    (void)d; (void)t; (void)type;
}
static void tool_hardware_serial(void *d, struct zwp_tablet_tool_v2 *t, uint32_t hi, uint32_t lo) {
    (void)d; (void)t; (void)hi; (void)lo;
}
static void tool_hardware_id_wacom(void *d, struct zwp_tablet_tool_v2 *t, uint32_t hi, uint32_t lo) {
    (void)d; (void)t; (void)hi; (void)lo;
}
static void tool_capability(void *d, struct zwp_tablet_tool_v2 *t, uint32_t cap) {
    (void)d; (void)t; (void)cap;
}
static void tool_done(void *d, struct zwp_tablet_tool_v2 *t) { (void)d; (void)t; }
static void tool_removed(void *d, struct zwp_tablet_tool_v2 *t) { (void)d; (void)t; }

static void tool_proximity_in(void *d, struct zwp_tablet_tool_v2 *t, uint32_t serial,
        struct zwp_tablet_v2 *tablet, struct wl_surface *surface) {
    (void)d; (void)t; (void)serial; (void)tablet;
    say("ev proximity_in");
    if (!surface) { say("null-surface"); return; }
    pending.proximity = surface;
    pending.entered = 1;
}
static void tool_proximity_out(void *d, struct zwp_tablet_tool_v2 *t) {
    (void)d; (void)t;
    say("ev proximity_out");
    pending.entered = 0;
    pending.proximity = NULL;
}
/* The drag source: it ends with "drag-end" whether it was dropped or cancelled. */
static void src_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void src_send(void *d, struct wl_data_source *s, const char *m, int32_t fd) { (void)d; (void)s; (void)m; close(fd); }
static void src_cancelled(void *d, struct wl_data_source *s) { (void)d; wl_data_source_destroy(s); say("drag-end"); }
static void src_performed(void *d, struct wl_data_source *s) { (void)d; (void)s; say("drag-end"); }
static void src_finished(void *d, struct wl_data_source *s) { (void)d; wl_data_source_destroy(s); }
static void src_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener src_l = { src_target, src_send, src_cancelled, src_performed, src_finished, src_action };

static void tool_down(void *d, struct zwp_tablet_tool_v2 *t, uint32_t serial) {
    (void)d; (void)t;
    say("ev down");
    if (drag_on_down && ddev && !dragged) {
        struct wl_data_source *src = wl_data_device_manager_create_data_source(ddm);
        wl_data_source_add_listener(src, &src_l, NULL);
        wl_data_source_offer(src, "text/plain");
        wl_data_device_start_drag(ddev, src, surf, NULL, serial);
        dragged = 1;
        say("drag-start");
    }
    if (cursor_entered) { say("draw"); draws++; }
    else { say("no-draw"); no_draws++; }
    pending.event = 1;
}
static void tool_up(void *d, struct zwp_tablet_tool_v2 *t) {
    (void)d; (void)t;
    say("ev up");
    pending.event = 1;
}
static void tool_motion(void *d, struct zwp_tablet_tool_v2 *t, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)t; (void)x; (void)y;
    say("ev motion");
    pending.event = 1;
}
static void tool_pressure(void *d, struct zwp_tablet_tool_v2 *t, uint32_t p) {
    (void)d; (void)t; (void)p;
    say("ev pressure");
    pending.event = 1;
}
static void tool_distance(void *d, struct zwp_tablet_tool_v2 *t, uint32_t v) {
    (void)d; (void)t; (void)v;
    say("ev distance");
    pending.event = 1;
}
static void tool_tilt(void *d, struct zwp_tablet_tool_v2 *t, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)t; (void)x; (void)y;
    say("ev tilt");
    pending.event = 1;
}
static void tool_rotation(void *d, struct zwp_tablet_tool_v2 *t, wl_fixed_t v) {
    (void)d; (void)t; (void)v;
    say("ev rotation");
    pending.event = 1;
}
static void tool_slider(void *d, struct zwp_tablet_tool_v2 *t, int32_t v) {
    (void)d; (void)t; (void)v;
    say("ev slider");
    pending.event = 1;
}
static void tool_wheel(void *d, struct zwp_tablet_tool_v2 *t, int32_t clicks, wl_fixed_t degrees) {
    (void)d; (void)t; (void)clicks; (void)degrees;
    say("ev wheel");
    pending.event = 1;
}
static void tool_button(void *d, struct zwp_tablet_tool_v2 *t, uint32_t serial, uint32_t button,
        uint32_t state) {
    (void)d; (void)t; (void)serial; (void)button; (void)state;
    say("ev button");
    pending.event = 1;
}

/* Qt's zwp_tablet_tool_v2_frame: this is where a tool event becomes a Qt tablet event, and where the
 * client finds out that the compositor never named a surface for it. */
static void tool_frame(void *d, struct zwp_tablet_tool_v2 *t, uint32_t time) {
    (void)d; (void)t; (void)time;
    say("ev frame");
    if (!pending.proximity) {
        if (applied.entered) {
            say("leave");
            leaves++;
            memset(&pending, 0, sizeof pending);
            memset(&applied, 0, sizeof applied);
        } else {
            say("violation");
            violations++;
        }
        return;
    }
    if (!applied.proximity) {
        say("enter");
        enters++;
        applied.proximity = pending.proximity;
        applied.entered = 1;
    }
    if (pending.event) say("tool-event");
    applied = pending;
    applied.event = 0;
}
static const struct zwp_tablet_tool_v2_listener tool_l = {
    .type = tool_type, .hardware_serial = tool_hardware_serial,
    .hardware_id_wacom = tool_hardware_id_wacom, .capability = tool_capability,
    .done = tool_done, .removed = tool_removed,
    .proximity_in = tool_proximity_in, .proximity_out = tool_proximity_out,
    .down = tool_down, .up = tool_up, .motion = tool_motion, .pressure = tool_pressure,
    .distance = tool_distance, .tilt = tool_tilt, .rotation = tool_rotation,
    .slider = tool_slider, .wheel = tool_wheel, .button = tool_button, .frame = tool_frame,
};

static void seat_tablet_added(void *d, struct zwp_tablet_seat_v2 *s, struct zwp_tablet_v2 *tab) {
    (void)d; (void)s; (void)tab;
    say("tablet-added");
    have_tablet = 1;
    check_ready();
}
static void seat_tool_added(void *d, struct zwp_tablet_seat_v2 *s, struct zwp_tablet_tool_v2 *tool) {
    (void)d; (void)s;
    say("tool-added");
    zwp_tablet_tool_v2_add_listener(tool, &tool_l, NULL);
    have_tool = 1;
    check_ready();
}
static void seat_pad_added(void *d, struct zwp_tablet_seat_v2 *s, struct zwp_tablet_pad_v2 *p) {
    (void)d; (void)s; (void)p;
}
static const struct zwp_tablet_seat_v2_listener seat_l = {
    .tablet_added = seat_tablet_added, .tool_added = seat_tool_added, .pad_added = seat_pad_added,
};

/* ---- the registry ---- */

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version) {
    (void)d;
    if (!strcmp(iface, wl_compositor_interface.name)) comp = wl_registry_bind(r, name, &wl_compositor_interface, version < 4 ? version : 4);
    else if (!strcmp(iface, wl_shm_interface.name)) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, xdg_wm_base_interface.name)) wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    else if (!strcmp(iface, wl_seat_interface.name)) seat = wl_registry_bind(r, name, &wl_seat_interface, version < 7 ? version : 7);
    else if (!strcmp(iface, wl_data_device_manager_interface.name)) ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, 3);
    else if (!strcmp(iface, zwp_tablet_manager_v2_interface.name)) tablet_mgr = wl_registry_bind(r, name, &zwp_tablet_manager_v2_interface, version < 1 ? version : 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener reg_l = { reg_global, reg_remove };

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-t") && i + 1 < argc) title = argv[++i];
        else if (!strcmp(argv[i], "-a") && i + 1 < argc) appid = argv[++i];
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) color = (uint32_t)strtoul(argv[++i], NULL, 16);
        else if (!strcmp(argv[i], "-d")) drag_on_down = 1;
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &width, &height);
        else { fprintf(stderr, "usage: tabletclient [-t TITLE] [-a APPID] [-c RRGGBB] [-s WxH] [-d]\n"); return 2; }
    }
    display = wl_display_connect(NULL);
    if (!display) { fprintf(stderr, "tabletclient: no compositor\n"); return 1; }
    struct wl_registry *reg = wl_display_get_registry(display);
    wl_registry_add_listener(reg, &reg_l, NULL);
    wl_display_roundtrip(display);
    if (!comp || !shm || !wm || !seat) { fprintf(stderr, "tabletclient: missing globals\n"); return 1; }
    if (!tablet_mgr) { fprintf(stderr, "tabletclient: no tablet manager\n"); return 1; }
    xdg_wm_base_add_listener(wm, &wm_l, NULL);

    surf = wl_compositor_create_surface(comp);
    xs = xdg_wm_base_get_xdg_surface(wm, surf);
    xdg_surface_add_listener(xs, &xs_l, NULL);
    tl = xdg_surface_get_toplevel(xs);
    xdg_toplevel_add_listener(tl, &tl_l, NULL);
    xdg_toplevel_set_title(tl, title);
    xdg_toplevel_set_app_id(tl, appid);
    wl_surface_commit(surf);
    wl_display_roundtrip(display);

    struct zwp_tablet_seat_v2 *tseat = zwp_tablet_manager_v2_get_tablet_seat(tablet_mgr, seat);
    zwp_tablet_seat_v2_add_listener(tseat, &seat_l, NULL);
    if (ddm) ddev = wl_data_device_manager_get_data_device(ddm, seat);
    pointer = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(pointer, &pointer_l, NULL);
    wl_display_flush(display);
    check_ready();

    while (running) {
        wl_display_dispatch(display);
    }
    return 0;
}
