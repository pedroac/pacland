/* Window bars: a colored rectangle, with the icon and title and the close button drawn with cairo into
 * buffers of their own, each redrawn only when something it shows changes. Nothing here is allocated when window_bars = false. */
#include <cairo.h>
#include <cairo-ft.h>
#include <drm_fourcc.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wlr/interfaces/wlr_buffer.h>

#include <wlr/util/log.h>
#include "barlogic.h"
#include "server.h"
#include "tunables.h"


static struct pix_pool pool;

struct bar_buf {
    struct wlr_buffer base;
    void *data;
    size_t size;
    int stride;
};

static void bar_buf_destroy(struct wlr_buffer *b) {
    struct bar_buf *bb = wl_container_of(b, bb, base);
    pix_pool_give(&pool, bb->data, bb->size);
    free(bb);
}

static bool bar_buf_begin(struct wlr_buffer *b, uint32_t flags, void **data, uint32_t *format, size_t *stride) {
    (void)flags;
    struct bar_buf *bb = wl_container_of(b, bb, base);
    *data = bb->data;
    *format = DRM_FORMAT_ARGB8888;
    *stride = (size_t)bb->stride;
    return true;
}

static void bar_buf_end(struct wlr_buffer *b) { (void)b; }

static const struct wlr_buffer_impl bar_buf_impl = {
    .destroy = bar_buf_destroy,
    .begin_data_ptr_access = bar_buf_begin,
    .end_data_ptr_access = bar_buf_end,
};

struct bar_state {
    int w, h;
    double scale;
    bool focused, urgent, hover;
    int group;
    struct theme_color fg;      /* what the icon, the title and the close button are drawn in */
    char title[256];
    char app_id[128];
};

/* The title as it was cut to fit: right for any width from lo up to (not including) hi. */
struct title_fit {
    bool valid;
    char title[256];
    double size;
    unsigned gen;
    double lo, hi;
    char text[300];
};

struct bar {
    struct view *view;
    struct wlr_scene_tree *tree;
    struct wlr_scene_rect *bg;          /* the color: any width, nothing drawn */
    struct wlr_scene_buffer *lead;      /* the icon and the title, from the left */
    struct wlr_scene_buffer *close;     /* the close button, at the right end */
    struct bar_state lead_drawn, close_drawn;
    bool lead_have, close_have;
    bool lead_dirty, close_dirty;       /* drawn is newer than the buffer: bar_flush draws it */
    bool lead_stale;                    /* the width changed during a resize: drawn again when it ends */
    int lead_cur_w, lead_cur_h;         /* what the lead node shows, in logical pixels */
    double lead_cur_sc;
    int want_lead_w;                    /* the room the lead has now */
    float bg_color[4];
    bool hover;
    struct title_fit fit;
};

static void bar_forget(struct bar *b) { b->lead_have = b->close_have = false; }

/* ---- font ---- */

static unsigned font_gen;       /* changes when the font may have: the cut titles are no longer right */

/* A context to measure the title with before its buffer is made (see measure_context). */
static cairo_surface_t *measure_surf;
static cairo_t *measure_cr;

static FT_Library ft_lib;
static cairo_font_face_t *font_face;
static bool font_tried;
static cairo_font_face_t *family_face;      /* the configured family, resolved once */
static char family_name[128];

static cairo_font_face_t *get_font(void) {
    if (font_tried) return font_face;
    font_tried = true;
    const char *f = srv.config.font;
    if (f && strchr(f, '/')) {
        FT_Face face;
        if (!ft_lib && FT_Init_FreeType(&ft_lib)) ft_lib = NULL;
        if (ft_lib && FT_New_Face(ft_lib, f, 0, &face) == 0)
            font_face = cairo_ft_font_face_create_for_ft_face(face, 0);
        else
            wlr_log(WLR_ERROR, "cannot load the font %s", f);
    }
    return font_face;
}

