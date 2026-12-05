/* Outputs: hot-plug, configuration lines, frames, output management. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wlr/render/pass.h>
#include <wlr/render/swapchain.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_damage_ring.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/util/log.h>

#include "server.h"
#include "i18n.h"
#include "magnify.h"

void tiling_wait_expired(struct output *o);

struct output *output_by_index(int i) {
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link) if (o->index == i) return o;
    return NULL;
}

struct output *output_at(double x, double y) {
    struct wlr_output *wo = wlr_output_layout_output_at(srv.output_layout, x, y);
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link) if (o->wlr == wo) return o;
    return NULL;
}

/* The nearest output in a direction, judged from the middle of the current one. */
struct output *output_in_direction(struct output *from, enum direction dir) {
    if (!from) return NULL;
    struct output *best = NULL, *o;
    long best_d = 0;
    int cx = from->full.x + from->full.width / 2, cy = from->full.y + from->full.height / 2;
    wl_list_for_each(o, &srv.outputs, link) {
        if (o == from) continue;
        int ox = o->full.x + o->full.width / 2, oy = o->full.y + o->full.height / 2;
        long dx = ox - cx, dy = oy - cy, along, across;
        switch (dir) {
        case DIR_LEFT: along = -dx; across = dy; break;
        case DIR_RIGHT: along = dx; across = dy; break;
        case DIR_UP: along = -dy; across = dx; break;
        default: along = dy; across = dx; break;
        }
        if (along <= 0) continue;
        long d = along + (across < 0 ? -across : across) * 2;
        if (!best || d < best_d) { best = o; best_d = d; }
    }
    return best;
}

void output_update_usable(struct output *o) {
    wlr_output_layout_get_box(srv.output_layout, o->wlr, &o->full);
    o->usable = o->full;
    layer_arrange(o);
}

/* ---- configuration lines ---- */

static const struct output_rule *find_rule(const char *name) {
    const struct output_rule *def = NULL;
    for (size_t i = 0; i < srv.config.n_outputs; i++) {
        const struct output_rule *r = &srv.config.outputs[i];
        if (!r->name) { def = r; continue; }
        if (!strcmp(name, r->name)) return r;
    }
    return def;
}

/* ---- frames ---- */

/* ---- the magnifier ---- */

static void mag_release(struct output *o) {
    if (o->mag_chain) wlr_swapchain_destroy(o->mag_chain);
    o->mag_chain = NULL;
}

/* A frame with the screen zoomed: the scene is drawn whole into a buffer of its own, and the part around the pointer is
 * drawn on the output, bigger. Returns false if it could not, and nothing was shown: the caller shows the screen as it
 * is, so a failure never leaves a dark screen. */
static bool commit_magnified(struct output *o) {
    struct wlr_output *wo = o->wlr;
    if (wo->transform != WL_OUTPUT_TRANSFORM_NORMAL || wo->width <= 0 || wo->height <= 0) return false;
    if (o->mag_chain && (o->mag_chain->width != wo->width || o->mag_chain->height != wo->height)) mag_release(o);
    /* Buffers like the output's own (the format it is shown in), so that a frame drawn into one can be sampled. */
    if (!o->mag_chain && !wlr_output_configure_primary_swapchain(wo, NULL, &o->mag_chain)) return false;

    /* The whole scene each time, as the part shown changes with the pointer. */
    wlr_damage_ring_add_whole(&o->scene_output->damage_ring);
    struct wlr_output_state scene_state, out_state;
    wlr_output_state_init(&scene_state);
    wlr_output_state_init(&out_state);
    struct wlr_scene_output_state_options options = { .swapchain = o->mag_chain };
    struct wlr_texture *texture = NULL;
    bool ok = wlr_scene_output_build_state(o->scene_output, &scene_state, &options) && scene_state.buffer &&
              wlr_swapchain_has_buffer(o->mag_chain, scene_state.buffer);   /* not a window handed straight to the screen */
    if (ok) texture = wlr_texture_from_buffer(srv.renderer, scene_state.buffer);
    struct wlr_render_pass *pass = texture ? wlr_output_begin_render_pass(wo, &out_state, NULL) : NULL;
    ok = false;
    if (pass) {
        struct mag_box v = mag_viewport(o->zoom, wo->width, wo->height, (srv.cursor->x - o->full.x) * wo->scale,
                                        (srv.cursor->y - o->full.y) * wo->scale);
        wlr_render_pass_add_texture(pass, &(struct wlr_render_texture_options){
            .texture = texture, .src_box = { v.x, v.y, v.w, v.h }, .dst_box = { 0, 0, wo->width, wo->height },
            .filter_mode = WLR_SCALE_FILTER_BILINEAR,
        });
        ok = wlr_render_pass_submit(pass) && wlr_output_commit_state(wo, &out_state);
    }
    if (texture) wlr_texture_destroy(texture);
    wlr_output_state_finish(&scene_state);
    wlr_output_state_finish(&out_state);
    return ok;
}

