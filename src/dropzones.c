/* pac-drop-zones-v1: a panel says where its workspace buttons are; a window dragged over one is moved
 * to that workspace on release. Only the hit-testing (box_zone_at, layout.c) is not here. */
#include <stdlib.h>
#include <wlr/util/log.h>

#include "pac-drop-zones-v1-protocol.h"
#include "server.h"

static struct wl_global *global;

/* The resource may outlive the layer surface (and the other way round): each forgets the other. */
static struct layer_surface *surface_of(struct wl_resource *r) { return wl_resource_get_user_data(r); }

static void zones_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void surface_set_zone(struct wl_client *c, struct wl_resource *r, uint32_t ws, int32_t x, int32_t y,
                             int32_t w, int32_t h) {
    (void)c;
    if (ws < 1 || ws > WS_COUNT) {
        wl_resource_post_error(r, PAC_DROP_ZONES_SURFACE_V1_ERROR_INVALID_WORKSPACE, "workspace %u", ws);
        return;
    }
    if (w < 0 || h < 0) {
        wl_resource_post_error(r, PAC_DROP_ZONES_SURFACE_V1_ERROR_INVALID_SIZE, "size %dx%d", w, h);
        return;
    }
    struct layer_surface *s = surface_of(r);
    if (!s) return;                                  /* the layer surface is gone */
    s->zones[ws - 1] = (struct box){ x, y, w, h };
}

static void surface_clear(struct wl_client *c, struct wl_resource *r) {
    (void)c;
    struct layer_surface *s = surface_of(r);
    if (s) for (int i = 0; i < WS_COUNT; i++) s->zones[i] = (struct box){ 0, 0, 0, 0 };
}

static const struct pac_drop_zones_surface_v1_interface surface_impl = {
    .destroy = zones_destroy, .set_zone = surface_set_zone, .clear = surface_clear,
};

static void surface_resource_destroyed(struct wl_resource *r) {
    struct layer_surface *s = surface_of(r);
    if (!s) return;
    s->zones_res = NULL;
    surface_clear(NULL, r);
}

void dropzones_surface_destroyed(struct layer_surface *s) {
    if (s->zones_res) wl_resource_set_user_data(s->zones_res, NULL);
    s->zones_res = NULL;
}

static void get_zones(struct wl_client *client, struct wl_resource *r, uint32_t id, struct wl_resource *surface) {
    struct wlr_surface *ws = wlr_surface_from_resource(surface);
    struct wlr_layer_surface_v1 *ls = wlr_layer_surface_v1_try_from_wlr_surface(ws);
    if (!ls || !ls->data) {
        wl_resource_post_error(r, PAC_DROP_ZONES_V1_ERROR_NOT_LAYER_SURFACE, "not a layer surface");
        return;
    }
    struct layer_surface *s = ls->data;
    if (s->zones_res) {
        wl_resource_post_error(r, PAC_DROP_ZONES_V1_ERROR_ALREADY_CONSTRUCTED, "the surface has zones already");
        return;
    }
    struct wl_resource *res = wl_resource_create(client, &pac_drop_zones_surface_v1_interface, wl_resource_get_version(r), id);
    if (!res) { wl_client_post_no_memory(client); return; }
    wl_resource_set_implementation(res, &surface_impl, s, surface_resource_destroyed);
    s->zones_res = res;
}

static const struct pac_drop_zones_v1_interface zones_impl = { .destroy = zones_destroy, .get_zones = get_zones };

static void bind(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    (void)data;
    struct wl_resource *r = wl_resource_create(client, &pac_drop_zones_v1_interface, version, id);
    if (!r) { wl_client_post_no_memory(client); return; }
    wl_resource_set_implementation(r, &zones_impl, NULL, NULL);
}

void dropzones_init(void) {
    global = wl_global_create(srv.display, &pac_drop_zones_v1_interface, 1, NULL, bind);
    if (!global) wlr_log(WLR_ERROR, "pac-drop-zones: no global");
}

bool dropzone_at(double x, double y, struct output **out, int *ws, struct wlr_box *where) {
    struct output *o = output_at(x, y);
    if (!o) return false;
    for (int layer = 3; layer >= 0; layer--) {
        struct layer_surface *s;
        wl_list_for_each(s, &o->layer_surfaces[layer], link) {
            int lx, ly;
            if (!s->zones_res || !s->mapped || !wlr_scene_node_coords(&s->scene->tree->node, &lx, &ly)) continue;
            int i = box_zone_at(s->zones, WS_COUNT, (int)x - lx, (int)y - ly);
            if (i < 0) continue;
            *out = o;
            *ws = i;
            *where = (struct wlr_box){ lx + s->zones[i].x, ly + s->zones[i].y, s->zones[i].w, s->zones[i].h };
            return true;
        }
    }
    return false;
}