static void set_font(cairo_t *cr, double size) {
    cairo_font_face_t *face = get_font();
    if (!face) {
        const char *family = srv.config.font && *srv.config.font && !strchr(srv.config.font, '/') ? srv.config.font : "sans-serif";
        if (!family_face || strcmp(family_name, family)) {
            if (family_face) cairo_font_face_destroy(family_face);
            snprintf(family_name, sizeof family_name, "%s", family);
            family_face = cairo_toy_font_face_create(family_name, CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        }
        face = family_face;
    }
    if (face) cairo_set_font_face(cr, face);
    cairo_set_font_size(cr, size);
}

/* ---- icons ---- */

static struct icon_entry {
    char name[96];
    int px;
    cairo_surface_t *surface;
    bool pending;           /* being drawn by the SVG tool */
} icon_cache[ICON_CACHE];
static int icon_used;

static bool exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool is_svg(const char *path) {
    size_t n = strlen(path);
    return n > 4 && !strcmp(path + n - 4, ".svg");
}

/* A PNG scaled to px x px. */
static cairo_surface_t *scaled_png(cairo_surface_t *png, int px) {
    int w = cairo_image_surface_get_width(png), h = cairo_image_surface_get_height(png);
    if (cairo_surface_status(png) != CAIRO_STATUS_SUCCESS || w <= 0 || h <= 0) return NULL;
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
    cairo_t *cr = cairo_create(s);
    cairo_scale(cr, (double)px / w, (double)px / h);
    cairo_set_source_surface(cr, png, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    return s;
}

static cairo_surface_t *load_png_file(const char *path, int px) {
    cairo_surface_t *png = cairo_image_surface_create_from_png(path);
    cairo_surface_t *s = scaled_png(png, px);
    cairo_surface_destroy(png);
    return s;
}

#ifndef NO_SVG
/* SVG is drawn by rsvg-convert, run for the purpose and gone again: librsvg and what it pulls in
 * (GLib, libxml2, ICU...) would otherwise sit in the compositor for good, several times its own
 * size, to draw a few icons once each. The tool is optional: without it SVG files are not even
 * looked at. It runs beside the event loop, so a slow tool never holds up a frame: the bar shows
 * the generic icon and is redrawn when the picture arrives. */
#define SVG_OUT_MAX (512 * 1024)
#define SVG_OUT_START (32 * 1024)     /* grown as the output arrives: most icons are a few KB */
#define SVG_WAIT_MS 3000
#define SVG_JOBS 4

static struct svg_job {
    int entry, px;
    pid_t pid;
    int fd;
    struct wl_event_source *src, *timer;
    unsigned char *buf;
    size_t len, cap;
} *svg_jobs[SVG_JOBS];
static int svg_running;
static bool tool_missing;
static void repaint_bars(void);

static bool svg_ok(void) { return !tool_missing; }

static void svg_free(struct svg_job *j, bool kill_it) {
    for (int i = 0; i < SVG_JOBS; i++) if (svg_jobs[i] == j) { svg_jobs[i] = NULL; svg_running--; }
    if (j->src) wl_event_source_remove(j->src);
    if (j->timer) wl_event_source_remove(j->timer);
    close(j->fd);
    if (kill_it) kill(j->pid, SIGKILL);     /* the SIGCHLD handler reaps it */
    free(j->buf);
    free(j);
}

struct mem_png { const unsigned char *p; size_t len, pos; };

static cairo_status_t mem_png_read(void *closure, unsigned char *data, unsigned int n) {
    struct mem_png *m = closure;
    if (m->len - m->pos < n) return CAIRO_STATUS_READ_ERROR;
    memcpy(data, m->p + m->pos, n);
    m->pos += n;
    return CAIRO_STATUS_SUCCESS;
}

/* The picture the tool wrote, centred in px x px (it keeps the proportions). */
static cairo_surface_t *decode_svg_output(const unsigned char *buf, size_t len, int px) {
    struct mem_png m = { buf, len, 0 };
    cairo_surface_t *img = cairo_image_surface_create_from_png_stream(mem_png_read, &m);
    int w = cairo_image_surface_get_width(img), h = cairo_image_surface_get_height(img);
    if (cairo_surface_status(img) != CAIRO_STATUS_SUCCESS || w <= 0 || h <= 0) {
        cairo_surface_destroy(img);
        return NULL;
    }
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
    cairo_t *cr = cairo_create(s);
    double k = (double)px / (w > h ? w : h);
    cairo_translate(cr, (px - w * k) / 2, (px - h * k) / 2);
    cairo_scale(cr, k, k);
    cairo_set_source_surface(cr, img, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(img);
    return s;
}

static void svg_done(struct svg_job *j, bool ok) {
    cairo_surface_t *s = ok ? decode_svg_output(j->buf, j->len, j->px) : NULL;
    int entry = j->entry;
    svg_free(j, !ok);
    icon_cache[entry].surface = s;
    icon_cache[entry].pending = false;
    repaint_bars();
}

static int on_svg_readable(int fd, uint32_t mask, void *data) {
    struct svg_job *j = data;
    (void)mask;
    for (;;) {
        if (j->len == j->cap) {
            size_t cap = j->cap * 2 < SVG_OUT_MAX ? j->cap * 2 : SVG_OUT_MAX;
            unsigned char *nb = realloc(j->buf, cap);
            if (!nb) { svg_done(j, false); return 0; }
            j->buf = nb;
            j->cap = cap;
        }
        ssize_t n = read(fd, j->buf + j->len, j->cap - j->len);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == EAGAIN) return 0;
        if (n <= 0) { svg_done(j, n == 0); return 0; }      /* the end, or a failure */
        j->len += (size_t)n;
        if (j->len == SVG_OUT_MAX) { svg_done(j, false); return 0; }   /* too much */
    }
}

static int on_svg_timeout(void *data) { svg_done(data, false); return 0; }

/* Starts the tool on an absolute path (no shell, so nothing in the name is taken for an option).
 * Returns false if it could not be started. */
static bool svg_start(int entry, const char *path, int px) {
    if (path[0] != '/') return false;
    char dim[16];
    snprintf(dim, sizeof dim, "%d", px);
    char *argv[] = { "rsvg-convert", "-a", "-w", dim, "-h", dim, "-f", "png", (char *)path, NULL };
    /* Nothing of ours goes along. Without a session bus address the tool's GIO cannot ask D-Bus
     * to start a virtual file system daemon for a file it reads straight from disk. */
    static char *const clean_env[] = { (char *)"GIO_USE_VFS=local", NULL };

    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0) return false;
    fcntl(fds[0], F_SETFL, O_NONBLOCK);     /* our end only: the tool writes with blocking calls */
    struct svg_job *j = calloc(1, sizeof *j);
    if (j && (j->buf = malloc(SVG_OUT_START))) j->cap = SVG_OUT_START;
    if (!j || !j->buf) {
        if (j) free(j);
        close(fds[0]); close(fds[1]);
        return false;
    }

    /* the compositor blocks and handles signals: the tool starts with none of that */
    sigset_t none, dfl;
    sigemptyset(&none);
    sigemptyset(&dfl);
    sigaddset(&dfl, SIGPIPE); sigaddset(&dfl, SIGINT); sigaddset(&dfl, SIGTERM);
    sigaddset(&dfl, SIGHUP); sigaddset(&dfl, SIGCHLD);
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    posix_spawnattr_setsigmask(&at, &none);
    posix_spawnattr_setsigdefault(&at, &dfl);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addopen(&fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    int err = posix_spawnp(&j->pid, "rsvg-convert", &fa, &at, argv, clean_env);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    close(fds[1]);
    if (err) {
        if (err == ENOENT) tool_missing = true;
        close(fds[0]);
        free(j->buf); free(j);
        return false;
    }

    j->fd = fds[0];
    j->entry = entry;
    j->px = px;
    j->src = wl_event_loop_add_fd(srv.loop, j->fd, WL_EVENT_READABLE, on_svg_readable, j);
    j->timer = wl_event_loop_add_timer(srv.loop, on_svg_timeout, j);
    if (!j->src || !j->timer) { svg_free(j, true); return false; }
    wl_event_source_timer_update(j->timer, SVG_WAIT_MS);
    for (int i = 0; i < SVG_JOBS; i++) if (!svg_jobs[i]) { svg_jobs[i] = j; svg_running++; break; }
    return true;
}

static void svg_cancel_all(void) {
    for (int i = 0; i < SVG_JOBS; i++) if (svg_jobs[i]) svg_free(svg_jobs[i], true);
    tool_missing = false;       /* look for the tool again: it may have been installed since */
}
#else
static bool svg_ok(void) { return false; }
#endif

static bool find_in_theme(const char *name, char *path, size_t size) {
    static const char *const themes[] = { "hicolor", "Adwaita", "breeze", "breeze-dark", "Papirus", "AdwaitaLegacy" };
    static const char *const sizes[] = { "scalable", "48x48", "64x64", "32x32", "128x128", "256x256", "24x24", "22x22", "16x16" };
    static const char *const exts[] = { "svg", "png" };
    for (int e = svg_ok() ? 0 : 1; e < 2; e++)
        for (size_t t = 0; t < sizeof themes / sizeof *themes; t++)
            for (size_t z = 0; z < sizeof sizes / sizeof *sizes; z++) {
                snprintf(path, size, "/usr/share/icons/%s/%s/apps/%s.%s", themes[t], sizes[z], name, exts[e]);
                if (exists(path)) return true;
            }
    for (int e = svg_ok() ? 0 : 1; e < 2; e++) {
        snprintf(path, size, "/usr/share/pixmaps/%s.%s", name, exts[e]);
        if (exists(path)) return true;
    }
    return false;
}

/* The Icon= line of the application's .desktop file, if there is one. */
static bool desktop_icon(const char *app_id, char *out, size_t size) {
    static const char *const dirs[] = { "/usr/share/applications", "/usr/local/share/applications" };
    for (size_t i = 0; i < 2; i++) {
        char path[512];
        snprintf(path, sizeof path, "%s/%s.desktop", dirs[i], app_id);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        char line[512];
        bool found = false;
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "Icon=", 5)) {
                line[strcspn(line, "\r\n")] = 0;
                snprintf(out, size, "%.*s", (int)size - 1, line + 5);
                found = true;
                break;
            }
        fclose(f);
        if (found) return true;
    }
    return false;
}