void output_magnify(struct output *o, int direction) {
    float old = o->zoom > 1 ? o->zoom : 1;
    if (direction != 1 && direction != 2 && o->wlr->transform != WL_OUTPUT_TRANSFORM_NORMAL) {
        server_notify_low("pacland", _("The magnifier does not work on a rotated monitor"));
        return;
    }
    float zoom = (float)mag_step(old, direction == 0 ? 1 : direction == 1 ? -1 : 0, srv.config.magnifier_step,
                                 srv.config.magnifier_max);
    if (zoom == old) return;
    /* The pointer is drawn with the screen while it is magnified, so that it is bigger and where it shows. */
    if (old == 1) wlr_output_lock_software_cursors(o->wlr, true);
    if (zoom == 1) {
        wlr_output_lock_software_cursors(o->wlr, false);
        mag_release(o);
        o->mag_failed = false;
    }
    o->zoom = zoom;
    wlr_output_schedule_frame(o->wlr);
    char text[64];
    if (zoom == 1) snprintf(text, sizeof text, "%s", _("Magnifier off"));
    else snprintf(text, sizeof text, _("Magnifier: %.1f times"), zoom);
    server_notify_low("pacland", text);
}

void magnifier_follow(void) {
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link)
        if (o->zoom > 1) wlr_output_schedule_frame(o->wlr);
}

static void on_frame(struct wl_listener *l, void *data) {
    (void)data;
    struct output *o = wl_container_of(l, o, frame);
    /* A window waiting for its client still has its old box (view_set_box), so the frame is
     * complete; the output is never held back, and the clients keep getting frame callbacks. */
    bar_flush(o);
    if (!(o->zoom > 1 && commit_magnified(o))) {
        if (o->zoom > 1 && !o->mag_failed) {
            o->mag_failed = true;
            wlr_log(WLR_ERROR, "%s: cannot show the screen magnified; showing it as it is", o->wlr->name);
        }
        if (!wlr_scene_output_commit(o->scene_output, NULL))
            wlr_log(WLR_ERROR, "%s: the screen commit failed; the picture may not change until the next frame", o->wlr->name);
    }
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    wlr_scene_output_send_frame_done(o->scene_output, &now);
}

static void on_request_state(struct wl_listener *l, void *data) {
    struct output *o = wl_container_of(l, o, request_state);
    const struct wlr_output_event_request_state *ev = data;
    wlr_output_commit_state(o->wlr, ev->state);
    output_update_usable(o);
    arrange(o);
}

static int on_wait_timeout(void *data) {
    struct output *o = data;
    tiling_wait_expired(o);
    return 0;
}

/* Outputs that were switched off: no output struct, no windows, but a client must still see them to
 * switch them on again. */
struct disabled_output {
    struct wl_list link;
    struct wlr_output *wlr;
    struct wl_listener destroy;
};
static struct wl_list disabled_outputs;

static struct disabled_output *find_disabled(const struct wlr_output *wo) {
    struct disabled_output *d;
    wl_list_for_each(d, &disabled_outputs, link) if (d->wlr == wo) return d;
    return NULL;
}

static void output_manager_publish(void);

static void on_disabled_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct disabled_output *d = wl_container_of(l, d, destroy);
    wl_list_remove(&d->destroy.link);
    wl_list_remove(&d->link);
    free(d);
    output_manager_publish();
}

