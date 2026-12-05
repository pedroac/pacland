/* A toplevel with a menu-like popup, for tests/popup.sh: the popup is what GIMP's tool menu, a
 * GtkMenu or any xdg_popup is. It prints what happens to it, so a test can tell whether the
 * compositor dismisses it (xdg_popup.popup_done, which makes the client close it) or gives the
 * pointer to the toplevel under it instead (which makes a menu close itself).
 *   popupclient [-t TITLE] [-a APPID] [-c RRGGBB]
 * Prints "ready" once the toplevel is mapped, then "popup-configure X Y W H", "popup-shown",
 * "popup-done", "pointer-enter toplevel|popup" and "pointer-leave toplevel|popup". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"

static struct wl_display *display;
static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wl_seat *seat;

static struct wl_surface *surf, *psurf;
static struct xdg_surface *xs, *pxs;
static struct xdg_toplevel *tl;
static struct xdg_popup *popup;
static struct wl_pointer *pointer;
static const char *title = "popupclient", *appid = "popupclient";
static int w = 400, h = 300, pw = 200, ph = 150, req_w, req_h;
static int configured, popup_shown, running = 1;
static uint32_t color = 0x3060a0, pcolor = 0xa06030;
static struct wl_surface *entered;

/* The popup is put 100 px right and down from the toplevel's top left corner, or, with -H, just
 * below the pointer when it first comes over the toplevel (a menu that opens on hover, as GIMP's
 * tool menus do). */
#define POPUP_AT 100
static int hover, popup_created, hover_x, hover_y;

static void say(const char *what) { printf("%s\n", what); fflush(stdout); }

static void buffer_release(void *d, struct wl_buffer *b) { (void)d; wl_buffer_destroy(b); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void draw(struct wl_surface *s, int bw, int bh, uint32_t c) {
    int stride = bw * 4, size = stride * bh;
    int fd = memfd_create("buf", 0);
    if (fd < 0 || ftruncate(fd, size) < 0) exit(1);
    uint32_t *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    for (int i = 0; i < bw * bh; i++) data[i] = 0xff000000 | c;
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, bw, bh, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    munmap(data, size);
    wl_buffer_add_listener(buf, &buffer_listener, NULL);
    wl_surface_attach(s, buf, 0, 0);
    wl_surface_damage_buffer(s, 0, 0, bw, bh);
    wl_surface_commit(s);
}

static void popup_configure(void *d, struct xdg_popup *p, int32_t x, int32_t y, int32_t bw, int32_t bh) {
    (void)d; (void)p;
    printf("popup-configure %d %d %d %d\n", x, y, bw, bh);
    fflush(stdout);
}
static void popup_done(void *d, struct xdg_popup *p) {
    (void)d; (void)p;
    say("popup-done");
    popup_shown = 0;
}
static const struct xdg_popup_listener popup_l = { .configure = popup_configure, .popup_done = popup_done };

static void pxs_configure(void *d, struct xdg_surface *s, uint32_t serial) {
    (void)d;
    xdg_surface_ack_configure(s, serial);
    draw(psurf, pw, ph, pcolor);
    if (!popup_shown) { popup_shown = 1; say("popup-shown"); }
}
static const struct xdg_surface_listener pxs_l = { pxs_configure };

static void open_popup(int ax, int ay) {
    if (popup_created) return;
    popup_created = 1;
    psurf = wl_compositor_create_surface(comp);
    pxs = xdg_wm_base_get_xdg_surface(wm, psurf);
    xdg_surface_add_listener(pxs, &pxs_l, NULL);
    struct xdg_positioner *pos = xdg_wm_base_create_positioner(wm);
    xdg_positioner_set_size(pos, pw, ph);
    xdg_positioner_set_anchor_rect(pos, ax, ay, 1, 1);
    xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
    xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
    popup = xdg_surface_get_popup(pxs, xs, pos);
    xdg_popup_add_listener(popup, &popup_l, NULL);
    xdg_positioner_destroy(pos);
    wl_surface_commit(psurf);
}

static void xs_configure(void *d, struct xdg_surface *s, uint32_t serial) {
    (void)d;
    xdg_surface_ack_configure(s, serial);
    if (req_w > 0) { w = req_w; h = req_h; }
    draw(surf, w, h, color);
    if (!configured) {
        configured = 1;
        say("ready");
        if (!hover) open_popup(POPUP_AT, POPUP_AT);
    }
}
static const struct xdg_surface_listener xs_l = { xs_configure };

static void tl_configure(void *d, struct xdg_toplevel *t, int32_t bw, int32_t bh, struct wl_array *s) {
    (void)d; (void)t; (void)s;
    if (bw > 0) { req_w = bw; req_h = bh; }
}
static void tl_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; running = 0; }
static const struct xdg_toplevel_listener tl_l = { .configure = tl_configure, .close = tl_close };

