/* Setting everything up, configuration reload, spawning programs, startup and exit. */
#include "atomic_file.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_export_dmabuf_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_tablet_v2.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/util/log.h>

#include "server.h"
#include "i18n.h"
#include "tunables.h"

struct server srv;

/* ---- spawning ---- */

static void child_reset(void) {
    sigset_t set;
    sigemptyset(&set);
    sigprocmask(SIG_SETMASK, &set, NULL);
    signal(SIGPIPE, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    signal(SIGHUP, SIG_DFL);
    signal(SIGCHLD, SIG_DFL);
}

/* Run a command through /bin/sh, detached from us (a double fork, so nothing is left to reap). */
pid_t server_spawn_group(const char *command) {
    if (!command || !*command) return -1;
    pid_t pid = fork();
    if (pid < 0) { wlr_log_errno(WLR_ERROR, "fork"); return -1; }
    if (pid == 0) {
        setsid();
        pid_t inner = fork();
        if (inner != 0) _exit(inner < 0 ? 1 : 0);
        child_reset();
        execl("/bin/sh", "sh", "-c", command, (char *)NULL);
        _exit(127);
    }
    waitpid(pid, NULL, 0);
    return pid;     /* the new session's id, and its process group's: the command and what it starts */
}

void server_spawn(const char *command) { server_spawn_group(command); }

static void notify(const char *urgency, const char *summary, const char *body) {
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        setsid();
        pid_t inner = fork();
        if (inner != 0) _exit(0);
        child_reset();
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
        execlp("notify-send", "notify-send", "-a", "pacland", "-u", urgency, summary, body, (char *)NULL);
        _exit(127);            /* not installed: nothing to do */
    }
    waitpid(pid, NULL, 0);
}

void server_notify(const char *summary, const char *body) { notify("normal", summary, body); }
void server_notify_low(const char *summary, const char *body) { notify("low", summary, body); }

static void start_startup_command(const char *cmd) {
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0) fds[0] = fds[1] = -1;
    pid_t pid = fork();
    if (pid < 0) { wlr_log_errno(WLR_ERROR, "fork"); goto out; }
    if (pid == 0) {
        child_reset();
        if (fds[0] >= 0) dup2(fds[0], 0);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    struct startup_proc *p = realloc(srv.procs, (srv.n_procs + 1) * sizeof *p);
    if (!p) { kill(pid, SIGTERM); goto out; }
    srv.procs = p;
    if (fds[1] >= 0) fcntl(fds[1], F_SETFL, O_NONBLOCK);
    srv.procs[srv.n_procs++] = (struct startup_proc){ pid, fds[1] };
    fds[1] = -1;
out:
    if (fds[0] >= 0) close(fds[0]);
    if (fds[1] >= 0) close(fds[1]);
}

/* The same facts as the status line, one "key=value" per line, in $XDG_RUNTIME_DIR/pacland-SOCKET.state
 * (also in $PACLAND_STATE), for programs that were not started by us. It is replaced as a whole
 * (atomic_write), so a reader never sees half of it, and inotify sees it change. */
static void write_state_file(const char *layout, const char *shown, const char *title) {
    if (!srv.state_path) return;
    char text[PATH_MAX + 512];
    int n = snprintf(text, sizeof text, "layout=%s\nshown=%s\nfocus=%s\n", layout, shown, title);
    if (n < 0 || (size_t)n >= sizeof text) return;
    atomic_write(srv.state_path, text, (size_t)n);
}

/* One line of text for the standard input of the startup commands, and the state file, when the
 * layout, the shown workspaces or the focused window change. The line is dropped if a command does
 * not read it (never blocks), and the pipe is closed when the command is gone. */