static void remember_disabled(struct wlr_output *wo) {
    if (find_disabled(wo)) return;
    struct disabled_output *d = calloc(1, sizeof *d);
    if (!d) return;
    d->wlr = wo;
    d->destroy.notify = on_disabled_destroy;
    wl_signal_add(&wo->events.destroy, &d->destroy);
    wl_list_insert(&disabled_outputs, &d->link);
}

static void forget_disabled(struct wlr_output *wo) {
    struct disabled_output *d = find_disabled(wo);
    if (!d) return;
    wl_list_remove(&d->destroy.link);
    wl_list_remove(&d->link);
    free(d);
}

static void renumber_outputs(void) {
    int i = 0;
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link) o->index = i++;
}

static void output_manager_publish(void) {
    struct wlr_output_configuration_v1 *cfg = wlr_output_configuration_v1_create();
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link) {
        struct wlr_output_configuration_head_v1 *h = wlr_output_configuration_head_v1_create(cfg, o->wlr);
        struct wlr_box box;
        wlr_output_layout_get_box(srv.output_layout, o->wlr, &box);
        h->state.x = box.x;
        h->state.y = box.y;
    }
    struct disabled_output *d;
    wl_list_for_each(d, &disabled_outputs, link) wlr_output_configuration_head_v1_create(cfg, d->wlr);
    wlr_output_manager_v1_set_configuration(srv.output_mgr, cfg);
}

static void on_layout_change(struct wl_listener *l, void *data) {
    (void)l;
    (void)data;
    struct output *o;
    wl_list_for_each(o, &srv.outputs, link) {
        output_update_usable(o);
        arrange(o);
    }
    output_manager_publish();
    input_remap_tablets();
}

/* Take the output out of the compositor: its windows move to another one. Used when it is unplugged
 * and when it is switched off (the wlr_output stays then). */
static void output_remove(struct output *o) {
    wl_list_remove(&o->frame.link);
    wl_list_remove(&o->request_state.link);
    wl_list_remove(&o->destroy.link);
    wl_list_remove(&o->link);
    if (o->zoom > 1) wlr_output_lock_software_cursors(o->wlr, false);
    mag_release(o);
    input_output_gone(o);
    if (o->wait_timer) wl_event_source_remove(o->wait_timer);

    /* its layer surfaces go with it */
    for (int i = 0; i < 4; i++) {
        struct layer_surface *ls, *tmp;
        wl_list_for_each_safe(ls, tmp, &o->layer_surfaces[i], link) {
            ls->out = NULL;
            wl_list_remove(&ls->link);
            wl_list_init(&ls->link);
            wlr_layer_surface_v1_destroy(ls->wlr);
        }
    }

    struct output *target = NULL;
    if (!wl_list_empty(&srv.outputs)) target = wl_container_of(srv.outputs.next, target, link);
    ws_output_removed(o);
    struct view *v;
    wl_list_for_each(v, &srv.views, link) {
        if (v->out != o) continue;
        if (target) {
            /* floating windows that were beyond it are brought back */
            v->float_box.x += target->full.x - o->full.x;
            v->float_box.y += target->full.y - o->full.y;
            v->out = target;
            v->ws = target->shown;
            v->pending_serial = 0;
        } else {
            v->out = NULL;
        }
        toplevel_handle_update(v);
    }
    if (srv.focus_output == o) srv.focus_output = target;
    if (srv.focused && srv.focused->out != srv.focus_output) view_unfocus_all();
    if (o->lock_bg) wlr_scene_node_destroy(&o->lock_bg->node);   /* the lock's black rectangle goes with the output */
    o->lock_surface = NULL;
    o->wlr->data = NULL;
    wlr_output_layout_remove(srv.output_layout, o->wlr);
    tiling_free_trees(o);
    free(o);
    renumber_outputs();
    if (target) {
        arrange(target);
        if (!srv.focused) {
            struct view *top = view_top_visible(target);
            if (top) view_focus(top, false);
        }
    }
    output_manager_publish();
}

