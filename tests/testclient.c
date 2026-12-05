/* A tiny xdg-shell client for trying the compositor: a window of one color.
 *   testclient -Z   (instead: a panel, a layer surface 28 px high at the top with workspace zones 1 to 3, 50 px wide each, as pacbar does)
 *   testclient -G   (instead: a window list that asks where each window is, once: prints "geometry APPID X Y W H STACK" for each, and ends)
 *   testclient -W N (instead: a window list with the workspaces of each window: prints "window APPID ws=0xMASK" at every change, and
 *                   moves the window whose app id is "testclient" to workspace N once, printing "moved")
 *   testclient [-t TITLE] [-a APPID] [-c RRGGBB] [-s WxH] [-f (fixed size)] [-p (open a child window)] [-M (the child says it is modal)] [-d (no decoration)] [-n COUNT]
 * It prints "configure W H" for each configure it gets and "closed" when asked to close. */
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-dialog-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "pac-drop-zones-v1-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "pac-window-workspaces-v1-client-protocol.h"

static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct zxdg_decoration_manager_v1 *deco;
static struct xdg_wm_dialog_v1 *dialog_mgr;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct pac_drop_zones_v1 *zones_mgr;
static struct zwlr_foreign_toplevel_manager_v1 *toplevel_mgr;
static struct pac_window_workspaces_v1 *wws_mgr;
static int move_to;                      /* -W N */
static int geometry_mode;                /* -G */
static int running = 1;
static int slow_ms;   /* -S MS: answer configures this late */

struct win {
    struct wl_surface *surf;
    struct xdg_surface *xs;
    struct xdg_toplevel *tl;
    int w, h, req_w, req_h;
    uint32_t color;
    int fixed;
    int configured;
    int is_child, closed, nodeco;
};

/* A buffer is not needed again once the compositor is done with it: freeing it lets the compositor free its copy of the memory. */
static void buffer_release(void *d, struct wl_buffer *b) { (void)d; wl_buffer_destroy(b); }
static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void draw(struct win *w) {
    int stride = w->w * 4, size = stride * w->h;
    int fd = memfd_create("buf", 0);
    if (fd < 0 || ftruncate(fd, size) < 0) exit(1);
    uint32_t *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    for (int i = 0; i < w->w * w->h; i++) data[i] = 0xff000000 | w->color;
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
    struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, w->w, w->h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);
    munmap(data, size);
    wl_buffer_add_listener(buf, &buffer_listener, NULL);
    wl_surface_attach(w->surf, buf, 0, 0);
    wl_surface_damage_buffer(w->surf, 0, 0, w->w, w->h);
    wl_surface_commit(w->surf);
}

static void xs_configure(void *d, struct xdg_surface *xs, uint32_t serial) {
    struct win *w = d;
    if (slow_ms && w->configured) usleep(slow_ms * 1000);
    xdg_surface_ack_configure(xs, serial);
    if (w->req_w > 0 && !w->fixed) { w->w = w->req_w; w->h = w->req_h; }
    w->configured = 1;
    draw(w);
}
static const struct xdg_surface_listener xs_l = { xs_configure };

static void tl_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *s) {
    (void)t; (void)s;
    struct win *win = d;
    win->req_w = w; win->req_h = h;
    printf("configure %d %d\n", w, h);
    fflush(stdout);
}
static void tl_close(void *d, struct xdg_toplevel *t) {
    struct win *w = d;
    (void)t;
    printf("closed%s\n", w->is_child ? " child" : "");
    fflush(stdout);
    if (!w->is_child) running = 0;
    w->closed = 1;
}
static void tl_bounds(void *d, struct xdg_toplevel *t, int32_t w, int32_t h) { (void)d; (void)t; (void)w; (void)h; }
static void tl_caps(void *d, struct xdg_toplevel *t, struct wl_array *c) { (void)d; (void)t; (void)c; }
static const struct xdg_toplevel_listener tl_l = { tl_configure, tl_close, tl_bounds, tl_caps };