void server_status(void) {
    if (!srv.focus_output) return;
    struct output *o = srv.focus_output;
    static const char *const names[] = { "tile", "floating", "monocle", "previous" };
    char shown[64] = "", line[700];
    size_t len = 0;
    for (int i = 0; i < WS_COUNT; i++)
        if (o->shown & (1u << i)) len += (size_t)snprintf(shown + len, sizeof shown - len, "%s%d", len ? "," : "", i + 1);
    char title[256] = "";
    if (srv.focused) {
        snprintf(title, sizeof title, "%s", view_title(srv.focused));
        for (char *c = title; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
    }
    int n = snprintf(line, sizeof line, "status layout=%s shown=%s focus=%s\n", names[o->layout], shown, title);
    static char last[700];
    if (n <= 0 || !strcmp(line, last)) return;
    snprintf(last, sizeof last, "%s", line);
    write_state_file(names[o->layout], shown, title);
    for (size_t i = 0; i < srv.n_procs; i++) {
        if (srv.procs[i].in < 0) continue;
        ssize_t w = write(srv.procs[i].in, line, (size_t)n);
        if (w < 0 && errno == EPIPE) { close(srv.procs[i].in); srv.procs[i].in = -1; }
    }
}

/* ---- configuration problems and reload ---- */

static char problems[2048];

static void report_problem(void *ud, const char *file, int line, const char *msg, bool is_error) {
    (void)ud;
    char text[400];
    if (file && line) snprintf(text, sizeof text, "%s:%d: %s", file, line, msg);
    else if (file) snprintf(text, sizeof text, "%s: %s", file, msg);
    else snprintf(text, sizeof text, "%s", msg);
    fprintf(stderr, "pacland: %s: %s\n", is_error ? "error" : "warning", text);
    size_t len = strlen(problems);
    if (len + strlen(text) + 2 < sizeof problems) snprintf(problems + len, sizeof problems - len, "%s\n", text);
}

void server_apply_mod_defaults(struct config *c, bool cli_mod_set, enum modifier cli_mod) {
    if (cli_mod_set) {
        c->mod = cli_mod;
        c->mod_set = true;
    } else if (srv.nested && !c->mod_set) {
        c->mod = MOD_ALT;      /* the host window manager would take the Super key */
    }
}

static bool cli_mod_set;
static enum modifier cli_mod;

void server_set_cli_mod(enum modifier m) { cli_mod_set = true; cli_mod = m; }

static void views_reconfigure(void) {
    bar_theme_changed();
    struct view *v;
    wl_list_for_each(v, &srv.views, link) {
        if (srv.config.window_bars && !v->bar) v->bar = bar_create(v);
        else if (!srv.config.window_bars && v->bar) { bar_destroy(v->bar); v->bar = NULL; }
        if (v->bar) bar_update(v);
    }
    arrange_all();
    wl_list_for_each(v, &srv.views, link) view_refresh_colors(v);
    view_refresh_dim();
}

/* ---- the "env", "askpass" and "ssh_agent" settings ---- */

/* What each variable was before one of them changed it, so that a reload starts from the same
 * environment: a removed line is undone, and "PATH=$HOME/bin:$PATH" does not grow. */
static struct env_before { char *name, *value; } *env_before;
static size_t n_env_before;

static void env_restore(void) {
    while (n_env_before) {   /* the latest first: a name may be set twice */
        struct env_before *b = &env_before[--n_env_before];
        if (b->value) setenv(b->name, b->value, 1);
        else unsetenv(b->name);
        free(b->name);
        free(b->value);
    }
    free(env_before);
    env_before = NULL;
}

static void env_set(const char *assignment, bool expand) {
    const char *eq = strchr(assignment, '=');
    char *name = strndup(assignment, (size_t)(eq - assignment));
    char *value = expand ? config_expand_env(eq + 1) : strdup(eq + 1);
    const char *old = name ? getenv(name) : NULL;
    char *saved = old ? strdup(old) : NULL;
    if (!name || !value || (old && !saved)) { free(name); free(value); free(saved); return; }
    env_before[n_env_before++] = (struct env_before){ name, saved };
    setenv(name, value, 1);
    free(value);
}

/* "askpass" and "ssh_agent" first, so an "env" line wins; those in the order of the file, so a line
 * can use the variables of the ones before it. */
static void env_apply(void) {
    const struct config *c = &srv.config;
    char *auth[AUTH_ENV_MAX];
    size_t n_auth = config_auth_env(c, auth);
    if (n_auth + c->n_env) env_before = calloc(n_auth + c->n_env, sizeof *env_before);
    for (size_t i = 0; i < n_auth; i++) {
        if (env_before) env_set(auth[i], false);
        free(auth[i]);
    }
    if (!env_before) return;
    for (size_t i = 0; i < c->n_env; i++) env_set(c->env[i], true);
}

#ifndef PACLAND_TEST
/* D-Bus-activated programs (portals, file dialogs) and systemd user services only find the
 * compositor, and see the "env" settings, if they are told. `base` is a list of variable names and
 * `then` a command to run afterwards. A nested session leaves the host session's alone. */
static void export_activation_environment(const char *base, const char *then) {
    if (srv.nested || (!*base && !n_env_before)) return;
    char *names = NULL, *cmd = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&names, &len);
    if (!f) return;
    fputs(base, f);
    /* only names the parser accepted: nothing here is special to the shell */
    for (size_t i = 0; i < n_env_before; i++) fprintf(f, " %s", env_before[i].name);
    if (fclose(f)) { free(names); return; }
    if (asprintf(&cmd, "command -v dbus-update-activation-environment >/dev/null 2>&1 && "
                       "dbus-update-activation-environment --systemd %s >/dev/null 2>&1; %s", names, then) >= 0) {
        server_spawn(cmd);
        free(cmd);
    }
    free(names);
}
#endif