/* The file of the application's icon, if the theme has one. */
static bool locate_icon(const char *app_id, char *path, size_t size) {
    char name[128];
    bool found = false;
    if (desktop_icon(app_id, name, sizeof name)) {
        if (name[0] == '/' && exists(name)) { snprintf(path, size, "%s", name); found = true; }
        else found = find_in_theme(name, path, size);
    }
    if (!found) found = find_in_theme(app_id, path, size);
    if (!found) {   /* "org.gnome.Nautilus" -> "nautilus" */
        const char *dot = strrchr(app_id, '.');
        if (dot && dot[1]) {
            snprintf(name, sizeof name, "%s", dot + 1);
            for (char *c = name; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;
            found = find_in_theme(name, path, size);
        }
    }
    return found;
}

/* NULL while the icon is not there (none found, or an SVG still being drawn). */
static cairo_surface_t *get_icon(const char *app_id, int px) {
    /* the client chooses the app id: it must not lead to a file outside the icon directories */
    if (!*app_id || srv.config.icons == ICONS_NONE || strchr(app_id, '/') || app_id[0] == '.') return NULL;
    for (int i = 0; i < icon_used; i++)
        if (icon_cache[i].px == px && !strcmp(icon_cache[i].name, app_id)) return icon_cache[i].surface;
    char path[512];
    cairo_surface_t *s = NULL;
    bool pending = false;
    bool room = icon_used < ICON_CACHE && strlen(app_id) < sizeof icon_cache[0].name;
    if (locate_icon(app_id, path, sizeof path)) {
        if (!is_svg(path)) s = load_png_file(path, px);
#ifndef NO_SVG
        else if (!room || svg_running >= SVG_JOBS) return NULL;   /* asked again at the next redraw */
        else {
            pending = svg_start(icon_used, path, px);
            if (!pending && tool_missing && locate_icon(app_id, path, sizeof path))   /* no tool: a PNG, if any */
                s = load_png_file(path, px);
        }
#endif
    }
    if (room) {   /* misses are cached too */
        struct icon_entry *e = &icon_cache[icon_used++];
        snprintf(e->name, sizeof e->name, "%.*s", (int)sizeof e->name - 1, app_id);
        e->px = px;
        e->surface = s;
        e->pending = pending;
    } else if (s) {
        /* cache full: draw and forget (rare) */
        static cairo_surface_t *spare;
        if (spare) cairo_surface_destroy(spare);
        spare = s;
    }
    return s;
}

#ifndef NO_SVG
/* a picture arrived: every bar is drawn again (the ones waiting for a free tool slot ask again) */
static void repaint_bars(void) {
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->bar) {
            bar_forget(v->bar);
            bar_update(v);
        }
}
#endif