static void on_destroy(struct wl_listener *l, void *data) {
    (void)data;
    struct output *o = wl_container_of(l, o, destroy);
    output_remove(o);
}

/* Switched off by the user: the output stays, but nothing is shown on it. */
static void output_disable(struct output *o) {
    struct wlr_output *wo = o->wlr;
    remember_disabled(wo);              /* first: the published list has it then */
    wlr_scene_output_destroy(o->scene_output);
    output_remove(o);
}

/* Make a wlr_output that is enabled a part of the compositor. */
static void output_add(struct wlr_output *wo, const struct output_rule *r, bool place, int x, int y) {
    struct output *o = calloc(1, sizeof *o);
    if (!o) return;
    o->wlr = wo;
    wo->data = o;
    o->layout = o->prev_layout = LAYOUT_TILE;
    o->zoom = 1;
    o->shown = o->prev_shown = 1;
    for (int i = 0; i < 4; i++) wl_list_init(&o->layer_surfaces[i]);
    o->wait_timer = wl_event_loop_add_timer(srv.loop, on_wait_timeout, o);

    o->frame.notify = on_frame;
    wl_signal_add(&wo->events.frame, &o->frame);
    o->request_state.notify = on_request_state;
    wl_signal_add(&wo->events.request_state, &o->request_state);
    o->destroy.notify = on_destroy;
    wl_signal_add(&wo->events.destroy, &o->destroy);
    wl_list_insert(srv.outputs.prev, &o->link);     /* in the order they appear */
    renumber_outputs();

    struct wlr_output_layout_output *lo;
    if (place) lo = wlr_output_layout_add(srv.output_layout, wo, x, y);
    else if (r && r->x >= 0 && r->y >= 0) lo = wlr_output_layout_add(srv.output_layout, wo, r->x, r->y);
    else lo = wlr_output_layout_add_auto(srv.output_layout, wo);
    o->scene_output = wlr_scene_output_create(srv.scene, wo);
    wlr_scene_output_layout_add_output(srv.scene_layout, lo, o->scene_output);
    output_update_usable(o);

    if (!srv.focus_output) srv.focus_output = o;
    /* windows left without an output come back */
    struct view *v;
    wl_list_for_each(v, &srv.views, link)
        if (!v->out) { v->out = o; v->ws = o->shown; toplevel_handle_update(v); }
    ws_output_added(o);
    lock_output_added(o);
    arrange(o);
    if (!srv.focused) {
        struct view *top = view_top_visible(o);
        if (top) view_focus(top, false);
    }
    wlr_output_schedule_frame(wo);
    output_manager_publish();
}

/* Try the preferred mode, then the others from the largest, then whatever the output offers: a
 * mode the hardware refuses must not leave a monitor dark. */
static bool output_enable_with_fallback(struct wlr_output *wo, const struct output_rule *r) {
    struct wlr_output_state st;
    wlr_output_state_init(&st);
    wlr_output_state_set_enabled(&st, true);
    if (r && r->scale > 0) wlr_output_state_set_scale(&st, (float)r->scale);
    if (r && r->transform >= 0) wlr_output_state_set_transform(&st, (enum wl_output_transform)r->transform);
    struct wlr_output_mode *mode = wlr_output_preferred_mode(wo);
    if (r && r->mode_w > 0) {   /* the size that was asked for (the rate nearest to the one asked for, else the best); the preferred one if it is not there */
        struct wlr_output_mode *m, *pick = NULL;
        wl_list_for_each(m, &wo->modes, link) {
            if (m->width != r->mode_w || m->height != r->mode_h) continue;
            if (!pick || (r->mode_refresh > 0 ? abs(m->refresh - r->mode_refresh) < abs(pick->refresh - r->mode_refresh) : m->refresh > pick->refresh)) pick = m;
        }
        if (pick) mode = pick;
        else wlr_log(WLR_INFO, "%s: no mode %dx%d: using the one the monitor likes best", wo->name, r->mode_w, r->mode_h);
    }
    if (mode) wlr_output_state_set_mode(&st, mode);
    bool ok = wlr_output_commit_state(wo, &st);
    if (!ok) {
        struct wlr_output_mode *m;
        wl_list_for_each(m, &wo->modes, link) {
            if (m == mode) continue;
            wlr_output_state_set_mode(&st, m);
            wlr_log(WLR_INFO, "%s: trying %dx%d@%d", wo->name, m->width, m->height, m->refresh);
            if ((ok = wlr_output_commit_state(wo, &st))) break;
        }
    }
    if (!ok) {         /* a last try with no mode at all (nested and virtual outputs) */
        wlr_output_state_finish(&st);
        wlr_output_state_init(&st);
        wlr_output_state_set_enabled(&st, true);
        ok = wlr_output_commit_state(wo, &st);
    }
    wlr_output_state_finish(&st);
    return ok;
}