void server_reload(void) {
    struct config fresh;
    config_init(&fresh);
    problems[0] = 0;
    struct config_diag d = { report_problem, NULL, 0, 0 };
    config_load(&fresh, srv.config_path, SYSCONFDIR, &d);
    server_apply_mod_defaults(&fresh, cli_mod_set, cli_mod);
    config_validate(&fresh, &d);
    if (d.errors) {
        config_free(&fresh);
        wlr_log(WLR_ERROR, "reload failed; keeping the old configuration");
        server_notify(_("pacland: reload failed, keeping the old configuration"), problems);
        return;
    }
    env_restore();
    config_free(&srv.config);
    srv.config = fresh;
    input_apply_config();
    env_apply();
#ifndef PACLAND_TEST
    export_activation_environment("", "");
#endif
    views_reconfigure();
    if (d.warnings) server_notify(_("pacland: configuration"), problems);
    else if (srv.config.notify_on_reload) server_notify_low("pacland", _("Configuration reloaded"));
}

/* ---- exit ---- */


static int on_quit_timeout(void *data) {
    (void)data;
    wl_display_terminate(srv.display);
    return 0;
}

static bool any_view_left(void) {
    struct view *v;
    wl_list_for_each(v, &srv.views, link) if (v->mapped) return true;
    return false;
}

void server_check_quit(void) {
    if (srv.quitting && !any_view_left()) wl_display_terminate(srv.display);
}

void server_quit(void) {
    if (srv.quitting) return;
    srv.quitting = true;
    struct view *v;
    wl_list_for_each(v, &srv.views, link) if (v->mapped) view_close(v);
    if (!any_view_left()) { wl_display_terminate(srv.display); return; }
    srv.quit_timer = wl_event_loop_add_timer(srv.loop, on_quit_timeout, NULL);
    wl_event_source_timer_update(srv.quit_timer, QUIT_GRACE_MS);
}

static int on_signal_quit(int sig, void *data) { (void)sig; (void)data; server_quit(); return 0; }
static int on_signal_hup(int sig, void *data) { (void)sig; (void)data; server_reload(); return 0; }
static int on_signal_chld(int sig, void *data) {
    (void)sig; (void)data;
    int status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0)
        for (size_t i = 0; i < srv.n_procs; i++)
            if (srv.procs[i].pid == pid) {
                srv.procs[i].pid = 0;
                if (srv.procs[i].in >= 0) { close(srv.procs[i].in); srv.procs[i].in = -1; }
            }
    return 0;
}

/* ---- setup ---- */

/* A client wants to capture a screen: it gets the pictures the screen is given (wlroots leaves the choice to us). */
static void on_output_capture(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_ext_output_image_capture_source_manager_v1_request_event *request = data;
    wlr_ext_output_image_capture_source_manager_v1_request_accept(request,
        wlr_ext_image_capture_source_v1_create_with_raw_output(request->output));
}