void bar_theme_changed(void) {
    /* a new font or icon policy: forget what was loaded, and repaint every bar */
#ifndef NO_SVG
    svg_cancel_all();
#endif
    for (int i = 0; i < icon_used; i++) if (icon_cache[i].surface) cairo_surface_destroy(icon_cache[i].surface);
    icon_used = 0;
    pix_pool_clear(&pool);      /* blocks of the old sizes and scales */
    if (font_face) { cairo_font_face_destroy(font_face); font_face = NULL; }
    if (family_face) { cairo_font_face_destroy(family_face); family_face = NULL; }
    if (measure_cr) { cairo_destroy(measure_cr); measure_cr = NULL; }
    if (measure_surf) { cairo_surface_destroy(measure_surf); measure_surf = NULL; }
    family_name[0] = 0;
    font_tried = false;
    font_gen++;
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->bar) bar_forget(v->bar);
}

/* ---- geometry ---- */

int bar_height_for_scale(double text_scale) {
    int h = (int)lround(BAR_BASE_HEIGHT * text_scale);
    return h < 16 ? 16 : h;
}

static int bar_h(void) { return bar_height_for_scale(srv.config.text_scale); }

int bar_hit(struct view *v, double lx, double ly) {
    int bw = theme_border_width(), h = bar_h();
    struct wlr_box b = { v->box.x + bw, v->box.y + bw, v->box.width - 2 * bw, h };
    if (lx < b.x || ly < b.y || lx >= b.x + b.width || ly >= b.y + b.height) return 0;
    return lx >= b.x + b.width - h ? 2 : 1;
}