static void on_new_output(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_output *wo = data;
    if (!wlr_output_init_render(wo, srv.allocator, srv.renderer)) {
        wlr_log(WLR_ERROR, "%s: cannot set up rendering; ignoring the output", wo->name);
        return;
    }
    const struct output_rule *r = find_rule(wo->name);
    if (!output_enable_with_fallback(wo, r)) {
        wlr_log(WLR_ERROR, "%s: no mode works; ignoring the output", wo->name);
        return;
    }
    output_add(wo, r, false, 0, 0);
}

/* ---- output management protocol ---- */

static bool apply_config(struct wlr_output_configuration_v1 *cfg, bool test) {
    bool ok = true;
    struct wlr_output_configuration_head_v1 *h;
    wl_list_for_each(h, &cfg->heads, link) {
        struct wlr_output *wo = h->state.output;
        struct wlr_output_state st;
        wlr_output_state_init(&st);
        wlr_output_state_set_enabled(&st, h->state.enabled);
        if (h->state.enabled) {
            if (h->state.mode) wlr_output_state_set_mode(&st, h->state.mode);
            else if (h->state.custom_mode.width > 0)
                wlr_output_state_set_custom_mode(&st, h->state.custom_mode.width, h->state.custom_mode.height, h->state.custom_mode.refresh);
            wlr_output_state_set_transform(&st, h->state.transform);
            wlr_output_state_set_scale(&st, h->state.scale);
            wlr_output_state_set_adaptive_sync_enabled(&st, h->state.adaptive_sync_enabled);
        }
        bool this_ok = test ? wlr_output_test_state(wo, &st) : wlr_output_commit_state(wo, &st);
        wlr_output_state_finish(&st);
        ok &= this_ok;
        if (test || !this_ok) continue;
        struct output *o = wo->data;
        if (!h->state.enabled) {
            if (o) output_disable(o);
        } else if (!o) {                       /* switched on again */
            forget_disabled(wo);
            output_add(wo, NULL, true, h->state.x, h->state.y);
        } else {
            wlr_output_layout_add(srv.output_layout, wo, h->state.x, h->state.y);
        }
    }
    return ok;
}

static void on_manager_apply(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_output_configuration_v1 *cfg = data;
    if (apply_config(cfg, false)) wlr_output_configuration_v1_send_succeeded(cfg);
    else wlr_output_configuration_v1_send_failed(cfg);
    wlr_output_configuration_v1_destroy(cfg);
    on_layout_change(NULL, NULL);
}

static void on_manager_test(struct wl_listener *l, void *data) {
    (void)l;
    struct wlr_output_configuration_v1 *cfg = data;
    if (apply_config(cfg, true)) wlr_output_configuration_v1_send_succeeded(cfg);
    else wlr_output_configuration_v1_send_failed(cfg);
    wlr_output_configuration_v1_destroy(cfg);
}

void output_init(void) {
    wl_list_init(&disabled_outputs);
    srv.new_output.notify = on_new_output;
    wl_signal_add(&srv.backend->events.new_output, &srv.new_output);
    srv.output_layout_change.notify = on_layout_change;
    wl_signal_add(&srv.output_layout->events.change, &srv.output_layout_change);
    srv.output_manager_apply.notify = on_manager_apply;
    wl_signal_add(&srv.output_mgr->events.apply, &srv.output_manager_apply);
    srv.output_manager_test.notify = on_manager_test;
    wl_signal_add(&srv.output_mgr->events.test, &srv.output_manager_test);
}