static bool setup(void) {
    srv.display = wl_display_create();
    srv.loop = wl_display_get_event_loop(srv.display);
    wl_list_init(&srv.views);
    wl_list_init(&srv.fstack);
    wl_list_init(&srv.outputs);
    wl_list_init(&srv.inhibitors);

    srv.backend = wlr_backend_autocreate(srv.loop, &srv.session);
    if (!srv.backend) { wlr_log(WLR_ERROR, "cannot create a backend (is a display or a seat available?)"); return false; }
    srv.renderer = wlr_renderer_autocreate(srv.backend);
    if (!srv.renderer) { wlr_log(WLR_ERROR, "cannot create a renderer"); return false; }
    wlr_renderer_init_wl_display(srv.renderer, srv.display);
    srv.allocator = wlr_allocator_autocreate(srv.backend, srv.renderer);
    if (!srv.allocator) { wlr_log(WLR_ERROR, "cannot create an allocator"); return false; }

    srv.compositor = wlr_compositor_create(srv.display, 6, srv.renderer);
    wlr_subcompositor_create(srv.display);
    wlr_data_device_manager_create(srv.display);

    srv.output_layout = wlr_output_layout_create(srv.display);
    srv.scene = wlr_scene_create();
    srv.scene_layout = wlr_scene_attach_output_layout(srv.scene, srv.output_layout);
    for (int i = 0; i < LYR_COUNT; i++) srv.layer[i] = wlr_scene_tree_create(&srv.scene->tree);

    srv.xdg_shell = wlr_xdg_shell_create(srv.display, 6);
    srv.layer_shell = wlr_layer_shell_v1_create(srv.display, 4);
    srv.deco_mgr = wlr_xdg_decoration_manager_v1_create(srv.display, 1);
    struct wlr_server_decoration_manager *sdm = wlr_server_decoration_manager_create(srv.display);
    wlr_server_decoration_manager_set_default_mode(sdm, WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);
    srv.activation = wlr_xdg_activation_v1_create(srv.display);
    srv.lock_mgr = wlr_session_lock_manager_v1_create(srv.display);
    srv.idle = wlr_idle_notifier_v1_create(srv.display);
    srv.idle_inhibit = wlr_idle_inhibit_v1_create(srv.display);
    srv.output_mgr = wlr_output_manager_v1_create(srv.display);
    srv.toplevel_mgr = wlr_foreign_toplevel_manager_v1_create(srv.display);
    srv.ws_mgr = wlr_ext_workspace_manager_v1_create(srv.display, 1);
    srv.cursor_shape = wlr_cursor_shape_manager_v1_create(srv.display, 1);
    srv.fractional = wlr_fractional_scale_manager_v1_create(srv.display, 1);
    srv.dialog_mgr = wlr_xdg_wm_dialog_v1_create(srv.display, 1);
    srv.vkbd_mgr = wlr_virtual_keyboard_manager_v1_create(srv.display);
    srv.vptr_mgr = wlr_virtual_pointer_manager_v1_create(srv.display);
    srv.tablet_mgr = wlr_tablet_v2_create(srv.display);
    srv.xdg_output = wlr_xdg_output_manager_v1_create(srv.display, srv.output_layout);

    wlr_viewporter_create(srv.display);
    wlr_single_pixel_buffer_manager_v1_create(srv.display);
    wlr_screencopy_manager_v1_create(srv.display);
    wlr_export_dmabuf_manager_v1_create(srv.display);
    /* The newer capture protocol: xdg-desktop-portal-wlr (OBS, browsers, Discord) uses it when it is there, and
     * otherwise falls back to wlr-screencopy, which gave OBS a picture that never changed. */
    struct wlr_ext_output_image_capture_source_manager_v1 *capture =
        wlr_ext_output_image_capture_source_manager_v1_create(srv.display, 1);
    srv.output_capture.notify = on_output_capture;
    wl_signal_add(&capture->events.capture_request, &srv.output_capture);
    wlr_ext_image_copy_capture_manager_v1_create(srv.display, 1);
    wlr_data_control_manager_v1_create(srv.display);
    wlr_primary_selection_v1_device_manager_create(srv.display);
    struct wlr_gamma_control_manager_v1 *gamma = wlr_gamma_control_manager_v1_create(srv.display);
    wlr_scene_set_gamma_control_manager_v1(srv.scene, gamma);
    struct wlr_presentation *pres = wlr_presentation_create(srv.display, srv.backend, 2);
    (void)pres;
    if (wlr_renderer_get_texture_formats(srv.renderer, WLR_BUFFER_CAP_DMABUF)) {
        struct wlr_linux_dmabuf_v1 *dmabuf = wlr_linux_dmabuf_v1_create_with_renderer(srv.display, 4, srv.renderer);
        if (dmabuf) wlr_scene_set_linux_dmabuf_v1(srv.scene, dmabuf);
    }
    /* Explicit sync: without it, clients that draw on the GPU (Firefox on NVIDIA) may be shown stale buffers. */
    int drm_fd = wlr_renderer_get_drm_fd(srv.renderer);
    if (getenv("PACLAND_NO_SYNCOBJ")) wlr_log(WLR_INFO, "explicit sync is off (PACLAND_NO_SYNCOBJ)");
    else if (drm_fd >= 0 && srv.renderer->features.timeline && srv.backend->features.timeline)
        wlr_linux_drm_syncobj_manager_v1_create(srv.display, 1, drm_fd);

    protocols_init();
    view_init_listeners();
    layer_init();
    dropzones_init();
    winws_init();
    lock_init();
    input_init();
    output_init();
#ifndef NO_XWAYLAND
    xwayland_init();
#endif
    return true;
}