/* ---- drawing ---- */

static double advance(void *ctx, const char *text) {
    cairo_text_extents_t ex;
    cairo_text_extents(ctx, text, &ex);
    return ex.x_advance;
}

/* Where the icon and the title go in a lead of width lw and height h, and the room the title has. */
struct lead_layout { int pad, x, icon_px, max_w; };
static struct lead_layout lead_layout(int lw, int h) {
    struct lead_layout l;
    l.pad = h / 5 > 3 ? h / 5 : 3;
    l.icon_px = h - 2 * l.pad;
    l.x = l.pad;
    if (srv.config.icons != ICONS_NONE && l.icon_px >= 8) l.x += l.icon_px + l.pad;
    l.max_w = lw - l.x - l.pad;
    return l;
}

/* A context to measure the title with before the buffer is made: the buffer is only as wide as what
 * is drawn into it, so its width has to be known first. Kept for the next draw. */
static cairo_t *measure_context(void) {
    if (!measure_cr) {
        measure_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
        if (cairo_surface_status(measure_surf) != CAIRO_STATUS_SUCCESS) {
            cairo_surface_destroy(measure_surf);
            measure_surf = NULL;
            return NULL;
        }
        measure_cr = cairo_create(measure_surf);
        if (cairo_status(measure_cr) != CAIRO_STATUS_SUCCESS) {
            cairo_destroy(measure_cr);
            measure_cr = NULL;
            return NULL;
        }
    }
    return measure_cr;
}

static void draw_generic_icon(cairo_t *cr, double x, double y, double s, struct theme_color fg) {
    cairo_set_source_rgba(cr, fg.r, fg.g, fg.b, 0.9);
    cairo_set_line_width(cr, 1.5);
    cairo_rectangle(cr, x + 1, y + 2, s - 2, s - 4);
    cairo_stroke(cr);
    cairo_move_to(cr, x + 1, y + s * 0.35);
    cairo_line_to(cr, x + s - 1, y + s * 0.35);
    cairo_stroke(cr);
}

static void bar_colors(const struct bar_state *st, struct theme_color *bg, struct theme_color *fg) {
    if (st->urgent) theme_urgent(bg);
    else if (st->focused) theme_focus(bg, st->group);
    else theme_neutral(bg, st->group);
    theme_text_on(bg, fg);
}

/* A buffer being drawn: transparent to begin with, in logical pixels (the context is scaled). */
struct canvas {
    struct bar_buf *bb;
    cairo_surface_t *surf;
    cairo_t *cr;
};

static bool canvas_begin(struct canvas *c, int w, int h, double sc) {
    int pw = (int)ceil(w * sc), ph = (int)ceil(h * sc);
    c->bb = calloc(1, sizeof *c->bb);
    if (!c->bb) return false;
    c->bb->stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, pw);
    c->bb->data = pix_pool_take(&pool, (size_t)c->bb->stride * (size_t)ph, &c->bb->size);
    if (!c->bb->data) { free(c->bb); return false; }
    wlr_buffer_init(&c->bb->base, &bar_buf_impl, pw, ph);
    c->surf = cairo_image_surface_create_for_data(c->bb->data, CAIRO_FORMAT_ARGB32, pw, ph, c->bb->stride);
    c->cr = cairo_create(c->surf);
    cairo_scale(c->cr, sc, sc);
    cairo_set_operator(c->cr, CAIRO_OPERATOR_SOURCE);       /* the block is reused: every pixel is written */
    cairo_set_source_rgba(c->cr, 0, 0, 0, 0);
    cairo_paint(c->cr);
    cairo_set_operator(c->cr, CAIRO_OPERATOR_OVER);
    return true;
}

static void canvas_end(struct canvas *c, struct wlr_scene_buffer *node) {
    cairo_destroy(c->cr);
    cairo_surface_destroy(c->surf);
    wlr_scene_buffer_set_buffer(node, &c->bb->base);
    wlr_buffer_drop(&c->bb->base);
}

/* The lead is shown at the size it was drawn, or cropped (not scaled) when there is less room: the pixels
 * stay one to one, so the text is never stretched. More room shows the color around it. */
static void lead_geometry(struct bar *b) {
    if (!b->lead_cur_w) return;
    struct bar_crop c = bar_lead_crop(b->want_lead_w, b->lead_cur_w, b->lead_cur_h, b->lead_cur_sc);
    if (c.cropped) {
        struct wlr_fbox src = { 0, 0, c.src_w, c.src_h };
        wlr_scene_buffer_set_source_box(b->lead, &src);
    } else wlr_scene_buffer_set_source_box(b->lead, NULL);
    wlr_scene_buffer_set_dest_size(b->lead, c.w, c.h);
}