static void wm_ping(void *d, struct xdg_wm_base *b, uint32_t serial) { (void)d; xdg_wm_base_pong(b, serial); }
static const struct xdg_wm_base_listener wm_l = { wm_ping };

/* Which surface the pointer is on: a menu closes itself when the pointer it gets is for the window
 * under the menu instead of the menu. */
static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s,
        wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)serial; (void)x; (void)y;
    entered = s;
    say(s == psurf ? "pointer-enter popup" : s == surf ? "pointer-enter toplevel" : "pointer-enter other");
    if (hover && !popup_created && s == surf) {
        hover_x = wl_fixed_to_int(x);
        hover_y = wl_fixed_to_int(y);
        open_popup(hover_x, hover_y + 20);
    }
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
    (void)d; (void)p; (void)serial;
    say(s == psurf ? "pointer-leave popup" : s == surf ? "pointer-leave toplevel" : "pointer-leave other");
    entered = NULL;
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)d; (void)p; (void)t; (void)x; (void)y;
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t,
        uint32_t b, uint32_t st) {
    (void)d; (void)p; (void)serial; (void)t; (void)b; (void)st;
    printf("pointer-button %s on %s\n", st ? "down" : "up",
        entered == psurf ? "popup" : entered == surf ? "toplevel" : "other");
    fflush(stdout);
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static void ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void ptr_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void ptr_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener pointer_l = {
    .enter = ptr_enter, .leave = ptr_leave, .motion = ptr_motion, .button = ptr_button,
    .axis = ptr_axis, .frame = ptr_frame, .axis_source = ptr_axis_source,
    .axis_stop = ptr_axis_stop, .axis_discrete = ptr_axis_discrete,
};

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version) {
    (void)d;
    if (!strcmp(iface, wl_compositor_interface.name)) comp = wl_registry_bind(r, name, &wl_compositor_interface, version < 4 ? version : 4);
    else if (!strcmp(iface, wl_shm_interface.name)) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, xdg_wm_base_interface.name)) wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
    else if (!strcmp(iface, wl_seat_interface.name)) seat = wl_registry_bind(r, name, &wl_seat_interface, version < 7 ? version : 7);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener reg_l = { reg_global, reg_remove };

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-t") && i + 1 < argc) title = argv[++i];
        else if (!strcmp(argv[i], "-a") && i + 1 < argc) appid = argv[++i];
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) color = (uint32_t)strtoul(argv[++i], NULL, 16);
        else if (!strcmp(argv[i], "-H")) hover = 1;
        else { fprintf(stderr, "usage: popupclient [-t TITLE] [-a APPID] [-c RRGGBB] [-H]\n"); return 2; }
    }
    display = wl_display_connect(NULL);
    if (!display) { fprintf(stderr, "popupclient: no compositor\n"); return 1; }
    struct wl_registry *reg = wl_display_get_registry(display);
    wl_registry_add_listener(reg, &reg_l, NULL);
    wl_display_roundtrip(display);
    if (!comp || !shm || !wm || !seat) { fprintf(stderr, "popupclient: missing globals\n"); return 1; }
    xdg_wm_base_add_listener(wm, &wm_l, NULL);

    surf = wl_compositor_create_surface(comp);
    xs = xdg_wm_base_get_xdg_surface(wm, surf);
    xdg_surface_add_listener(xs, &xs_l, NULL);
    tl = xdg_surface_get_toplevel(xs);
    xdg_toplevel_add_listener(tl, &tl_l, NULL);
    xdg_toplevel_set_title(tl, title);
    xdg_toplevel_set_app_id(tl, appid);
    wl_surface_commit(surf);

    pointer = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(pointer, &pointer_l, NULL);
    wl_display_flush(display);

    while (running) {
        if (wl_display_dispatch(display) < 0) break;
    }
    return 0;
}