static void teardown(void) {
    struct output *o;
    (void)o;
#ifndef PACLAND_TEST
    if (!srv.nested) {      /* the desktop services stop with the session */
        pid_t pid = fork();
        if (pid == 0) {
            child_reset();
            int nul = open("/dev/null", O_WRONLY);
            if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); }
            execlp("systemctl", "systemctl", "--user", "stop", "pacland-session.target", (char *)NULL);
            _exit(127);
        }
        if (pid > 0) waitpid(pid, NULL, 0);
    }
#endif
    for (size_t i = 0; i < srv.n_procs; i++) {
        if (srv.procs[i].pid > 0) kill(srv.procs[i].pid, SIGTERM);
        if (srv.procs[i].in >= 0) close(srv.procs[i].in);
    }
    if (srv.state_path) { unlink(srv.state_path); free(srv.state_path); srv.state_path = NULL; }
    env_restore();
    free(srv.procs);
    srv.procs = NULL;
    srv.n_procs = 0;
#ifndef NO_XWAYLAND
    xwayland_finish();
#endif
    wl_display_destroy_clients(srv.display);
    /* every listener of ours on a wlroots object must go before it is destroyed */
    struct wl_listener *ls[] = {
        &srv.new_output, &srv.new_xdg_toplevel, &srv.new_xdg_popup, &srv.new_input, &srv.new_layer_surface,
        &srv.new_decoration, &srv.activate, &srv.new_lock, &srv.new_idle_inhibitor, &srv.request_set_cursor,
        &srv.request_set_selection, &srv.request_set_primary_selection, &srv.request_start_drag, &srv.start_drag,
        &srv.cursor_motion, &srv.cursor_motion_abs, &srv.cursor_button, &srv.cursor_axis, &srv.cursor_frame,
        &srv.tablet_axis, &srv.tablet_proximity, &srv.tablet_tip, &srv.tablet_button,
        &srv.request_cursor_shape, &srv.output_manager_apply, &srv.output_manager_test, &srv.ws_commit,
        &srv.new_vkbd, &srv.new_vptr, &srv.output_layout_change, &srv.new_dialog,
        &srv.output_capture,
    };
    for (size_t i = 0; i < sizeof ls / sizeof *ls; i++) wl_list_remove(&ls[i]->link);
    wlr_xcursor_manager_destroy(srv.xcursor);
    wlr_cursor_destroy(srv.cursor);
    wlr_scene_node_destroy(&srv.scene->tree.node);
    wlr_allocator_destroy(srv.allocator);
    wlr_renderer_destroy(srv.renderer);
    wlr_backend_destroy(srv.backend);
    wl_display_destroy(srv.display);
    config_free(&srv.config);
    free(srv.config_path);
    free(srv.self_path);
}

#ifdef PACLAND_TEST
void test_driver_init(void);
#endif