/* The buffer holds the icon and the title only, not the empty room to their right: it is as wide as
 * what is drawn, so a wide window does not keep a wide block of transparent pixels, and a resize
 * that does not change the cut does not draw it again. */
static void draw_lead(struct bar *b) {
    const struct bar_state *st = &b->lead_drawn;
    int lw = st->w - st->h, h = st->h;
    double sc = st->scale;
    if (lw < 1) return;
    struct lead_layout L = lead_layout(lw, h);
    struct title_fit *f = &b->fit;
    bool has_title = *st->title != 0;
    if (has_title && !(f->valid && f->gen == font_gen && f->size == h * 0.5 &&
                       L.max_w >= f->lo && L.max_w < f->hi && !strcmp(f->title, st->title))) {
        cairo_t *mcr = measure_context();
        if (mcr) {
            /* The same scale as the canvas the title is drawn on: cairo keys its scaled fonts by the
             * matrix, and a different one here would make it keep a second scaled font. */
            cairo_identity_matrix(mcr);
            cairo_scale(mcr, sc, sc);
            set_font(mcr, h * 0.5);
            bar_fit_title(advance, mcr, st->title, L.max_w > 0 ? L.max_w : 0, f->text, sizeof f->text, &f->lo, &f->hi);
            snprintf(f->title, sizeof f->title, "%s", st->title);
            f->size = h * 0.5;
            f->gen = font_gen;
            f->valid = true;
        }
    }
    int content_w = L.x;
    if (has_title && f->valid && f->text[0]) content_w = L.x + (int)ceil(f->lo) + L.pad;
    if (content_w < 1) content_w = 1;

    struct canvas c;
    if (!canvas_begin(&c, content_w, h, sc)) return;
    cairo_t *cr = c.cr;
    const struct theme_color fg = st->fg;

    if (srv.config.icons != ICONS_NONE && L.icon_px >= 8) {
        cairo_surface_t *ic = get_icon(st->app_id, (int)ceil(L.icon_px * sc));
        if (ic) {
            cairo_save(cr);
            cairo_translate(cr, L.pad, L.pad);
            cairo_scale(cr, 1 / sc, 1 / sc);
            cairo_set_source_surface(cr, ic, 0, 0);
            cairo_paint(cr);
            cairo_restore(cr);
        } else draw_generic_icon(cr, L.pad, L.pad, L.icon_px, fg);
    }

    if (has_title && f->valid && f->text[0] && L.max_w > 8) {
        set_font(cr, h * 0.5);
        cairo_font_extents_t fe;
        cairo_font_extents(cr, &fe);
        cairo_set_source_rgb(cr, fg.r, fg.g, fg.b);
        cairo_move_to(cr, L.x, (h - fe.height) / 2 + fe.ascent);
        cairo_show_text(cr, f->text);
    }
    canvas_end(&c, b->lead);
    b->lead_cur_w = content_w;
    b->lead_cur_h = h;
    b->lead_cur_sc = sc;
    lead_geometry(b);
}

static void draw_close(struct bar *b) {
    const struct bar_state *st = &b->close_drawn;
    int h = st->h;
    struct canvas c;
    if (!canvas_begin(&c, h, h, st->scale)) return;
    cairo_t *cr = c.cr;
    const struct theme_color fg = st->fg;

    double size = h * 0.55, cx = (h - size) / 2, cy = cx;
    if (st->hover) {
        cairo_set_source_rgba(cr, fg.r, fg.g, fg.b, 0.25);
        cairo_rectangle(cr, 0, 0, h, h);
        cairo_fill(cr);
    }
    cairo_set_source_rgb(cr, fg.r, fg.g, fg.b);
    cairo_set_line_width(cr, (srv.config.contrast == CONTRAST_HIGH ? 2.5 : 1.6) * h / BAR_BASE_HEIGHT);
    cairo_move_to(cr, cx + size * 0.2, cy + size * 0.2);
    cairo_line_to(cr, cx + size * 0.8, cy + size * 0.8);
    cairo_move_to(cr, cx + size * 0.8, cy + size * 0.2);
    cairo_line_to(cr, cx + size * 0.2, cy + size * 0.8);
    cairo_stroke(cr);
    canvas_end(&c, b->close);
    wlr_scene_buffer_set_dest_size(b->close, h, h);
}

/* ---- the label in the middle of a window ---- */