static void wm_ping(void *d, struct xdg_wm_base *b, uint32_t s) { (void)d; xdg_wm_base_pong(b, s); }
static const struct xdg_wm_base_listener wm_l = { wm_ping };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    (void)d; (void)ver;
    if (!strcmp(iface, "wl_compositor")) comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    else if (!strcmp(iface, "wl_shm")) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, "xdg_wm_base")) { wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1); xdg_wm_base_add_listener(wm, &wm_l, NULL); }
    else if (!strcmp(iface, "xdg_wm_dialog_v1")) dialog_mgr = wl_registry_bind(r, name, &xdg_wm_dialog_v1_interface, 1);
    else if (!strcmp(iface, "zwlr_layer_shell_v1")) layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, 1);
    else if (!strcmp(iface, "pac_drop_zones_v1")) zones_mgr = wl_registry_bind(r, name, &pac_drop_zones_v1_interface, 1);
    else if (!strcmp(iface, "zwlr_foreign_toplevel_manager_v1")) toplevel_mgr = wl_registry_bind(r, name, &zwlr_foreign_toplevel_manager_v1_interface, 1);
    else if (!strcmp(iface, "pac_window_workspaces_v1")) wws_mgr = wl_registry_bind(r, name, &pac_window_workspaces_v1_interface, ver < 3 ? ver : 3);
    else if (!strcmp(iface, "zxdg_decoration_manager_v1")) deco = wl_registry_bind(r, name, &zxdg_decoration_manager_v1_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_l = { reg_global, reg_remove };

static void make_win(struct win *win, const char *title, const char *app, struct xdg_toplevel *parent, int modal) {
    win->surf = wl_compositor_create_surface(comp);
    win->xs = xdg_wm_base_get_xdg_surface(wm, win->surf);
    xdg_surface_add_listener(win->xs, &xs_l, win);
    win->tl = xdg_surface_get_toplevel(win->xs);
    xdg_toplevel_add_listener(win->tl, &tl_l, win);
    xdg_toplevel_set_title(win->tl, title);
    xdg_toplevel_set_app_id(win->tl, app);
    if (parent) xdg_toplevel_set_parent(win->tl, parent);
    if (modal && dialog_mgr) xdg_dialog_v1_set_modal(xdg_wm_dialog_v1_get_xdg_dialog(dialog_mgr, win->tl));
    if (win->fixed) { xdg_toplevel_set_min_size(win->tl, win->w, win->h); xdg_toplevel_set_max_size(win->tl, win->w, win->h); }
    if (deco && !win->nodeco) {
        struct zxdg_toplevel_decoration_v1 *td = zxdg_decoration_manager_v1_get_toplevel_decoration(deco, win->tl);
        zxdg_toplevel_decoration_v1_set_mode(td, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
    wl_surface_commit(win->surf);
}

static void ls_configure(void *d, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h) {
    struct win *win = d;
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    win->w = (int)w; win->h = (int)h;
    draw(win);
}
static void ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) { (void)d; (void)ls; running = 0; }
static const struct zwlr_layer_surface_v1_listener ls_l = { ls_configure, ls_closed };

/* A panel with the three zones of workspaces 1 to 3: set_zone(n, (n - 1) * 50, 0, 50, 28). */
static void make_panel(struct win *win) {
    win->surf = wl_compositor_create_surface(comp);
    struct zwlr_layer_surface_v1 *ls = zwlr_layer_shell_v1_get_layer_surface(layer_shell, win->surf, NULL,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP, "panel");
    zwlr_layer_surface_v1_set_anchor(ls, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(ls, 0, 28);
    zwlr_layer_surface_v1_set_exclusive_zone(ls, 28);
    zwlr_layer_surface_v1_add_listener(ls, &ls_l, win);
    wl_surface_commit(win->surf);
    struct pac_drop_zones_surface_v1 *z = pac_drop_zones_v1_get_zones(zones_mgr, win->surf);
    for (int n = 1; n <= 3; n++) pac_drop_zones_surface_v1_set_zone(z, n, (n - 1) * 50, 0, 50, 28);
}

/* ---- the window list (-W) ---- */

struct listed {
    char app[64];
    unsigned mask;
    int moved, asked;
    struct pac_window_workspaces_window_v1 *ws;
};

static void report(struct listed *l) {
    if (!l->app[0] || !l->mask) return;
    printf("window %s ws=%#x\n", l->app, l->mask);
    fflush(stdout);
    if (move_to && !l->moved && !strcmp(l->app, "testclient")) {
        l->moved = 1;
        pac_window_workspaces_window_v1_move(l->ws, move_to);
        printf("moved\n");
        fflush(stdout);
    }
}

static void lw_workspaces(void *d, struct pac_window_workspaces_window_v1 *w, uint32_t mask) { (void)w; struct listed *l = d; l->mask = mask; report(l); }
static void lw_pid(void *d, struct pac_window_workspaces_window_v1 *w, uint32_t pid) { (void)d; (void)w; (void)pid; }
static void lw_geometry(void *d, struct pac_window_workspaces_window_v1 *w, int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t stack) {
    struct listed *l = d;
    (void)w;
    printf("geometry %s %d %d %u %u %u\n", l->app, x, y, width, height, stack);
    fflush(stdout);
}
static const struct pac_window_workspaces_window_v1_listener lw_l = { lw_workspaces, lw_pid, lw_geometry };

static void th_title(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *t) { (void)d; (void)h; (void)t; }
static void th_app_id(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, const char *a) { (void)h; snprintf(((struct listed *)d)->app, sizeof ((struct listed *)d)->app, "%s", a); }
static void th_output(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) { (void)d; (void)h; (void)o; }
static void th_state(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *s) { (void)d; (void)h; (void)s; }
static void th_done(void *d, struct zwlr_foreign_toplevel_handle_v1 *h) {
    struct listed *l = d;
    (void)h;
    report(l);
    if (geometry_mode && l->app[0] && !l->asked) { l->asked = 1; pac_window_workspaces_window_v1_get_geometry(l->ws); }
}
static void th_closed(void *d, struct zwlr_foreign_toplevel_handle_v1 *h) { (void)d; zwlr_foreign_toplevel_handle_v1_destroy(h); }
static void th_parent(void *d, struct zwlr_foreign_toplevel_handle_v1 *h, struct zwlr_foreign_toplevel_handle_v1 *p) { (void)d; (void)h; (void)p; }
static const struct zwlr_foreign_toplevel_handle_v1_listener th_l = { th_title, th_app_id, th_output, th_output, th_state, th_done, th_closed, th_parent };

static void tm_toplevel(void *d, struct zwlr_foreign_toplevel_manager_v1 *m, struct zwlr_foreign_toplevel_handle_v1 *h) {
    (void)d; (void)m;
    struct listed *l = calloc(1, sizeof *l);
    l->ws = pac_window_workspaces_v1_get_window(wws_mgr, h);
    pac_window_workspaces_window_v1_add_listener(l->ws, &lw_l, l);
    zwlr_foreign_toplevel_handle_v1_add_listener(h, &th_l, l);
}
static void tm_finished(void *d, struct zwlr_foreign_toplevel_manager_v1 *m) { (void)d; (void)m; }
static const struct zwlr_foreign_toplevel_manager_v1_listener tm_l = { tm_toplevel, tm_finished };

int main(int argc, char **argv) {
    const char *title = "test", *app = "testclient";
    uint32_t color = 0x2288cc;
    int w = 400, h = 300, fixed = 0, nodeco = 0, parent = 0, modal = 0, maxms = -1, panel = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-t") && i + 1 < argc) title = argv[++i];
        else if (!strcmp(argv[i], "-a") && i + 1 < argc) app = argv[++i];
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) color = strtoul(argv[++i], NULL, 16);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &w, &h);
        else if (!strcmp(argv[i], "-Z")) panel = 1;
        else if (!strcmp(argv[i], "-W") && i + 1 < argc) move_to = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-G")) geometry_mode = 1;
        else if (!strcmp(argv[i], "-f")) fixed = 1;
        else if (!strcmp(argv[i], "-d")) nodeco = 1;
        else if (!strcmp(argv[i], "-p")) parent = 1;
        else if (!strcmp(argv[i], "-M")) modal = 1;
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) maxms = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-S") && i + 1 < argc) slow_ms = atoi(argv[++i]);
    }
    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) { fprintf(stderr, "no display\n"); return 1; }
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &reg_l, NULL);
    wl_display_roundtrip(dpy);
    if (!comp || !shm || !wm) { fprintf(stderr, "missing globals\n"); return 1; }
    struct win win = { .w = w, .h = h, .color = color, .fixed = fixed, .nodeco = nodeco };
    if (move_to || geometry_mode) {
        if (!toplevel_mgr || !wws_mgr) { fprintf(stderr, "no window list or window workspaces\n"); return 1; }
        zwlr_foreign_toplevel_manager_v1_add_listener(toplevel_mgr, &tm_l, NULL);
        if (geometry_mode) {   /* the windows, their names, the answers */
            for (int i = 0; i < 4; i++) wl_display_roundtrip(dpy);
            return 0;
        }
        while (wl_display_dispatch(dpy) >= 0) {}
        return 0;
    }
    if (panel) {
        if (!layer_shell || !zones_mgr) { fprintf(stderr, "no layer shell or drop zones\n"); return 1; }
        make_panel(&win);
    } else make_win(&win, title, app, NULL, 0);
    struct win child = { .w = 300, .h = 200, .color = 0xcc4422, .is_child = 1 };
    int child_made = 0;
    while (running) {
        wl_display_flush(dpy);
        struct pollfd pfd = { wl_display_get_fd(dpy), POLLIN, 0 };
        int r = poll(&pfd, 1, maxms);
        if (r == 0) break;
        if (wl_display_dispatch(dpy) < 0) break;
        if (parent && !child_made && win.configured) {      /* the child opens once the parent is shown */
            child_made = 1;
            make_win(&child, "child", app, win.tl, modal);
        }
        if (child.closed && child.tl) {
            xdg_toplevel_destroy(child.tl);
            xdg_surface_destroy(child.xs);
            wl_surface_destroy(child.surf);
            child.tl = NULL;
        }
    }
    return 0;
}