#ifdef NO_XWAYLAND
#define ENV_DISPLAY ""
#else
#define ENV_DISPLAY " DISPLAY"
#endif

int server_run(const char *startup_command) {
    if (!setup()) { return 1; }
    const char *socket = wl_display_add_socket_auto(srv.display);
    if (!socket) { wlr_log(WLR_ERROR, "cannot create a Wayland socket"); teardown(); return 1; }
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (runtime && *runtime) {
        if (asprintf(&srv.state_path, "%s/pacland-%s.state", runtime, socket) < 0) srv.state_path = NULL;
        else setenv("PACLAND_STATE", srv.state_path, 1);
    }
    /* (before the backend starts: the first output already reports its state) */

    struct wl_event_source *sigs[4] = {
        wl_event_loop_add_signal(srv.loop, SIGINT, on_signal_quit, NULL),
        wl_event_loop_add_signal(srv.loop, SIGTERM, on_signal_quit, NULL),
        wl_event_loop_add_signal(srv.loop, SIGHUP, on_signal_hup, NULL),
        wl_event_loop_add_signal(srv.loop, SIGCHLD, on_signal_chld, NULL),
    };
    signal(SIGPIPE, SIG_IGN);

    if (!wlr_backend_start(srv.backend)) {
        wlr_log(WLR_ERROR, "cannot start the backend");
        teardown();
        return 1;
    }
#ifdef PACLAND_TEST
    test_driver_init();
#endif
    setenv("WAYLAND_DISPLAY", socket, 1);
    setenv("XDG_SESSION_TYPE", "wayland", 1);
    setenv("XDG_CURRENT_DESKTOP", "pacland", 1);
    unsetenv("DISPLAY");                   /* never the display of a session this one is nested in */
#ifndef NO_XWAYLAND
    if (srv.xwayland) setenv("DISPLAY", srv.xwayland->display_name, 1);
#endif
    /* Toolkits that default to X11 must be told to use Wayland; X11 programs use DISPLAY. Set only if the
     * user has not chosen otherwise. */
    setenv("QT_QPA_PLATFORM", "wayland", 0);
    setenv("GDK_BACKEND", "wayland", 0);
    setenv("SDL_VIDEODRIVER", "wayland", 0);
    setenv("MOZ_ENABLE_WAYLAND", "1", 0);
    setenv("ELECTRON_OZONE_PLATFORM_HINT", "wayland", 0);

    env_apply();                           /* after ours: the user's choice wins */

#ifndef PACLAND_TEST
    /* Reaching graphical-session.target starts the user services of the desktop (the wallpaper,
     * notifications...); they need these variables, hence the order. */
    export_activation_environment("WAYLAND_DISPLAY" ENV_DISPLAY " XDG_CURRENT_DESKTOP XDG_SESSION_TYPE QT_QPA_PLATFORM GDK_BACKEND",
                                  "systemctl --user start pacland-session.target >/dev/null 2>&1");
#endif
    if (problems[0]) server_notify(_("pacland: configuration problems"), problems);
    /* "$bar", "$launcher" and "$polyauth" stand for the commands of those settings. */
    for (size_t i = 0; i < srv.config.n_startup; i++) {
        const char *line = srv.config.startup[i];
        bool is_bar = !strcmp(line, "$bar"), is_launcher = !strcmp(line, "$launcher"), is_polyauth = !strcmp(line, "$polyauth");
        if (!is_bar && !is_launcher && !is_polyauth) { start_startup_command(line); continue; }
        char *cmd = is_bar ? config_bar(&srv.config) : is_polyauth ? config_polyauth(&srv.config) : config_launcher(&srv.config);
        if (cmd) { start_startup_command(cmd); free(cmd); }
    }
    if (startup_command) start_startup_command(startup_command);
    wlr_log(WLR_INFO, "running on WAYLAND_DISPLAY=%s", socket);

    server_status();
    wl_display_run(srv.display);
    for (int i = 0; i < 4; i++) wl_event_source_remove(sigs[i]);
    teardown();
    return 0;
}

/* Used by main() to collect messages about the configuration. */
void server_collect_problems(struct config_diag *d) {
    d->fn = report_problem;
    d->ud = NULL;
}