struct label {
    struct wlr_scene_buffer *node;
    struct wl_event_source *timer;
    int w, h;
};

static bool label_no_input(struct wlr_scene_buffer *b, double *sx, double *sy) {
    (void)b; (void)sx; (void)sy;
    return false;
}

static int on_label_timeout(void *data) {
    label_destroy(data);
    return 0;
}

void label_destroy(struct view *v) {
    struct label *l = v->label;
    if (!l) return;
    if (l->timer) wl_event_source_remove(l->timer);
    wlr_scene_node_destroy(&l->node->node);
    free(l);
    v->label = NULL;
}

void label_place(struct view *v) {
    struct label *l = v->label;
    if (!l) return;
    /* A window narrower than the label shows it smaller, whole: nothing sticks out of its rectangle. */
    double fit_w = (double)v->box.width / l->w, fit_h = (double)v->box.height / l->h, fit = fit_w < fit_h ? fit_w : fit_h;
    if (fit > 1) fit = 1;
    int w = (int)(l->w * fit), h = (int)(l->h * fit);
    wlr_scene_buffer_set_dest_size(l->node, w > 0 ? w : 1, h > 0 ? h : 1);
    wlr_scene_node_set_position(&l->node->node, (v->box.width - w) / 2, (v->box.height - h) / 2);
    wlr_scene_node_raise_to_top(&l->node->node);
}

void label_show(struct view *v, const char *title, const char *detail) {
    label_destroy(v);
    cairo_t *mcr = measure_context();
    if (!mcr) return;
    double sc = v->out ? v->out->wlr->scale : 1;
    double big = SIZE_LABEL_TEXT * srv.config.text_scale, small = big * 0.75, pad = big * 0.75;
    const char *text[2] = { title, detail };
    const double size[2] = { big, small };
    double wide[2], line[2], ascent[2];
    cairo_identity_matrix(mcr);
    cairo_scale(mcr, sc, sc);
    for (int i = 0; i < 2; i++) {
        cairo_font_extents_t fe;
        cairo_text_extents_t te;
        set_font(mcr, size[i]);
        cairo_font_extents(mcr, &fe);
        cairo_text_extents(mcr, text[i], &te);
        wide[i] = te.x_advance;
        line[i] = fe.height;
        ascent[i] = fe.ascent;
    }
    int w = (int)ceil((wide[0] > wide[1] ? wide[0] : wide[1]) + 2 * pad), h = (int)ceil(line[0] + line[1] + 2 * pad);

    struct label *l = calloc(1, sizeof *l);
    if (!l) return;
    l->w = w;
    l->h = h;
    l->node = wlr_scene_buffer_create(v->scene, NULL);
    if (!l->node) { free(l); return; }
    l->node->point_accepts_input = label_no_input;
    v->label = l;
    struct canvas c;
    l->timer = wl_event_loop_add_timer(srv.loop, on_label_timeout, v);
    if (!l->timer || !canvas_begin(&c, w, h, sc)) { label_destroy(v); return; }
    /* Opaque, in the colors of the focused window's bar: readable over any content. */
    struct theme_color bg, fg;
    theme_focus(&bg, 0);
    theme_text_on(&bg, &fg);
    cairo_set_source_rgb(c.cr, bg.r, bg.g, bg.b);
    cairo_paint(c.cr);
    cairo_set_source_rgb(c.cr, fg.r, fg.g, fg.b);
    double y = pad;
    for (int i = 0; i < 2; i++) {
        set_font(c.cr, size[i]);
        cairo_move_to(c.cr, (w - wide[i]) / 2, y + ascent[i]);
        cairo_show_text(c.cr, text[i]);
        y += line[i];
    }
    canvas_end(&c, l->node);
    label_place(v);
    wl_event_source_timer_update(l->timer, SIZE_LABEL_MS);
}

/* ---- lifecycle ---- */

struct bar *bar_create(struct view *v) {
    struct bar *b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->view = v;
    b->tree = wlr_scene_tree_create(v->scene);
    if (b->tree) {
        b->bg = wlr_scene_rect_create(b->tree, 0, 0, (float[4]){ 0, 0, 0, 0 });
        b->lead = wlr_scene_buffer_create(b->tree, NULL);      /* the later ones are above the earlier */
        b->close = wlr_scene_buffer_create(b->tree, NULL);
    }
    if (!b->tree || !b->bg || !b->lead || !b->close) {
        if (b->tree) wlr_scene_node_destroy(&b->tree->node);
        free(b);
        return NULL;
    }
    return b;
}

void bar_destroy(struct bar *b) {
    if (!b) return;
    wlr_scene_node_destroy(&b->tree->node);
    free(b);
}

void bar_set_hover(struct view *v, bool over_close) {
    if (!v->bar || v->bar->hover == over_close) return;
    v->bar->hover = over_close;
    bar_update(v);
}

/* The buffers are drawn on a transparent background, so only the text color matters for them, not
 * the bar color behind them: a window that gains or loses the focus is not drawn again when that
 * color stays the same. */
static bool look_same(const struct bar_state *a, const struct bar_state *b) {
    return a->h == b->h && a->scale == b->scale &&
        a->fg.r == b->fg.r && a->fg.g == b->fg.g && a->fg.b == b->fg.b;
}

/* The lead does not show the width except in how much of the title fits. */
static bool lead_same(const struct bar_state *a, const struct bar_state *b) {
    return look_same(a, b) && !strcmp(a->title, b->title) && !strcmp(a->app_id, b->app_id);
}

static bool close_same(const struct bar_state *a, const struct bar_state *b) {
    return look_same(a, b) && a->hover == b->hover;
}

/* Redraws only what changed. The color follows the width at once, as it is not drawn. */
void bar_update(struct view *v) {
    struct bar *b = v->bar;
    if (!b) return;
    bool show = view_wants_bar(v) && srv.config.window_bars && !v->fullscreen;
    wlr_scene_node_set_enabled(&b->tree->node, show);
    if (!show) return;
    int bw = theme_border_width();
    struct bar_state st = {
        .w = v->box.width - 2 * bw, .h = bar_h(),
        .scale = v->out ? v->out->wlr->scale : 1,
        .focused = srv.focused == v, .urgent = v->urgent, .hover = b->hover, .group = view_group(v),
    };
    if (st.w < 1) { wlr_scene_node_set_enabled(&b->tree->node, false); return; }
    snprintf(st.title, sizeof st.title, "%s", view_title(v));
    snprintf(st.app_id, sizeof st.app_id, "%s", view_app_id(v));
    wlr_scene_node_set_position(&b->tree->node, bw, bw);

    struct theme_color bg, fg;
    bar_colors(&st, &bg, &fg);
    st.fg = fg;
    float col[4] = { bg.r, bg.g, bg.b, 1 };
    wlr_scene_rect_set_size(b->bg, st.w, st.h);
    if (memcmp(col, b->bg_color, sizeof col)) {
        memcpy(b->bg_color, col, sizeof col);
        wlr_scene_rect_set_color(b->bg, col);
    }

    /* A resize or a burst of titles changes the state many times between two frames: draw once, just
     * before the frame. */
    bool changed = false;
    wlr_scene_node_set_position(&b->close->node, st.w - st.h, 0);
    if (!b->close_have || !close_same(&st, &b->close_drawn)) {
        b->close_drawn = st;
        b->close_have = b->close_dirty = changed = true;
    }

    b->want_lead_w = st.w - st.h;
    bool room = b->want_lead_w >= 1;
    wlr_scene_node_set_enabled(&b->lead->node, room);
    if (room) {
        bool same = b->lead_have && lead_same(&st, &b->lead_drawn);
        /* The drawn buffer is only as wide as the icon and the title, so a new width that leaves the
         * cut of the title alone leaves it right: it is not drawn again. */
        struct lead_layout L = lead_layout(b->want_lead_w, st.h);
        bool fit_ok = !*st.title || (b->fit.valid && b->fit.gen == font_gen && b->fit.size == st.h * 0.5 &&
            !strcmp(b->fit.title, st.title) && L.max_w >= b->fit.lo && L.max_w < b->fit.hi);
        if (same && fit_ok) b->lead_stale = false;
        else if (same && (srv.mode == CUR_RESIZE || srv.mode == CUR_EDGE)) {
            /* A drag resizes the window many times a second: the title keeps the cut it has (cropped
             * if there is less room) and is cut again for the real width when the drag ends. */
            b->lead_stale = true;
        } else {
            b->lead_drawn = st;
            b->lead_have = b->lead_dirty = changed = true;
            b->lead_stale = false;
        }
        lead_geometry(b);
    }
    if (changed && v->out) wlr_output_schedule_frame(v->out->wlr);
}

/* Draws the bars that changed since the last frame of the output. */
void bar_flush(struct output *o) {
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->out == o && v->bar) {
            struct bar *b = v->bar;
            if (b->lead_dirty) { b->lead_dirty = false; draw_lead(b); }
            if (b->close_dirty) { b->close_dirty = false; draw_close(b); }
        }
}

/* A drag ended: the titles that were kept are cut for the real width. */
void bar_settle(void) {
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (v->bar && v->bar->lead_stale) bar_update(v);
}
